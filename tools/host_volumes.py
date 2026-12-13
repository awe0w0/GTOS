"""Read-only host volume projection for the local GTOS desktop VM (COM2).

The guest can request a page or a preview by session handle. It cannot
supply paths, drive letters, file names, commands or write operations.
"""
import ctypes
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import sys

HEADER = struct.Struct('<4sIIIII')
ENTRY = struct.Struct('<III100s')
PAGE = 7
TEXT = {'.txt', '.md', '.csv', '.log', '.ini', '.json', '.xml', '.html', '.css',
        '.js', '.py', '.h', '.cpp', '.c', '.rs', '.toml', '.yaml', '.yml'}
HIDDEN = (getattr(stat, 'FILE_ATTRIBUTE_HIDDEN', 2) |
          getattr(stat, 'FILE_ATTRIBUTE_SYSTEM', 4) |
          getattr(stat, 'FILE_ATTRIBUTE_REPARSE_POINT', 1024) |
          getattr(stat, 'FILE_ATTRIBUTE_OFFLINE', 4096))


def drives():
    if os.name != 'nt':
        return []
    k32 = ctypes.windll.kernel32
    mask = k32.GetLogicalDrives()
    result = []
    for i in range(26):
        if not mask & (1 << i):
            continue
        root = Path(chr(65 + i) + ':\\')
        if k32.GetDriveTypeW(str(root)) not in (2, 3):
            continue
        try:
            shutil.disk_usage(root)
            if root.is_dir():
                result.append(root)
        except OSError:
            continue
    return result


def visible(path, info):
    return (not path.name.startswith('.') and not path.is_reserved() and
            not getattr(info, 'st_file_attributes', 0) & HIDDEN and
            not stat.S_ISLNK(info.st_mode) and
            (stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode)))


def clean_name(name):
    return ''.join(c if c.isprintable() else ' ' for c in name).encode(
        'utf-8', 'replace')[:99].decode('utf-8', 'ignore').encode('utf-8')


class HostVolumes:
    def __init__(self, roots=drives):
        self.roots = roots
        self.entries = {}
        self.next_id = 1

    def remember(self, path, parent, root):
        if len(self.entries) >= 65536:
            raise ValueError('session handle limit')
        handle = self.next_id
        self.next_id += 1
        self.entries[handle] = path, parent, root
        return handle

    def inspect(self, handle):
        path, parent, root = self.entries[handle]
        if root not in self.roots():
            raise ValueError('volume offline')
        current = root
        for name in path.relative_to(root).parts:
            current = current / name
            if not visible(current, current.lstat()):
                raise ValueError('not a plain file or directory')
        if path.resolve(strict=True) != path:
            raise ValueError('redirected path')
        return path, parent, root

    def rows(self, handle):
        if not handle:
            for root in self.roots():
                try:
                    size = shutil.disk_usage(root).total // 2**30
                except OSError:
                    continue
                yield root, root, 1, size, root.drive or root.name
            return
        directory, _, root = self.inspect(handle)
        with os.scandir(directory) as entries:
            for entry in entries:
                path = Path(entry.path)
                try:
                    info = entry.stat(follow_symlinks=False)
                    if not visible(path, info):
                        continue
                except OSError:
                    continue
                folder = int(stat.S_ISDIR(info.st_mode))
                yield path, root, folder, min((info.st_size + 1023)//1024, 0xffffffff), entry.name

    def preview(self, path):
        if path.suffix.lower() not in TEXT:
            return b'[Binary file - text preview unavailable]'
        with path.open('rb') as f:
            if not stat.S_ISREG(os.fstat(f.fileno()).st_mode) or not os.path.samestat(
                    os.fstat(f.fileno()), path.lstat()):
                raise ValueError('file changed')
            if os.name == 'nt':
                import msvcrt
                buf = ctypes.create_unicode_buffer(32768)
                n = ctypes.windll.kernel32.GetFinalPathNameByHandleW(
                    ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno())), buf, len(buf), 0)
                if not 0 < n < len(buf) or buf.value.casefold() != ('\\\\?\\' + str(path)).casefold():
                    raise ValueError('redirected handle')
            raw = f.read(2048)
        text = raw.decode('utf-8-sig', 'replace').replace('\r', '').replace('\t', '    ')
        return ''.join(c if c.isprintable() or c == '\n' else ' ' for c in text).encode(
            'utf-8')[:2047].decode('utf-8', 'ignore').encode('utf-8')

    def respond(self, request):
        match = re.fullmatch(rb'G1 ([0-9]{1,10}) ([0-9]{1,10}) ([0-9]{1,10})\n', request)
        if not match:
            return b''
        serial, handle, offset = map(int, match.groups())
        if serial > 0xffffffff:
            return b''
        try:
            if offset > 1000000 or offset % PAGE:
                raise ValueError('invalid page')
            parent = 0
            if handle:
                path, parent, _ = self.inspect(handle)
                if not path.is_dir():
                    body = self.preview(path)
                    return HEADER.pack(b'GFS1', serial, parent, 0, 2, len(body)) + body
            else:
                self.entries.clear()
            body = bytearray()
            more = 0
            for i, (path, root, folder, size, name) in enumerate(self.rows(handle)):
                if i < offset:
                    continue
                if i >= offset + PAGE:
                    more = 1
                    break
                item = self.remember(path, handle, root)
                body += ENTRY.pack(item, size, folder, clean_name(name))
            return HEADER.pack(b'GFS1', serial, parent, more, 1, len(body)) + body
        except (KeyError, ValueError, OSError, RuntimeError):
            return HEADER.pack(b'GFS1', serial, 0, 0, 0, 0)


def serve(bridge, trace=False):
    volumes = HostVolumes()
    try:
        while True:
            line = bridge.stdout.readline(64)
            if not line:
                break
            answer = volumes.respond(line)
            if trace:
                print("host request", repr(line[:44]), len(answer), flush=True)
            if answer:
                bridge.stdin.write(answer)
                bridge.stdin.flush()
    except (BrokenPipeError, OSError):
        pass
    finally:
        bridge.stdin.close()


# The local viewer forwards one QEMU UNIX socket, never a network listener.
def connect(socket_path, log, distribution='Ubuntu-20.04'):
    import subprocess
    relay = """
import os, re, socket, sys, time
with socket.socket(socket.AF_UNIX) as sock:
    for _ in range(400):
        try:
            sock.connect(sys.argv[1])
            break
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(.25)
    else:
        raise RuntimeError('GTOS hostfs socket unavailable')
    # OVMF may also write its boot log to COM2. Only a complete G1 request
    # expects a reply. The line reader also handles split/coalesced UART data.
    stream = sock.makefile('rb')
    while True:
        line = stream.readline(256)
        if not line:
            break
        request = re.search(rb'G1 [0-9]{1,10} [0-9]{1,10} [0-9]{1,10}\\n$', line)
        if not request or int(request.group().split()[1]) > 0xffffffff:
            continue
        os.write(1, request.group())
        data = sys.stdin.buffer.read(24)
        if len(data) != 24:
            break
        count = int.from_bytes(data[-4:], 'little')
        if count > 2048:
            break
        sock.sendall(data + sys.stdin.buffer.read(count))

"""
    return subprocess.Popen([r'C:\Windows\System32\wsl.exe', '-d', distribution, '--exec',
                             '/usr/bin/python3', '-B', '-u', '-c', relay, socket_path],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                            creationflags=subprocess.CREATE_NO_WINDOW)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('socket')
    parser.add_argument('--distribution', default='Ubuntu-20.04')
    args = parser.parse_args()
    if not re.fullmatch(r'(?:/tmp/gtos-uefi-[a-z0-9_]+|'
                        r'/var/tmp/gtos-dsh-154-mainline/direct-efi-guest-d\d+/vm)/hostfs\.sock',
                        args.socket):
        raise SystemExit('expected a private GTOS guest hostfs socket')
    serve(connect(args.socket, sys.stderr, args.distribution), True)
