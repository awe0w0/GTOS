"""Reject corrupt captures using a real --mixed run, without changing it."""
import contextlib
from functools import lru_cache
import io
from pathlib import Path
import runpy
import sys
import unittest


soak = runpy.run_path(str(Path(__file__).with_name('gtos_web_soak_replay.py')))
live = soak['live']


class SoakReplay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Refuse to treat an already broken input as a successful control.
        with contextlib.redirect_stdout(io.StringIO()) as table:
            soak['replay'](output)
        if len(table.getvalue().splitlines()) != 1 + soak['ROUNDS'] // soak['INTERVAL']:
            raise AssertionError('Wrong number of sample groups')
        cls.session = Path((output / 'session.txt').read_text(encoding='utf-8').strip())

    def test_switches(self):
        rows = (output / 'many.tsv').read_text(encoding='ascii').splitlines()
        check = live['check_switches']
        with self.assertRaisesRegex(RuntimeError, 'Missing switch'):
            check(rows[1:], soak['ROUNDS'])
        for change in (rows[1], '1 news 500', '0 news nan', '0 news inf', '0 news 40001'):
            with self.subTest(first=change), self.assertRaisesRegex(RuntimeError, 'Unexpected switch'):
                check([change, *rows[1:]], soak['ROUNDS'])

    def test_reload(self):
        rows = (output / 'reload.tsv').read_text(encoding='ascii').splitlines()
        with self.assertRaisesRegex(ValueError, 'reload records'):
            soak['parse_reloads'](rows[:-1])
        for change in (rows[1], '50 2 nan 1', '50 2 inf 1', '50 2 -1 1', '50 2 0 1', '50 2 3'):
            with self.subTest(first=change), self.assertRaisesRegex(ValueError, 'Invalid reload'):
                soak['parse_reloads']([change, *rows[1:]])

    def test_wrong_page(self):
        @lru_cache(maxsize=24)
        def read(name):
            return soak['image_at'](output, name)

        for target, other in [('switch-0-news', 'switch-0-blog'), ('changed-50', 'loaded-50'),
                              ('reloaded-50', 'changed-50'), ('new-50', 'first-news'),
                              ('closed-50', 'switch-0-news'), ('closed-baidu', 'switch-0-baidu')]:
            message = 'New tab' if target == 'new-50' else target
            with self.subTest(target=target), self.assertRaisesRegex(ValueError, message):
                soak['check_capture'](lambda name: read(other if name == target else name), soak['ROUNDS'])

    def test_connections(self):
        debug = (self.session / 'debugcon.log').read_bytes().splitlines()
        relay = (self.session / 'connections.log').read_bytes().splitlines()
        with self.assertRaisesRegex(RuntimeError, 'exhausted'):
            live['check_connections'](debug, relay + [b'CONNECT_LIMIT'])
        with self.assertRaisesRegex(RuntimeError, 'Missing relay traffic'):
            live['check_connections'](debug, [])
        with self.assertRaisesRegex(RuntimeError, 'Missing TCP counters'):
            live['check_connections'](debug + [b'CONTENT TCP LIMIT HITS 00000001'], relay)

    def test_clean_exit_after_failure(self):
        verify = runpy.run_path('tools/web_session.py')['verify_browser_exit']
        debug = (self.session / 'debugcon.log').read_bytes().splitlines()
        with self.assertRaisesRegex(RuntimeError, 'Browser fault'):
            verify([b'NATIVE USER FAULT', *debug])
        for label, reason in [(b'CONTENT SHELL TASKS RETIRED ', 'not retired'),
                              (b'CONTENT HIGH FREE AFTER REAP ', 'not reclaimed')]:
            with self.subTest(counter=label), self.assertRaisesRegex(RuntimeError, reason):
                verify([label + b'00000000' if line.startswith(label) else line for line in debug])


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('Usage from the unpacked package: gtos_web_soak_controls.py MIXED_OUTPUT')
    output = Path(sys.argv[1]).resolve()
    unittest.main(argv=sys.argv[:1], verbosity=2)
