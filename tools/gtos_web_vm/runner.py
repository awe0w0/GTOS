"""Bootstrap the isolated Chromium VM in a fresh, private Linux directory."""
import json
import time
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile

base = Path(__file__).resolve().parent.parent
tools = base/'tools'
runtime = base/'runtime'
python = '/usr/bin/python3'
tag, mode, *options = sys.argv[1:]
via_proxy = len(options) == 2 and options[0] == 'proxy'
if (mode not in ('show','test') or (not via_proxy and options not in ([], ['mapped']))
        or not re.fullmatch(r'd[0-9]{15,22}', tag)):
    raise ValueError('Invalid GTOS session')
if via_proxy:
    runpy.run_path(str(tools/'gtos_content_https_proxy.py'))['proxy_endpoint'](options[1])
session = base/'sessions'/tag
if not session.is_dir() or session.is_symlink():
    raise ValueError('Missing GTOS session directory')
source = runtime/'qemu'
os.umask(0o077)
guard_seconds, relay_seconds = runpy.run_path(str(tools/'web_session.py'))['limits'](mode)
domains = (tools/'sites.txt').read_text().split()
domains.extend(runpy.run_path(str(tools/'extra_sites.py'))['read_extra'](base/'my-sites.txt'))

def run(stage, root, args, allowed, readonly, limit, env=None):
    for name in ['tmp','logs','cache','home']:
        (root/name).mkdir()
    cmd = [python,'-I','-B',tools/'guard.py','--stage',stage,'--purpose',
           'Launch GTOS Chromium web session from verified local media','--work-root',root,
           '--cwd',root,'--log',root/'logs'/'runs.jsonl','--limit',str(limit)]
    for path in [python, '/lib64/ld-linux-x86-64.so.2', *allowed]:
        if not Path(path).is_file() or not os.access(path,os.X_OK):
            raise ValueError('Missing executable '+str(path))
        cmd += ['--exec',path]
    for path in readonly:
        if not path.is_dir():
            raise ValueError('Missing directory '+str(path))
        cmd += ['--read-only',path]
    for k, v in (env or {}).items():
        cmd += ['--env',k+'='+str(v)]
    cmd += ['--',python,'-I','-B',*args]
    # Keep the granted DrvFS directory objects alive until the child exits.
    pins = [os.open(path,os.O_PATH | os.O_DIRECTORY) for path in readonly]
    try:
        status = subprocess.call(cmd)
    finally:
        for fd in pins:
            os.close(fd)
    for path in (root/'logs').iterdir():
        if path.is_file() and not path.is_symlink():
            shutil.copyfile(path,session/(stage+'-'+path.name))
    if status:
        for path in (root/'logs').glob('child-output-*.raw'):
            print(path.read_text(errors='replace')[-2200:], flush=True)
        raise SystemExit(status)

# Prefer the user's private runtime filesystem. Do not write VM data to the system disk if possible.
temporary = Path('/run/user') / str(os.getuid())
if (not temporary.is_dir() or temporary.is_symlink()
        or temporary.stat().st_uid != os.getuid() or temporary.stat().st_mode & 0o077
        or os.statvfs(temporary).f_flag & os.ST_NOEXEC
        or shutil.disk_usage(temporary).free < 512 * 1024 ** 2):
    temporary = Path('/tmp')
with tempfile.TemporaryDirectory(prefix='gtos-',dir=temporary) as temp:
    root = Path(temp)
    supply = root/'supply'
    work = root/'run'
    supply.mkdir()
    work.mkdir()
    # Keep verified executables and the NVMe base outside QEMU's writable root.
    disk = json.loads((base/'checksums.json').read_text(encoding='utf-8'))['vm/assets.img']
    run('prepare', supply, ['-c', """
import hashlib,json,runpy,shutil,sys,pathlib
src=pathlib.Path(sys.argv[1])
dest=pathlib.Path('qemu')
shutil.copytree(src,dest)
shutil.copyfile(sys.argv[2],"forward.py")
for name in ['lib/ld-linux-x86-64.so.2','qemu-system-x86_64']:
    path=dest/name
    path.chmod(0o555)
    if hashlib.sha256(path.read_bytes()).digest()!=hashlib.sha256((src/name).read_bytes()).digest():
        raise ValueError('QEMU file copy failed')
    print('Prepared',name,flush=True)
prepare_disk=runpy.run_path(sys.argv[3])['prepare_disk']
cached=sys.argv[6]=='runtime' and prepare_disk(pathlib.Path(sys.argv[4]),
                                              pathlib.Path('assets.img'),json.loads(sys.argv[5]))
print('NVMe base:', 'verified runtime copy' if cached else 'package',flush=True)
""",source,tools/'content-proxy-forward-20261116.py',tools/'web_session.py',
         base/'vm'/'assets.img',json.dumps(disk),'runtime' if temporary != Path('/tmp') else 'package'],
        [], [source,tools,base/'vm'], 120)
    target = supply/'qemu'
    emulator = target/'qemu-system-x86_64'
    loader = target/'lib/ld-linux-x86-64.so.2'

    # The restricted VM talks to a host-side relay through one private Unix socket.
    sockroot = root/'relay'
    sockroot.mkdir()
    sock = sockroot/'relay.sock'
    proxy_cmd = [python,'-I','-B',tools/'gtos_content_https_proxy.py']
    if mode == 'show':
        proxy_cmd = [python,'-I','-B',tools/'session_relay.py',session]
    proxy_cmd += ['--socket',sock,'--seconds',str(relay_seconds),'--parent-pipe','--ipv4-only']
    if options == ['mapped']:
        proxy_cmd += ['--host-mapped-dns']
    elif via_proxy:
        proxy_cmd += ['--upstream', options[1]]
    for domain in domains:
        proxy_cmd += ['--allow',domain]
    with (session/'connections.log').open('xb') as log:
        proxy = subprocess.Popen(proxy_cmd,stdin=subprocess.PIPE,stdout=log,stderr=subprocess.STDOUT)
        try:
            for _ in range(200):
                if sock.is_socket():
                    break
                if proxy.poll() is not None:
                    raise RuntimeError('Relay startup failed')
                time.sleep(.05)
            else:
                raise TimeoutError('Relay did not listen')
            (session/'stage.txt').write_text(str(work),encoding='utf-8')
            run('web',work,[tools/'display.py',mode,session,supply,sock,os.readlink('/proc/self/ns/net')],
                [emulator,loader,'/bin/sh'],[supply,sockroot,tools,base/'vm',session],
                guard_seconds,{'QEMU_MODULE_DIR':target/'modules','PATH':'/usr/bin:/bin'})
        finally:
            proxy.stdin.close()
            if proxy.poll() is None:
                try:
                    proxy.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    proxy.kill()
                    proxy.wait()
            for name in ('qemu.log','debugcon.log','argv.json','dispatch.ppm','resident.ppm',
                         'test.ppm','session-end.txt'):
                path=work/'vm'/name
                if path.is_file() and not path.is_symlink():
                    shutil.copyfile(path,session/name)
        if proxy.returncode:
            raise RuntimeError('Relay exited abnormally')
