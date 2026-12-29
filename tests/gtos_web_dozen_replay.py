"""Replay the twelve-tab session from its unpacked kit. No network needed."""
from pathlib import Path
import runpy
import sys
import unittest

from PIL import Image


live = runpy.run_path(str(Path(__file__).with_name('gtos_web_tabs_live.py')))
SITES = [*live['PAGES'], *live['EXTRA_PAGES']]


def recorded(name):
    with Image.open(output / (name + '.png')) as image:
        if image.size != (800, 600):
            raise ValueError('Unexpected size for ' + name)
        return image.convert('RGB')


class TabTraversal(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        session = Path((output / 'session.txt').read_text(encoding='utf-8').strip()).resolve()
        if session.parent != Path.cwd() / 'sessions' or (session / 'public-https.enabled').exists():
            raise ValueError('Expected the original kit with the public grant revoked')
        live['check_session'](session, output, 0)
        live['check_connections']((session / 'debugcon.log').read_bytes().splitlines(),
                                  (session / 'connections.log').read_bytes().splitlines())
        cls.pages = {name: recorded('steady-' + name) for name in SITES}

    def test_extra_tabs(self):
        if not extra:
            self.skipTest('Twelve-tab session')
        for label, color in (('red', (255, 0, 0)), ('lime', (0, 255, 0)),
                             ('blue', (0, 0, 255)), ('teal', (0, 128, 128))):
            self.assertTrue(live['new_tab_surface'](recorded('blank-' + label)))
            for name in ('full-' + label, 'full-last' if label == 'teal' else 'back-' + label):
                body = recorded(name).crop((228, 302, 642, 515))
                self.assertEqual(body.getextrema(), tuple((c, c) for c in color), name)
        for name, site in (('full-news', 'news'), ('back-movie', 'movie')):
            addr = live['address_prefix'](self.pages[site])
            self.assertTrue(live['dozen_document'](recorded(name), site, addr))

    def test_sequence(self):
        actions = [('next', name) for name in SITES]
        actions += [('prev', name) for name in reversed(SITES[:-1])] + [('prev', SITES[-1])]
        actions += [('first-tab', SITES[0]), ('last-tab', SITES[-1])]
        actions += [('close-to', name) for name in reversed(SITES[:-1])]
        rows = (output / 'dozen.tsv').read_text(encoding='ascii').splitlines()
        self.assertEqual(len(rows), 37)
        self.assertEqual(len(rows), len(actions))
        for row, expected in zip(rows, actions):
            op, site, elapsed = row.split()
            self.assertEqual((op, site), expected)
            self.assertTrue(0 < float(elapsed) <= 55000)
            self.assertTrue(live['dozen_document'](recorded(op + '-' + site), site,
                                                   live['address_prefix'](self.pages[site])), row)

    def test_labels_require_live_content(self):
        prefix = live['address_prefix']
        check = live['dozen_document']
        self.assertEqual(len(set(map(prefix, self.pages.values()))), 12)
        for name, expected in self.pages.items():
            addr = prefix(expected)
            self.assertTrue(check(expected, name, addr))
            blank = expected.copy()
            blank.paste('white', (224, 294, 652, 530))
            self.assertFalse(check(blank, name, addr), name)
            for source, previous in self.pages.items():
                if name == source:
                    continue
                with self.subTest(expected=name, previous=source):
                    self.assertFalse(check(previous, name, addr))
                    stale = previous.copy()
                    stale.paste(expected.crop((218, 200, 669, 294)), (218, 200))
                    self.assertEqual(prefix(stale), addr)
                    self.assertFalse(check(stale, name, addr))


if __name__ == '__main__':
    extra = sys.argv[-1] == '--sixteen'
    if extra:
        sys.argv.pop()
    if len(sys.argv) != 2:
        raise SystemExit('Usage: gtos_web_dozen_replay.py DOZEN_OUTPUT [--sixteen]')
    output = Path(sys.argv.pop()).resolve()
    unittest.main(verbosity=2)
