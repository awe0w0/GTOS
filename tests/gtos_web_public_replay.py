"""Replay a six-tab --public-tabs capture and optional alternate Bing layouts."""
from pathlib import Path
import runpy
import sys
import unittest

from PIL import Image


live = runpy.run_path(str(Path(__file__).with_name('gtos_web_tabs_live.py')))
page = live['public_page']
TABS = ('news', 'python', 'rust', 'baidu', 'bing', 'bilibili')


def capture(path):
    with Image.open(path) as image:
        if image.size != (800, 600):
            raise ValueError('Unexpected desktop size')
        return image.convert('RGB')


class PublicTabs(unittest.TestCase):
    def test_switches(self):
        lines = (output / 'public-tabs.tsv').read_text(encoding='ascii').splitlines()
        self.assertEqual(len(lines), 60)
        for i, row in enumerate(lines):
            turn, name, ms = row.split()
            self.assertEqual((int(turn), name), (i // 6, TABS[i % 6]))
            self.assertTrue(0 < float(ms) <= 45100)

    def test_content_and_close(self):
        for name in TABS:
            shots = ['public-0-' + name, 'public-9-' + name,
                     'steady-news' if name == 'news' else 'body-' + name]
            if name != TABS[-1]:
                shots.append('returned-' + name)
            for shot in shots:
                with self.subTest(shot=shot):
                    image = capture(output / (shot + '.png'))
                    self.assertEqual([tab for tab in TABS if page(image, tab)], [name])
                    image.paste('white', (224, 294, 652, 530))
                    self.assertFalse(page(image, name))

    def test_modal(self):
        before = capture(output / 'before-dismiss.png')
        after = capture(output / 'body-bilibili.png')
        self.assertTrue(live['close_icon'](before))
        self.assertFalse(page(before, 'bilibili'))
        self.assertFalse(live['close_icon'](after))
        self.assertTrue(page(after, 'bilibili'))

    def test_search_layouts(self):
        for path in [output / 'body-bing.png', output / 'returned-bing.png', *alternates]:
            with self.subTest(path=path):
                image = capture(path)
                self.assertTrue(page(image, 'bing'))
                # Remove one of the logo, query, selected caption and underline.
                y = next(y for y in (330, 358, 373)
                         if image.getpixel((265, y + 1)) == (242, 80, 34))
                for area in ((258, 325, 282, 394), (430, 326, 470, 396),
                             (239, y + 49, 390, y + 70), (239, y + 76, 390, y + 82)):
                    partial = image.copy()
                    partial.paste('white', area)
                    self.assertFalse(page(partial, 'bing'))


if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit('Usage: gtos_web_public_replay.py PUBLIC_OUTPUT [BING_CAPTURE ...]')
    output, *alternates = map(Path, sys.argv[1:])
    unittest.main(argv=sys.argv[:1])
