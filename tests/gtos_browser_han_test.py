#!/usr/bin/env python3
"""Exercise the production converter against the pinned font collection."""

import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

from fontTools.ttLib import TTFont

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import gtos_browser_han as han


class HanWebTest(unittest.TestCase):
    def test_reject_changed_collection_before_publishing(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / 'other.ttc'
            source.write_bytes(b'not the approved collection')
            out = source.with_suffix('.otf')
            with self.assertRaisesRegex(ValueError, 'pinned'):
                han.build(source, out)
            self.assertFalse(out.exists())

    def test_real_subset_and_reuse(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'GTOSHanWeb.otf'
            han.build(collection, out)
            self.assertLessEqual(out.stat().st_size, han.MAX_BYTES)
            with TTFont(out) as font:
                self.assertEqual(font['name'].getDebugName(6), 'GTOSHanWeb-Regular')
                self.assertEqual(font['CFF '].cff.fontNames, ['GTOSHanWeb-Regular'])
                cmap = font.getBestCmap()
                for char in '你好世界浏览器网页关注视频，。！「」ゲーム':
                    self.assertGreater(font.getGlyphID(cmap[ord(char)]), 0, char)
                self.assertFalse(any(point in cmap for point in range(32, 127)))
            before = hashlib.sha256(out.read_bytes()).digest()
            with self.assertRaises(FileExistsError):
                han.build(collection, out)
            self.assertEqual(hashlib.sha256(out.read_bytes()).digest(), before)
            link = out.with_name('link.otf')
            link.symlink_to(out.with_name('missing.otf'))
            with self.assertRaises(FileExistsError):
                han.build(collection, link)
            self.assertTrue(link.is_symlink())
            self.assertFalse(link.exists())


if __name__ == '__main__':
    collection = Path(sys.argv.pop(1))
    unittest.main(verbosity=2)
