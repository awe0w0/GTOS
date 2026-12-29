"""Check the close sequence and challenge the page detector with real stale frames.

Run from the unpacked kit with its Python and a saved --daily output directory.
The timing tables are in milliseconds. Review the site's actual content as well.
"""
from pathlib import Path
import runpy
import sys
import unittest

from PIL import Image


live = runpy.run_path(str(Path(__file__).with_name('gtos_web_tabs_live.py')))
SAMPLES = {'news': 'steady-news', 'mdn': 'mdn-40', 'git': 'git-70', 'go': 'go-55',
           'movie': 'movie-65', 'shop': 'shop-105'}


def capture(name):
    with Image.open(output / (name + '.png')) as frame:
        if frame.size != (800, 600):
            raise ValueError('Unexpected screen size for ' + name)
        return frame.convert('RGB')


class DailyPages(unittest.TestCase):
    def test_timing_tables(self):
        def check(name, expected):
            rows = (output / name).read_text(encoding='ascii').splitlines()
            self.assertEqual(len(rows), len(expected))
            for row, pair in zip(rows, expected):
                first, second, ms = row.split()
                self.assertEqual((first, second), pair)
                self.assertGreater(int(ms), 0)

        pages = list(SAMPLES)
        check('pages.tsv', [(name, str(i)) for i, name in enumerate(pages[1:], 2)])
        check('returns.tsv', [('return', name) for name in pages[1:]]
              + [('close-to', name) for name in reversed(pages[:-1])])

    def test_restore_and_close(self):
        for name, sample in SAMPLES.items():
            addr = live['address_prefix'](capture(sample))
            frames = (['news-' + site for site in SAMPLES if site != name] + ['back-to-news']
                      if name == 'news' else [name + '-return', name + '-end'])
            for shot in [sample] + frames:
                with self.subTest(shot=shot):
                    self.assertTrue(live['daily_document'](capture(shot), name, addr))

    def test_stale_content(self):
        for name, sample in SAMPLES.items():
            expected = capture(sample)
            addr = live['address_prefix'](expected)
            blank = expected.copy()
            blank.paste('white', (224, 294, 652, 530))
            self.assertFalse(live['daily_document'](blank, name, addr), name)
            for other, stale in SAMPLES.items():
                if other == name:
                    continue
                with self.subTest(expected=name, stale=other):
                    frame = capture(stale)
                    self.assertNotEqual(live['address_prefix'](frame), addr)
                    self.assertFalse(live['daily_document'](frame, name, addr))
                    frame.paste(expected.crop((218, 200, 669, 294)), (218, 200))
                    self.assertEqual(live['address_prefix'](frame), addr)
                    self.assertFalse(live['daily_document'](frame, name, addr))


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('Usage: gtos_web_daily_replay.py DAILY_OUTPUT')
    output = Path(sys.argv.pop())
    unittest.main()
