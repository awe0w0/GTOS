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
    inputs = getattr(args, 'input', 'usb')
    machine_type = 'q35,memory-backend=ram' + ('' if inputs=='ps2' else ',i8042=off')
    qemu += ['-name', 'GTOS UEFI - '+args.profile, '-machine', machine_type,
             '-object', 'memory-backend-ram,id=ram,size=%dM,reserve=off' % memory,
             '-accel', 'tcg,thread=multi',
             '-cpu', cpu, '-smp', '8,sockets=1,cores=8,threads=1', '-m', str(memory),
             '-nodefaults', '-nic', 'none', '-monitor', 'none', '-no-reboot',
             '-device', 'VGA,vgamem_mb=32',
             '-drive', 'if=pflash,unit=0,format=raw,readonly=on,file='+str(fw/'OVMF_CODE.fd'),
             '-drive', 'if=pflash,unit=1,format=raw,file='+str(work/'vars.fd'),
             '-drive', 'if=none,id=os,format=raw,readonly=on,file='+str(disk),
             '-device', 'nvme,drive=os,serial=GTOSUEFI,bootindex=1',
             '-debugcon', 'file:'+str(work/'debugcon.log'), '-global', 'isa-debugcon.iobase=0xe9',
             '-serial', 'file:'+str(work/'serial.log'), '-display', args.display]
    if inputs == 'split':
        # Separate PCI functions behind bridges, USB2 root port 9 on each.
        for index, (device, name) in enumerate([('kbd','keyboard'), ('mouse','mouse')], 1):
            qemu += ['-device', 'pcie-root-port,id=rp%d,chassis=%d' % (index,index),
                     '-device', 'qemu-xhci,id=hc%d,bus=rp%d,p2=8,p3=8' % (index,index),
                     '-device', 'usb-%s,id=%s,bus=hc%d.0,port=1' % (device,name,index)]
    else:
        qemu += ['-device', 'qemu-xhci,id=xhci']
        if inputs == 'usb':
            qemu += ['-device', 'usb-kbd,id=keyboard,bus=xhci.0,port=1',
                     '-device', 'usb-mouse,id=mouse,bus=xhci.0,port=2']
    if 'chromium.img' in record['sha256']:
        # Keep firmware boot and app data on distinct controllers. The guest
        # can write the private profile, never the packaged volume.
        image = disk.with_name('chromium.img')
        sha = hashlib.sha256()
        with image.open('rb') as source:
            for chunk in iter(lambda: source.read(1024*1024), b''):
                sha.update(chunk)
        if sha.hexdigest() != record['sha256'][image.name]:
            raise ValueError('GTOS Chromium image mismatch')
        qemu[qemu.index('nvme,drive=os,serial=GTOSUEFI,bootindex=1')] = 'virtio-blk-pci,drive=os,bootindex=1'
        private = work/'desktop.img'
        with image.open('rb') as source, private.open('xb') as target:
            shutil.copyfileobj(source, target)
        # Restore only the writable LittleFS tail. An old profile cannot
        # substitute a different Chromium ELF or change the packaged resources.
        profile = getattr(args, 'user_profile', None)
        if profile and profile.exists():
            if not profile.is_file() or profile.is_symlink() or profile.stat().st_size != 64*1024*1024:
                raise ValueError('invalid GTOS desktop profile')
            with private.open('r+b') as target, profile.open('rb') as source:
                target.seek(-64*1024*1024, 2)
                shutil.copyfileobj(source, target)
        qemu += ['-drive', 'if=none,id=apps,format=raw,file='+str(private),
                 '-device', 'nvme,drive=apps,serial=GTOSCHROME',
                 '-chardev', 'socket,id=files,path='+str(work/'hostfs.sock')+',server=on,wait=off'
                 + (',logfile='+str(work/'hostfs.log') if args.test else ''),
                 '-device', 'isa-serial,chardev=files,index=1']
    if args.profile == 'issue8':
        qemu += ['-device', 'secondary-vga,vgamem_mb=16']
    if args.test:
        qemu += ['-qmp', 'unix:'+str(work/'qmp.sock')+',server=on,wait=off']
    return qemu, memory, record


def export_profile(work, target):
    """Publish just the 64 MiB LittleFS partition after QEMU has stopped."""
    source = work/'desktop.img'
    if source.stat().st_size != 320868352 or target.is_symlink():
        raise ValueError('unexpected GTOS profile or source')
    with source.open('rb') as disk, target.open('xb') as volume:
        disk.seek(-64*1024*1024, 2)
        shutil.copyfileobj(disk, volume)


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
    parser.add_argument('--input', choices=('usb','split','ps2'), default='usb')
    parser.add_argument('--test', type=Path)
    parser.add_argument('--user-profile', type=Path)
    args = parser.parse_args()
    if args.test:
        import sys
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tests'))
        from direct_uefi_qemu import verify
        work = args.test.resolve()
        work.mkdir()
        command, memory, record = machine(args, work)
        record['restore'] = bool(args.user_profile and args.user_profile.exists())
        verify(command, memory, record, work)
        if 'chromium.img' in record['sha256']:
            export_profile(work, work/'profile.bin')
    else:
        work = Path(tempfile.mkdtemp(prefix='gtos-uefi-'))
        print('Firmware variables and logs:', work, flush=True)
        command, _, record = machine(args, work)
        status = subprocess.call(command)
        if not status and 'chromium.img' in record['sha256']:
            export_profile(work, work/'profile.bin')
        raise SystemExit(status)
