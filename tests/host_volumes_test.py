"""Exercise the actual, bounded read-only desktop volume service."""
from pathlib import Path
import os
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from host_volumes import HostVolumes, HEADER, ENTRY


class HostTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.volumes = [self.root]
        self.server = HostVolumes(lambda: self.volumes)
        self.drive = self.listing(0)[0][0]

    def reply(self, item, page=0):
        response = self.server.respond(f'G1 87 {item} {page}\n'.encode())
        magic, serial, parent, more, kind, size = HEADER.unpack_from(response)
        self.assertEqual((magic, serial, size), (b'GFS1', 87, len(response)-HEADER.size))
        return kind, response[HEADER.size:], parent, more

    def listing(self, item, page=0):
        kind, payload, _, _ = self.reply(item, page)
        self.assertEqual(kind, 1)
        return list(ENTRY.iter_unpack(payload))

    def test_files_are_read_only(self):
        folder = self.root/'docs'
        folder.mkdir()
        path = folder/'note.txt'
        path.write_bytes(('工作区'*800).encode())
        child = self.listing(self.drive)[0][0]
        file = self.listing(child)[0][0]
        kind, preview, parent, _ = self.reply(file)
        self.assertEqual((kind,parent), (2, child))
        self.assertTrue(preview.decode().startswith('工作区'))
        self.assertLessEqual(len(preview), 2047)
        self.assertEqual(path.read_bytes(), ('工作区'*800).encode())
        self.volumes.clear()
        self.assertEqual(self.reply(file)[0], 0)

    def test_no_paths_or_writes(self):
        for line in (b'G1 1 .. 0\n', b'DEL C:\n', b'G1 1 -1 0\n', b'G1 1 0 0 /etc\n'):
            self.assertEqual(self.server.respond(line), b'')
        self.assertEqual(self.reply(3888)[0], 0)
        self.assertEqual(self.reply(self.drive, 1)[0], 0)
        (self.root/'.private').write_bytes(b'hidden')
        self.assertEqual(self.listing(self.drive), [])

    def test_pagination_and_stale_handles(self):
        for i in range(10):
            (self.root/f'{i}.md').write_bytes(b'preview')
        self.assertEqual(len(self.listing(self.drive)), 7)
        self.assertEqual(len(self.listing(self.drive, 7)), 3)
        self.listing(0)
        self.assertEqual(self.reply(self.drive)[0], 0)

    def test_replaced_link(self):
        path = self.root/'old.txt'
        path.write_bytes(b'original')
        item = self.listing(self.drive)[0][0]
        path.unlink()
        try:
            os.symlink(self.root/'.other', path)
        except OSError:
            self.skipTest('symlinks unavailable')
        self.assertEqual(self.reply(item)[0], 0)
        self.assertEqual(self.listing(self.drive), [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
