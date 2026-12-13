"""Run with python3 tests/direct_uefi_test.py from a fresh scratch directory."""
import argparse
import json
from pathlib import Path
import runpy
import struct
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]/'tools'
builder = runpy.run_path(str(TOOLS/'build-direct-uefi.py'))
load_plan = builder['load_plan']
machine = runpy.run_path(str(TOOLS/'modern-pc.py'))['machine']


def elf():
    image = bytearray(128)
    image[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHH', image, 16, 2, 3, 1, 0x100003, 52, 0, 0, 52, 32, 2)
    struct.pack_into('<8I', image, 52, 1, 116, 0x100000, 0x100000, 8, 4096, 5, 1)
    struct.pack_into('<8I', image, 84, 1, 124, 0x101000, 0x101000, 4, 4100, 6, 1)
    return image


class BootImageTest(unittest.TestCase):
    def test_identity_segments_include_bss(self):
        self.assertEqual(load_plan(elf()), (0x100003, 3, [(0x100000, 116, 8), (0x101000, 124, 4)]))

    def test_truncated(self):
        for size in (0, 51, 115, 127):
            with self.subTest(size=size), self.assertRaises(ValueError):
                load_plan(elf()[:size])

    def test_wrong_abi_and_ranges(self):
        cases = {'x64': (18, 62), 'bss entry': (24, 0x100008), 'nonexec': (76, 4),
                 'interpreter': (84, 3), 'unmapped': (64, 0x200000),
                 'overlap': (72, 4100), 'too small': (72, 7), 'too large': (104, 0x4000000)}
        for case, (offset, value) in cases.items():
            image = elf()
            struct.pack_into('<H' if offset == 18 else '<I', image, offset, value)
            with self.subTest(case=case), self.assertRaises(ValueError):
                load_plan(image)

    def test_browser_package_must_match_the_gtos_build(self):
        with tempfile.TemporaryDirectory() as root:
            work = Path(root)
            (work/'GTOS.bin').write_bytes(elf())
            (work/'assets.img').write_bytes(b'not a GTOS Chrome package')
            with self.assertRaisesRegex(ValueError, 'only supported'):
                builder['build'](work, work, work, 'live', work)
            with self.assertRaisesRegex(ValueError, 'package identity mismatch'):
                builder['build'](work, work, work, 'qemu', work)
            self.assertFalse((work/'identity.json').exists())

    def test_vm_separates_browser_and_boot_disk(self):
        with tempfile.TemporaryDirectory() as root:
            work = Path(root)
            disk = work/'GTOS-UEFI.raw'
            image = work/'chromium.img'
            disk.write_bytes(b'boot')
            image.write_bytes(b'app')
            (work/'OVMF_VARS.fd').write_bytes(b'vars')
            (work/'identity.json').write_text(json.dumps({'sha256': {
                disk.name: builder['digest'](b'boot'), image.name: builder['digest'](b'app')}}))
            args = argparse.Namespace(disk=disk, firmware=work, qemu='qemu-system-x86_64',
                                      loader=None, data=None, profile='compact', display='none', test=None)
            command, memory, _ = machine(args, work)
            self.assertEqual(memory, 8192)
            self.assertIn('i8042=off', ' '.join(command))
            self.assertIn('usb-kbd,id=keyboard,bus=xhci.0,port=1', command)
            self.assertIn('usb-mouse,id=mouse,bus=xhci.0,port=2', command)
            self.assertIn('virtio-blk-pci,drive=os,bootindex=1', command)
            self.assertIn('nvme,drive=apps,serial=GTOSCHROME', command)
            self.assertIn('if=none,id=apps,format=raw,file='+str(work/'desktop.img'), command)
            self.assertNotIn(str(image), ' '.join(command))
            (work/'desktop.img').write_bytes(b'user change')
            self.assertEqual(image.read_bytes(), b'app')
            second = work/'second'
            second.mkdir()
            image.write_bytes(b'bad')
            with self.assertRaisesRegex(ValueError, 'Chromium image mismatch'):
                machine(args, second)
            self.assertFalse((second/'desktop.img').exists())

    def test_vm_checks_image_before_copying_firmware(self):
        with tempfile.TemporaryDirectory() as root:
            work = Path(root)
            disk = work/'GTOS-UEFI.raw'
            disk.write_bytes(b'good')
            (work/'identity.json').write_text(json.dumps({'sha256': {disk.name: builder['digest'](b'good')}}))
            args = argparse.Namespace(disk=disk, firmware=work, qemu='qemu-system-x86_64',
                                      loader=None, data=None, profile='host', display='none', test=None)
            disk.write_bytes(b'evil')
            with self.assertRaisesRegex(ValueError, 'hash mismatch'):
                machine(args, work)
            self.assertFalse((work/'vars.fd').exists())
            disk.write_bytes(b'good')
            (work/'OVMF_VARS.fd').write_bytes(b'copy')
            command, memory, _ = machine(args, work)
            self.assertEqual(memory, 65536)
            self.assertIn('if=none,id=os,format=raw,readonly=on,file='+str(disk.resolve()), command)
            self.assertIn('nvme,drive=os,serial=GTOSUEFI,bootindex=1', command)
            with self.assertRaises(FileExistsError):
                machine(args, work)


if __name__ == '__main__':
    unittest.main(verbosity=2)
