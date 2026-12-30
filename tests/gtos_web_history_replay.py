"""Check the saved four-site history and tab restore sequence in its original kit."""
from pathlib import Path
import runpy
import sys
import unittest

from PIL import Image


live = runpy.run_path(str(Path(__file__).with_name('gtos_web_tabs_live.py')))
prefix = live['address_prefix']
matches = live['dozen_document']
PAGES = ('blog', 'go', 'wiki', 'w3')


def frame(name):
    with Image.open(output / (name + '.png')) as image:
        if image.size != (800, 600):
            raise ValueError('Unexpected desktop size for ' + name)
        return image.convert('RGB')


class History(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        session = Path((output / 'session.txt').read_text(encoding='utf-8').strip()).resolve()
        if session.parent != Path.cwd() / 'sessions':
            raise ValueError('Run from the kit used for recording')
        live['check_session'](session, output, 0)
        live['check_connections']((session / 'debugcon.log').read_bytes().splitlines(),
                                  (session / 'connections.log').read_bytes().splitlines())
        cls.originals = {'news': frame('steady-news')}
        for name in PAGES:
            cls.originals[name] = frame('visit-' + name + '-settled')

    def check_visit(self, name, label):
        address = prefix(self.originals[name])
        for suffix in ('', '-settled'):
            image = frame(label + suffix)
            with self.subTest(shot=label + suffix):
                self.assertTrue(matches(image, name, address))

    def test_first_and_restored_traversal(self):
        self.assertTrue(live['new_tab_surface'](frame('history-tab')))
        for name in PAGES:
            self.check_visit(name, 'visit-' + name)
        for i in range(2):
            for name in reversed(PAGES[:-1]):
                self.check_visit(name, 'back-%d-%s' % (i, name))
            for name in PAGES[1:]:
                self.check_visit(name, 'forward-%d-%s' % (i, name))
            self.check_visit('news', 'closed-history-%d' % i)
        self.check_visit('w3', 'restored')

    def test_closed_with_forward_entries(self):
        self.check_visit('news', 'closed-middle')
        self.check_visit('go', 'restored-middle')
        self.check_visit('blog', 'back-middle')
        self.check_visit('go', 'forward-middle')
        self.check_visit('wiki', 'forward-1-wiki')
        self.check_visit('w3', 'forward-1-w3')

    def test_address_and_body_must_agree(self):
        self.assertEqual(len(set(map(prefix, self.originals.values()))), 5)
        for name, image in self.originals.items():
            address = prefix(image)
            self.assertTrue(matches(image, name, address))
            blank = image.copy()
            blank.paste('white', (224, 294, 652, 530))
            self.assertFalse(matches(blank, name, address))
            for source, other in self.originals.items():
                if name == source:
                    continue
                with self.subTest(target=name, previous=source):
                    wrong = image.copy()
                    wrong.paste(other.crop((344, 262, 418, 278)), (344, 262))
                    self.assertFalse(matches(wrong, name, address))
                    stale = other.copy()
                    stale.paste(image.crop((344, 262, 418, 278)), (344, 262))
                    self.assertEqual(prefix(stale), address)
                    self.assertFalse(matches(stale, name, address))


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('Usage: gtos_web_history_replay.py HISTORY_OUTPUT')
    output = Path(sys.argv.pop()).resolve()
    unittest.main(verbosity=2)
