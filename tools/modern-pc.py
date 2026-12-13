#!/usr/bin/env python3
"""Boot a standalone GTOS GPT disk using x64 OVMF. No raw host devices."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


def machine(args, work):
    disk = args.disk.resolve(strict=True)
    if not disk.is_file() or ',' in str(disk):
        raise ValueError('expected a regular GTOS image')
    record = json.loads(disk.with_name('identity.json').read_text())
    if hashlib.sha256(disk.read_bytes()).hexdigest() != record['sha256'][disk.name]:
        raise ValueError('GTOS disk hash mismatch')
    fw = args.firmware.resolve(strict=True)
    if ',' in str(fw) or ',' in str(work):
        raise ValueError('commas in QEMU paths are unsupported')
    with (work/'vars.fd').open('xb') as target:
        with (fw/'OVMF_VARS.fd').open('rb') as source:
            shutil.copyfileobj(source, target)
    memory = {'compact': 8192, 'host': 65536, 'issue8': 16384}[args.profile]
    cpu = 'max,vendor=AuthenticAMD'
    qemu = [args.qemu]
    if args.loader:
        qemu = [args.loader, '--library-path', args.library_path] + qemu
    if args.data:
        qemu.extend(['-L', args.data])
    # Q35 provides PCIe, AHCI and ACPI. The BootOrder contains only NVMe.
    # Expose the whole address map without reserving 64 GiB of host swap.
    qemu += ['-name', 'GTOS UEFI - '+args.profile, '-machine', 'q35,memory-backend=ram',
             '-object', 'memory-backend-ram,id=ram,size=%dM,reserve=off' % memory,
             '-accel', 'tcg,thread=multi',
             '-cpu', cpu, '-smp', '8,sockets=1,cores=8,threads=1', '-m', str(memory),
             '-nodefaults', '-nic', 'none', '-monitor', 'none', '-no-reboot',
             '-device', 'qemu-xhci', '-device', 'VGA,vgamem_mb=32',
             '-drive', 'if=pflash,unit=0,format=raw,readonly=on,file='+str(fw/'OVMF_CODE.fd'),
             '-drive', 'if=pflash,unit=1,format=raw,file='+str(work/'vars.fd'),
             '-drive', 'if=none,id=os,format=raw,readonly=on,file='+str(disk),
             '-device', 'nvme,drive=os,serial=GTOSUEFI,bootindex=1',
             '-debugcon', 'file:'+str(work/'debugcon.log'), '-global', 'isa-debugcon.iobase=0xe9',
             '-serial', 'file:'+str(work/'serial.log'), '-display', args.display]
    if args.profile == 'issue8':
        qemu += ['-device', 'secondary-vga,vgamem_mb=16']
    if args.test:
        qemu += ['-qmp', 'unix:'+str(work/'qmp.sock')+',server=on,wait=off']
    return qemu, memory, record


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disk', type=Path)
    parser.add_argument('--firmware', type=Path, default='/usr/share/OVMF')
    parser.add_argument('--profile', choices=('compact','host','issue8'), default='compact')
    parser.add_argument('--display', default='gtk,zoom-to-fit=on')
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--loader')
    parser.add_argument('--library-path')
    parser.add_argument('--data')
    parser.add_argument('--test', type=Path)
    args = parser.parse_args()
    if args.test:
        import sys
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tests'))
        from direct_uefi_qemu import verify
        work = args.test.resolve()
        work.mkdir()
        verify(*machine(args, work), work)
    else:
        work = Path(tempfile.mkdtemp(prefix='gtos-uefi-'))
        print('Firmware variables and logs:', work, flush=True)
        raise SystemExit(subprocess.call(machine(args, work)[0]))
