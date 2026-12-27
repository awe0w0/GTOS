import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'gtos_web_vm'))
from extra_sites import allow_for_session, read_extra
import web_session as session


class BrowserExitTest(unittest.TestCase):
    normal = b"""CHROMIUM BROWSER EXIT 00000000
CONTENT TCP HANDLES AFTER REAP 00000000
CONTENT SHELL SLOTS AFTER REAP 00000000
CONTENT SHELL TASKS CREATED 0000015A
CONTENT SHELL TASKS RETIRED 0000015A
CONTENT AP FAULTS 00000000
CONTENT AP FAILURES 00000000
CONTENT SHELL FREE BASELINE 0003DBEA
CONTENT SHELL FREE AFTER REAP 0003DBEA
CONTENT EVENT OBJECTS AFTER REAP 00000000
CONTENT EVENT HANDLES AFTER REAP 00000000
CHROMIUM BROWSER CLEANUP PASS""".splitlines()

    def test_clean_exit(self):
        session.verify_browser_exit(self.normal)

    def test_pae_accounting(self):
        high = [b'CONTENT HIGH FREE BASELINE 001C0000', b'CONTENT HIGH FREE AFTER REAP 001C0000']
        session.verify_browser_exit(high + self.normal, require_high=True)
        for lines in ([], high[:1], high[1:], high * 2,
                      [high[0], b'CONTENT HIGH FREE AFTER REAP 001BFFFF'],
                      [x.replace(b'001C0000', b'00000000') for x in high]):
            with self.subTest(lines=lines), self.assertRaises(RuntimeError):
                session.verify_browser_exit(lines + self.normal, require_high=True)
        with self.assertRaises(RuntimeError):
            session.verify_browser_exit(high[:1] + self.normal)

    def test_dead_renderer_despite_normal_browser_exit(self):
        for msg in (b'[308:308:ERROR:v8_oom.cc:49] V8 javascript OOM (CALL_AND_RETRY_LAST).',
                    b'GTOS Mojo frame exceeds the channel budget: 33554516',
                    b'GTOS Mojo outgoing queue exhausted admitting 16777216 bytes',
                    b'NATIVE USER FAULT id=00000134 vector=0000000D',
                    b'CONTENT SHELL FAULT TASK 00000134 PROCESS 00000134 PC 45813A18',
                    b'[7:7:FATAL:example.cc:12] failed'):
            with self.subTest(msg=msg), self.assertRaisesRegex(RuntimeError, 'Browser fault'):
                session.verify_browser_exit([msg] + self.normal)

    def test_missing_changed_or_repeated_exit_records(self):
        for i, line in enumerate(self.normal):
            changed = line[:-1] + (b'1' if line.endswith(b'0') else b'0')
            for replacement in ([], [changed], [line, line]):
                with self.subTest(line=line, replacement=replacement), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(self.normal[:i] + replacement + self.normal[i+1:])


class SessionTest(unittest.TestCase):
    def test_time_limits_and_warning(self):
        self.assertEqual(session.limits('test'), (600, 660))
        self.assertEqual(session.limits('show'), (28860, 28920))
        with self.assertRaises(ValueError):
            session.limits('other')
        self.assertIsNone(session.warning_minutes(5280))
        self.assertIsNone(session.warning_minutes(28199))
        self.assertEqual(session.warning_minutes(28200), 10)
        self.assertEqual(session.warning_minutes(28799.5), 1)
        self.assertEqual(session.warning_minutes(28900), 0)

    def watch(self, changes, *, exit_status=None):
        self.now = 0
        with tempfile.TemporaryDirectory() as control, mock.patch.object(session, 'time') as clock:
            root = Path(control)
            guest = mock.Mock()
            guest.poll.return_value = exit_status
            clock.monotonic.side_effect = lambda: self.now

            def step(seconds):
                self.assertLess(self.now, 29000)
                self.assertEqual(seconds, .5)
                self.now += session.HEARTBEAT_SECONDS
                beat = root / 'viewer-alive'
                if changes(self.now, root):
                    beat.touch()
                    os.utime(beat, (self.now, self.now))

            clock.sleep.side_effect = step
            return session.watch_viewer(root, guest)

    def test_active_viewer_survives_old_deadline_and_expires_once(self):
        self.assertEqual(self.watch(lambda now, root: True), 'expired')
        self.assertEqual(self.now, 28800)

    def test_close_after_two_hours(self):
        def close(now, root):
            if now == 7200:
                (root / 'close').touch()
            return True

        self.assertEqual(self.watch(close), 'closed')
        self.assertEqual(self.now, 7200)

    def test_missing_and_stale_heartbeats(self):
        for until in (0, 240):
            with self.assertRaisesRegex(RuntimeError, 'heartbeat'):
                self.watch(lambda now, root: now <= until)
            self.assertGreaterEqual(self.now, until + session.VIEWER_TIMEOUT)
            self.assertLess(self.now, until + session.VIEWER_TIMEOUT + session.HEARTBEAT_SECONDS)

    def test_guest_exit_is_not_a_timeout(self):
        for code in (0, 1):
            with self.assertRaisesRegex(RuntimeError, 'unexpectedly'):
                self.watch(None, exit_status=code)
            self.assertEqual(self.now, 0)


class WheelPagingTest(unittest.TestCase):
    def test_one_key_press_and_release_per_direction(self):
        wheel = session.WheelPaging()
        for delta, now, symbol in [(120, 0, 'ff55'), (-120, .2, 'ff56')]:
            self.assertEqual(wheel.packet(delta, now, enabled=True, busy=False),
                             bytes.fromhex('040100000000' + symbol + '040000000000' + symbol))

    def test_touchpad_bursts_focus_and_shortcuts(self):
        wheel = session.WheelPaging()
        def move(delta, now, enabled=True, busy=False):
            return wheel.packet(delta, now, enabled=enabled, busy=busy)
        self.assertFalse(move(60, 0))
        self.assertFalse(move(-60, .01))
        self.assertTrue(move(-60, .02))
        self.assertFalse(move(-360, .03))
        self.assertFalse(move(-60, .5))
        self.assertFalse(move(-120, .55, busy=True))
        self.assertFalse(move(-60, .6))
        self.assertFalse(move(-120, .7, enabled=False))
        self.assertFalse(move(-60, .8))
        self.assertTrue(move(-60, .9))


class ExtraSitesTest(unittest.TestCase):
    def test_session_additions_do_not_change_other_sessions(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            path = root / 'allowed-sites.txt'
            allow_for_session(root, ' Docs.Python.org ')
            allow_for_session(root, 'docs.python.org')
            allow_for_session(root, 'en.docs.python.org')
            self.assertEqual(read_extra(path), ['docs.python.org'])
            allow_for_session(root, 'example.org')
            self.assertEqual(read_extra(path), ['docs.python.org', 'example.org'])
            self.assertEqual(read_extra(root / 'next' / path.name), [])
            original = path.read_bytes()
            for name in ('x.com\ny.com', 'x.com:8443', '127.0.0.1', 'home.arpa', 'db.lan'):
                with self.assertRaises(ValueError):
                    allow_for_session(root, name)
            self.assertEqual(path.read_bytes(), original)
            self.assertEqual(list(root.iterdir()), [path])

    def test_overflow_and_failed_publish_preserve_last_list(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            path = root / 'allowed-sites.txt'
            path.write_text('\n'.join(f'www{i}.org' for i in range(64)))
            original = path.read_bytes()
            with self.assertRaises(ValueError):
                allow_for_session(root, 'other.org')
            self.assertEqual(path.read_bytes(), original)
            path.write_text('first.example.org')
            with mock.patch.object(Path, 'replace', side_effect=OSError('busy')), self.assertRaises(OSError):
                allow_for_session(root, 'second.example.org')
            self.assertEqual(read_extra(path), ['first.example.org'])
            self.assertEqual(list(root.iterdir()), [path])

    def test_optional_sites_and_count_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'my-sites.txt'
            self.assertEqual(read_extra(path), [])
            path.write_text('# comment\n\n Docs.Python.org \ndocs.python.org\n', encoding='utf-8-sig')
            self.assertEqual(read_extra(path), ['docs.python.org'])
            names = [f'site-{n}.example.org' for n in range(65)]
            path.write_text('\n'.join(names[:-1]))
            self.assertEqual(read_extra(path), names[:-1])
            path.write_text('\n'.join(names))
            with self.assertRaises(ValueError):
                read_extra(path)

    def test_reject_invalid_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'my-sites.txt'
            for bad in ['https://example.org/', '*.example.org', 'example.org:443',
                        '127.0.0.1', 'localhost', 'dev.local', 'lan.home.arpa',
                        '--allow', 'a' * 64 + '.org', '#' * 8193]:
                with self.subTest(value=bad[:80]):
                    path.write_text('example.org\n' + bad)
                    with self.assertRaises(ValueError):
                        read_extra(path)
            # The guarded Linux test root does not permit creating symlinks.
            alias = Path('/proc/self/exe')
            if not alias.is_symlink():
                alias = path.with_name('alias.txt')
                alias.symlink_to(path)
            with self.assertRaisesRegex(ValueError, '不允许使用链接'):
                read_extra(alias)


if __name__ == '__main__':
    unittest.main()
