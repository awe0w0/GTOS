#!/usr/bin/env python3
"""Build a self-contained removable-media EFI app and an isolated GPT/FAT32 disk."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MODULES = ('apps/catch.gtapp', 'obj/native/fault.elf', 'obj/native/peer.elf',
           'obj/browser-probe/browser-probe.elf')


def load_plan(data):
    """Accept only the identity-linked i386 GTOS kernel, with a file-backed entry."""
    if len(data) < 52 or data[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError('expected ELF32 little-endian kernel')
    kind, machine, version, entry, offset, _, _, eh, ph, count = struct.unpack_from('<HHIIIIIHHH', data, 16)
    if (kind, machine, version, eh, ph) != (2, 3, 1, 52, 32) or offset + ph*count > len(data):
        raise ValueError('invalid i386 program header table')
    segments = []
    last, executable = 0x100000, False
    for i in range(count):
        kind, start, va, pa, size, memory, flags, _ = struct.unpack_from('<8I', data, offset+i*ph)
        if kind in (2, 3):
            raise ValueError('dynamic kernel')
        if kind != 1:
            continue
        if (va != pa or pa < last or not memory or size > memory or start+size > len(data)
                or pa+memory > 0x4000000):
            raise ValueError('invalid or overlapping kernel load range')
        segments.append((pa, start, size))
        executable |= bool((flags & 1) and pa <= entry < pa+size)
        last = pa+memory
    if not executable or segments[0][0] != 0x100000:
        raise ValueError('invalid GTOS base or entry')
    return entry, (last-0x100000+4095)//4096, segments


def digest(data):
    return hashlib.sha256(data).hexdigest()


def build(tree, out, work, profile, browser_package=None):
    def run(*args):
        subprocess.run(args, cwd=work, check=True)

    kernel = (tree/'GTOS.bin').read_bytes()
    entry, pages, segments = load_plan(kernel)
    options = 'GTOS live uefi pae'
    browser = None
    if browser_package:
        if profile != 'qemu':
            raise ValueError('the browser NVMe disk is only supported by the PC VM')
        # This image contains the GTOS x86 ChromeMain executable, resources and a split profile.
        digest_expected = 'dc2bdf1592c2422dfcb321c932d82c3c1d8a39d851c0e9b3307230554f29d9f8'
        sha = hashlib.sha256()
        with (browser_package/'assets.img').open('rb') as source, (out/'chromium.img').open('xb') as target:
            for part in iter(lambda: source.read(1024*1024), b''):
                sha.update(part)
                target.write(part)
        if sha.hexdigest() != digest_expected:
            raise ValueError('GTOS Chromium package identity mismatch')
        browser = sha.hexdigest()
        options = ('GTOS uefi pae tcg-reset-mtrrs desktop-browser chromium-browser content-assets '
                   'content-profile-write content-threads content-nvme content-image-file '
                   'content-split-profile content-profile-small-blocks content-assets-large-blocks host-files')
    elif profile in ('qemu', 'test-high'):
        options += ' tcg-reset-mtrrs nvme-files pae-probe'
    if profile == 'log':
        options += ' bootlog serial'
    payload = {'kernel_data': kernel}
    for index, name in enumerate(MODULES):
        data = (tree/name).read_bytes()
        if not data or len(data) > 65536 or (index and not data.startswith(b'\x7fELF')):
            raise ValueError('invalid native module: '+name)
        payload['module'+str(index)] = data
    header = ['#define KERNEL_BASE 0x100000', '#define KERNEL_PAGES %d' % pages,
              '#define KERNEL_ENTRY %d' % entry, 'static const char options[] = "%s";' % options,
              'typedef struct { uint32_t address, offset, bytes; } Segment;',
              'static const Segment segments[] = {']
    header.extend('    {%d,%d,%d},' % item for item in segments)
    header.append('};')
    if profile == 'test-high':
        header.append('#define GTOS_TEST_HIGH_SURFACE 1')
    if profile == 'log':
        header.append('#define GTOS_EFI_DIAGNOSTIC 1')
    asm = ['.section .rdata,"dr"']
    for key, data in payload.items():
        (work/key).write_bytes(data)
        asm.extend(['.balign 16', '.globl '+key, key+':', '.incbin "'+key+'"'])
        header.append('extern const uint8_t %s[%d];' % (key, len(data)))
    header.append('static const struct {const void *data; uint32_t bytes;} modules[] = {')
    header.extend('    {%s,sizeof(%s)},' % (key, key) for key in list(payload)[1:])
    header.append('};')
    (work/'payload.h').write_text('\n'.join(header)+'\n')
    (work/'payload.S').write_text('\n'.join(asm)+'\n')
    src = ROOT/'arch/uefi'
    clang = os.environ.get('CLANG', 'clang')
    link = os.environ.get('LLD_LINK', 'lld-link')
    for unit in (src/'loader.c', src/'entry.S', work/'payload.S'):
        run(clang, '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-fno-stack-protector',
            '-fno-builtin', '-mno-red-zone', '-Os', '-Wall', '-Werror', '-I.', '-c', unit,
            '-o', unit.stem+'.obj')
    boot = out/'EFI/BOOT'
    boot.mkdir(parents=True)
    efi = boot/'BOOTX64.EFI'
    run(link, '/subsystem:efi_application', '/entry:efi_main', '/nodefaultlib', '/timestamp:0',
        '/out:'+str(efi), 'loader.obj', 'entry.obj', 'payload.obj')
    pe = efi.read_bytes()
    pos = struct.unpack_from('<I', pe, 60)[0]
    if (pe[pos:pos+6] != b'PE\0\0\x64\x86' or struct.unpack_from('<H', pe, pos+92)[0] != 10
            or any(data not in pe for data in payload.values())):
        raise ValueError('invalid x64 EFI application or missing payload')

    disk = out/'GTOS-UEFI.raw'
    with disk.open('xb') as stream:
        stream.truncate(68*1024**2)
    run('sgdisk', '--clear', '--new=1:2048:133119', '--typecode=1:ef00',
        '--change-name=1:GTOS EFI', disk)
    run('sgdisk', '--verify', disk)
    esp = str(disk)+'@@1048576'
    run('mformat', '-i', esp, '-F', '-T', '131072', '-H', '2048', '-v', 'GTOSBOOT', '::')
    run('mcopy', '-i', esp, '-s', out/'EFI', '::/')
    run('mcopy', '-i', esp, '::/EFI/BOOT/BOOTX64.EFI', 'readback.efi')
    if (work/'readback.efi').read_bytes() != pe:
        raise ValueError('EFI partition readback mismatch')
    manifest = dict(options=options, entry=hex(entry), kernel_pages=pages, profile=profile,
                    sha256={**{k: digest(v) for k, v in payload.items()},
                            efi.name: digest(pe), disk.name: digest(disk.read_bytes())})
    if browser:
        manifest['sha256']['chromium.img'] = browser
    (out/'identity.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(json.dumps(manifest))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, default=ROOT)
    parser.add_argument('--profile', choices=('live', 'log', 'qemu', 'test-high'), default='live',
                        help='test-high is a headless QEMU physical readback fixture only')
    parser.add_argument('--browser-package', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        build(args.tree.resolve(), args.output.resolve(), Path(tmp).resolve(), args.profile, args.browser_package)
