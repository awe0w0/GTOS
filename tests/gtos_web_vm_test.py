import errno
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'gtos_web_vm'))
from extra_sites import (allow_for_session, needs_host_dns, read_extra, recent_refusals,
                         session_domains, set_public_mode)
import web_session as session


class ResourceDiskTest(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.source = Path(root.name) / 'source'
        self.dest = Path(root.name) / 'assets.img'
        self.data = b'GTOS' * 262145
        self.source.write_bytes(self.data)
        self.expected = dict(bytes=len(self.data), sha256=hashlib.sha256(self.data).hexdigest())
        usage = mock.patch.object(session.shutil, 'disk_usage')
        self.usage = usage.start().return_value
        self.addCleanup(usage.stop)
        self.usage.free = len(self.data) + session.VM_FREE_RESERVE

    def prepare(self):
        return session.prepare_disk(self.source, self.dest, self.expected)

    def tearDown(self):
        self.assertEqual(self.source.read_bytes(), self.data)

    def test_checked_readonly_copy_at_space_boundary(self):
        self.assertTrue(self.prepare())
        self.assertEqual(self.dest.read_bytes(), self.data)
        self.assertEqual(self.dest.stat().st_mode & 0o777, 0o444)

    def test_keep_room_for_guest(self):
        self.usage.free -= 1
        self.assertFalse(self.prepare())
        self.assertFalse(self.dest.exists())

    def test_no_clobber(self):
        self.dest.write_bytes(b'existing')
        with self.assertRaises(FileExistsError):
            self.prepare()
        self.assertEqual(self.dest.read_bytes(), b'existing')

    def test_bad_size_refused_before_copy(self):
        self.expected['bytes'] += 1
        with self.assertRaisesRegex(ValueError, 'Invalid'):
            self.prepare()
        self.assertFalse(self.dest.exists())

    def test_drift_during_copy(self):
        def drift(src, dst, chunk):
            dst.write(b'!' + src.read()[1:])
        with mock.patch.object(session.shutil, 'copyfileobj', drift):
            with self.assertRaisesRegex(ValueError, 'verification'):
                self.prepare()
        self.assertFalse(self.dest.exists())

    def test_partial_copy_space_failure_only(self):
        for code in (errno.ENOSPC, errno.EIO):
            def abort(src, dst, chunk):
                dst.write(src.read(64))
                raise OSError(code, 'failed')
            with mock.patch.object(session.shutil, 'copyfileobj', abort):
                if code == errno.ENOSPC:
                    self.assertFalse(self.prepare())
                else:
                    with self.assertRaises(OSError):
                        self.prepare()
            self.assertFalse(self.dest.exists())


class DisplayWriterTest(unittest.TestCase):
    def setUp(self):
        self.errors = []
        self.stream = mock.Mock()
        self.writer = session.DisplayWriter(self.stream, self.errors.append)

    def tearDown(self):
        self.writer.stop()
        if self.writer.ident is not None:
            self.writer.join(3)
            self.assertFalse(self.writer.is_alive())

    def test_stalled_pipe_does_not_hold_the_queue_and_short_writes_resume(self):
        received = bytearray()
        entered, resume, complete = threading.Event(), threading.Event(), threading.Event()
        def short(fd, data):
            entered.set()
            if not resume.wait(3):
                raise OSError('producer blocked')
            received.extend(data[:3])
            if len(received) >= 13:
                complete.set()
            return len(data[:3])
        with mock.patch.object(session.os, 'write', short):
            self.writer.start()
            self.writer.send(b'press')
            try:
                self.assertTrue(entered.wait(3))
                self.writer.send(b'move')
                self.writer.send(b'lift')
            finally:
                resume.set()
            self.assertTrue(complete.wait(3))
        self.assertEqual(received, b'pressmovelift')
        self.assertEqual(self.errors, [])

    def test_queue_full_reports_once_and_never_resumes_a_partial_stream(self):
        self.writer.send(bytes(self.writer.BUFFER_LIMIT))
        with self.assertRaisesRegex(OSError, '队列已满'):
            self.writer.send(b'x')
        self.assertEqual(len(self.errors), 1)
        self.assertFalse(self.writer.pending)
        with self.assertRaisesRegex(OSError, 'closed'):
            self.writer.send(b'later')
        self.assertEqual(len(self.errors), 1)

    def test_broken_pipe_stops_writer(self):
        with mock.patch.object(session.os, 'write', side_effect=BrokenPipeError('lost')):
            self.writer.start()
            self.writer.send(b'input')
            self.writer.join(3)
        self.assertEqual(self.errors, ['lost'])
        with self.assertRaises(OSError):
            self.writer.send(b'input')

    def test_enqueue_failure_stops_before_a_later_key_release(self):
        class LimitedQueue(bytearray):
            def extend(self, packet):
                raise MemoryError
        self.writer.pending = LimitedQueue(b'prefix')
        with self.assertRaises(OSError):
            self.writer.send(b'press')
        self.assertFalse(self.writer.pending)
        with self.assertRaisesRegex(OSError, 'closed'):
            self.writer.send(b'release')
        self.assertEqual(len(self.errors), 1)
        self.assertIn('内存', self.errors[0])

    def test_allocation_failure_during_short_write_is_not_replayed(self):
        self.writer.send(b'press')
        with mock.patch.object(session.os, 'write', side_effect=[2, MemoryError]) as write:
            self.writer.run()
        self.assertEqual([bytes(call.args[1]) for call in write.call_args_list], [b'press', b'ess'])
        self.assertEqual(self.errors, ['MemoryError'])
        with self.assertRaisesRegex(OSError, 'closed'):
            self.writer.send(b'release')

    def test_zero_progress_is_a_failure(self):
        with mock.patch.object(session.os, 'write', return_value=0) as write:
            self.writer.start()
            self.writer.send(b'input')
            self.writer.join(3)
            write.assert_called_once()
        self.assertEqual(self.errors, ['Display pipe closed'])

    def test_stop_wakes_idle_writer(self):
        self.writer.start()
        self.writer.stop()
        self.writer.stop()
        self.writer.join(3)
        self.assertFalse(self.writer.is_alive())
        self.assertFalse(self.errors)


class HoverMotionTest(unittest.TestCase):
    def setUp(self):
        self.timer = mock.Mock()
        self.sent = []
        self.hover = session.HoverMotion(self.timer, lambda x, y: self.sent.append((x, y)))

    def test_burst_uses_one_deadline_and_latest_coordinates(self):
        for x in range(1000):
            self.hover.move(x, 42)
        self.timer.after.assert_called_once_with(8, self.hover.emit)
        self.timer.after.call_args.args[1]()
        self.hover.move(7, 8)
        self.assertEqual(self.timer.after.call_count, 2)
        self.hover.emit()
        self.assertEqual(self.sent, [(999, 42), (7, 8)])

    def test_flush_before_button_or_key(self):
        self.hover.move(1, 2)
        self.hover.flush()
        self.timer.after_cancel.assert_called_once_with(self.timer.after.return_value)
        self.sent.append('down')
        self.hover.flush()
        self.assertEqual(self.sent, [(1, 2), 'down'])

    def test_focus_loss_discards_queued_hover(self):
        self.hover.move(10, 20)
        self.hover.flush(discard=True)
        self.hover.move(3, 4)
        self.hover.flush()
        self.assertEqual(self.sent, [(3, 4)])


class WebBootTest(unittest.TestCase):
    def test_network_mode_is_chosen_by_the_launcher_not_the_guest(self):
        import runpy
        tools = Path(session.__file__).parent
        with mock.patch.object(sys, 'path', sys.path.copy()):
            options = runpy.run_path(str(tools / 'launcher.py'))['network_options']
        with mock.patch.object(sys, 'path', [str(tools.parent)] + sys.path), \
                mock.patch.dict(os.environ, {'HTTPS_PROXY': 'http://192.168.1.2:8080'}, clear=True):
            self.assertEqual(options('test'), [])
            os.environ['GTOS_HOST_MAPPED_DNS'] = '1'
            self.assertEqual(options('show'), ['mapped'])
            os.environ['GTOS_HOST_PROXY'] = '1'
            self.assertEqual(options('show'), ['proxy', os.environ['HTTPS_PROXY']])
            os.environ['HTTPS_PROXY'] = 'http://bad:secret@192.168.1.2:8080/'
            with self.assertRaises(ValueError) as failure:
                options('test')
            self.assertNotIn('secret', str(failure.exception))
            del os.environ['HTTPS_PROXY']
            with self.assertRaises(ValueError):
                options('test')

    def test_tcg_browser_options(self):
        cfg = (Path(session.__file__).with_name('grub.cfg')).read_text()
        commands = [line.split() for line in cfg.splitlines() if line.strip().startswith('multiboot ')]
        self.assertEqual(len(commands), 1)
        self.assertEqual(commands[0][:2], ['multiboot', '/boot/GTOS.bin'])
        for option in ('pae', 'tcg-reset-mtrrs', 'chromium-browser', 'content-web-proxy',
                       'content-nvme', 'content-threads', 'content-image-file'):
            self.assertEqual(commands[0].count(option), 1, option)
        self.assertNotIn('content-smp', commands[0])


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

    def test_eight_cpu_boot_and_user_work(self):
        worker = [b'WORKER READY 00000007', b'WORKER FAILED 00000000',
                  b'WORKER VERIFIED CPUS 00000007', b'CONTENT AP SCHEDULER WORKERS 00000007',
                  b'CONTENT AP EXECUTED CPU MASK 000000FE', b'CONTENT AP USER ENTRIES 0000001C']
        worker += [b'CONTENT AP SLOT %08X APIC %08X USER ENTRIES %08X' % (i, i, i)
                   for i in range(1, 8)]
        session.verify_browser_exit(worker + self.normal, require_workers=True)
        for i, line in enumerate(worker):
            for sub in ([], [line, line], [line[:-8] + b'00000000' if i != 1 else b'WORKER FAILED 00000007']):
                with self.subTest(line=line, sub=sub), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(worker[:i] + sub + worker[i+1:] + self.normal,
                                                require_workers=True)
        for line in (b'CONTENT AP SCHEDULER UNAVAILABLE', b'WORKER POOL LIMITED'):
            with self.subTest(line=line), self.assertRaises(RuntimeError):
                session.check_browser_faults([b'AP INITIALIZED 00000007', line])
        with self.assertRaises(RuntimeError):
            session.verify_browser_exit(worker[:-1] + [worker[-1][:-1] + b'8'] + self.normal,
                                        require_workers=True)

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

    def test_browser_event_peak_and_exhaustion(self):
        pool = [b'CHROMIUM EVENT OBJECT LIMIT 00001000', b'CHROMIUM EVENT HANDLE LIMIT 00002000',
                b'CONTENT EVENT PEAK OBJECTS 00000500', b'CONTENT EVENT PEAK HANDLES 00000542',
                b'CONTENT EVENT LIMIT HITS 00000000']
        session.verify_browser_exit(pool + self.normal)
        for i, line in enumerate(pool):
            for replacement in ([], [line, line], [line[:-8] + (b'00000001' if i == 4 else
                                                                 b'00000000' if i < 2 else b'0000FFFF')]):
                with self.subTest(line=line, replacement=replacement), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(pool[:i] + replacement + pool[i+1:] + self.normal)

    def test_shared_memory_capacity_and_release(self):
        pool = [b'CONTENT SHARED LIMIT HITS 00000000']
        for name in (b'OBJECT', b'HANDLE', b'MAPPING'):
            pool.extend([b'CHROMIUM SHARED ' + name + b' LIMIT 00000400',
                         b'CONTENT SHARED PEAK ' + name + b'S 00000400',
                         b'CONTENT SHARED ' + name + b'S AFTER REAP 00000000'])
        session.verify_browser_exit(pool + self.normal)
        for i, line in enumerate(pool):
            bad = b'00000401' if b' PEAK ' in line else b'00000001'
            for replacement in ([], [line, line], [line[:-8] + bad]):
                with self.subTest(line=line, replacement=replacement), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(pool[:i] + replacement + pool[i+1:] + self.normal)

    def test_event_wait_cleanup_and_wrapped_counters(self):
        waits = [b'CONTENT EVENT WAITS AT NOTIFICATION 00000004',
                 b'CONTENT EVENT WAIT CANDIDATES FFFFFFFF',
                 b'CONTENT EVENT WAITS AFTER REAP 00000000']
        session.verify_browser_exit(self.normal)
        session.verify_browser_exit(waits + self.normal)
        for i, line in enumerate(waits):
            for replacement in ([], [line, line], [line[:-1] + b'?']):
                with self.subTest(line=line, replacement=replacement), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(waits[:i] + replacement + waits[i+1:] + self.normal)
        with self.assertRaisesRegex(RuntimeError, 'Event waits left'):
            session.verify_browser_exit(waits[:2] + [b'CONTENT EVENT WAITS AFTER REAP 00000001'] +
                                        self.normal)

    def test_task_peak_and_refused_admissions(self):
        tasks = [b'CHROMIUM TASK SLOT LIMIT 00000180', b'CONTENT TASK PEAK SLOTS 000000EE',
                 b'CONTENT TASK SLOT LIMIT HITS 00000000', b'CONTENT PROCESS THREAD LIMIT HITS 00000000',
                 b'CONTENT SCHEDULER REFUSALS 00000000']
        session.verify_browser_exit(tasks + self.normal)
        for i in range(1, len(tasks)):
            for replacement in ([], [tasks[i][:-8] + b'00000181']):
                with self.subTest(i=i, replacement=replacement), self.assertRaises(RuntimeError):
                    session.verify_browser_exit(tasks[:i] + replacement + tasks[i+1:] + self.normal)

    def test_dead_renderer_despite_normal_browser_exit(self):
        for msg in (b'[308:308:ERROR:v8_oom.cc:49] V8 javascript OOM (CALL_AND_RETRY_LAST).',
                    b'GTOS Mojo frame exceeds the channel budget: 33554516',
                    b'GTOS Mojo outgoing queue exhausted admitting 16777216 bytes',
                    b'GTOS CONTENT HEAP FAIL',
                    b'Native thread creation returned 11 for requested stack size 245760',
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
            return session.watch_viewer(root, guest, root / 'debugcon.log')

    def test_main_browser_crash_even_with_successful_reap(self):
        def crash(now, root):
            with (root / 'debugcon.log').open('ab') as log:
                log.write(b'CHROMIUM BROWSER EXIT 4800' if now == session.HEARTBEAT_SECONDS else
                          b'0021\r\nCHROMIUM BROWSER CLEANUP PASS\n')
            return True

        with self.assertRaisesRegex(RuntimeError, '48000021'):
            self.watch(crash)
        self.assertEqual(self.now, session.HEARTBEAT_SECONDS * 2)

    def test_clock_failure_visible_in_both_modes(self):
        lines = [b'CHROMIUM BROWSER RTC UNAVAILABLE', b'CHROMIUM BROWSER LIMITED']
        with self.assertRaisesRegex(RuntimeError, 'clock'):
            session.check_browser_faults(lines)

        def unavailable(now, root):
            (root / 'debugcon.log').write_bytes(b'\n'.join(lines) + b'\n')
            (root / 'close').touch()
            return True

        with self.assertRaisesRegex(RuntimeError, 'clock'):
            self.watch(unavailable)

    def test_renderer_error_does_not_kill_other_tabs(self):
        session.check_browser_status([b'[2:2:FATAL:renderer]', b'CHROMIUM CHILD EXIT 00000005',
                                      b'CHROMIUM BROWSER EXIT 00000000'])
        for line in [b'CHROMIUM BROWSER LIMITED', b'CHROMIUM BROWSER CLEANUP FAIL']:
            with self.assertRaises(RuntimeError):
                session.check_browser_status([line])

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

    def test_control_reads_retry_independently(self):
        stat = Path.stat
        missed = []

        def intermittent(path, *args, **kwargs):
            if ((path.name == 'viewer-alive' and self.now in (24, 36, 120)) or
                    (path.name == 'close' and self.now == 144)):
                missed.append(self.now)
                raise OSError(errno.EIO, 'Temporary shared folder failure')
            return stat(path, *args, **kwargs)

        def active(now, root):
            if now == 144:
                (root / 'close').touch()
            return True

        with mock.patch.object(Path, 'stat', intermittent):
            self.assertEqual(self.watch(active), 'closed')
        self.assertEqual(missed, [24, 36, 120, 144])
        self.assertEqual(self.now, 156)

    def test_unreadable_heartbeat_cannot_extend_viewer_deadline(self):
        stat = Path.stat

        def lost(path, *args, **kwargs):
            if path.name == 'viewer-alive' and self.now > 12:
                raise PermissionError(errno.EACCES, 'No heartbeat access')
            return stat(path, *args, **kwargs)

        with mock.patch.object(Path, 'stat', lost):
            with self.assertRaisesRegex(RuntimeError, 'heartbeat'):
                self.watch(lambda now, root: True)
        self.assertEqual(self.now, 108)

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
    def test_host_mapping_hint_requires_complete_record_for_a_domain(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            log = root / 'connections.log'
            self.assertFalse(needs_host_dns(root))
            hit = b'CONNECT_UNREACHABLE example.org HostMappingRequired 13\n'
            for bad in [hit[:-1], hit.replace(b'13', b'110'), hit.replace(b'example.org', b'127.0.0.1'),
                        hit.replace(b'HostMappingRequired', b'PermissionError'), hit + b'x' * 65536]:
                log.write_bytes(bad)
                self.assertFalse(needs_host_dns(root))
            log.write_bytes(hit + b'CONNECT_REFUSED cdn.example.org\n')
            self.assertTrue(needs_host_dns(root))
            self.assertEqual(recent_refusals(root), [('cdn.example.org', 1)])
            self.assertFalse((root / 'allowed-sites.txt').exists())

    def test_recent_refusals_from_one_session_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertEqual(recent_refusals(root), [])
            log = root / 'connections.log'
            log.write_bytes(b'CONNECT_REFUSED img.example.org\n'
                            b'CONNECT_REFUSED fonts.example.com\n'
                            b'CONNECT_REFUSED IMG.example.org\n'
                            b'CONNECT_REFUSED fakeexample.org\n'
                            b'CONNECT_REFUSED collecting.exa')
            self.assertEqual(recent_refusals(root), [
                ('fakeexample.org', 1), ('img.example.org', 2), ('fonts.example.com', 1)])
            self.assertFalse((root / 'allowed-sites.txt').exists())
            allow_for_session(root, 'example.org')
            self.assertEqual(recent_refusals(root), [
                ('fakeexample.org', 1), ('fonts.example.com', 1)])
            with tempfile.TemporaryDirectory() as other:
                self.assertEqual(recent_refusals(Path(other)), [])

    def test_only_named_domain_refusals_are_offered(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'connections.log').write_bytes(
                b'CONNECT_OPEN ok.example.org\nCONNECT_UNREACHABLE other.example.org\n'
                b'CONNECT_REFUSED\nCONNECT_REFUSED bad\xff.example.org\n'
                b'CONNECT_REFUSED 127.0.0.1\nCONNECT_REFUSED host.internal\n'
                b'CONNECT_REFUSED *.example.org\nCONNECT_REFUSED test.example.org:443\n'
                b'CONNECT_REFUSED a.example.org other.example.org\n'
                b'CONNECT_REFUSED https://example.org\nCONNECT_REFUSED image.example.net\r\n')
            self.assertEqual(recent_refusals(root), [('image.example.net', 1)])

    def test_refusal_history_limited_by_bytes_and_names(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            log = root / 'connections.log'
            log.write_bytes(b'CONNECT_REFUSED old.example.org\n' + b'a' * 65536 + b'\n'
                            b'CONNECT_REFUSED new.example.org\n')
            self.assertEqual(recent_refusals(root), [('new.example.org', 1)])
            with log.open('ab') as out:
                for i in range(80):
                    out.write(f'CONNECT_REFUSED {i}.example.com\n'.encode())
            self.assertEqual(recent_refusals(root),
                             [(f'{i}.example.com', 1) for i in range(79, 47, -1)])

    def test_public_session_only_accepts_exact_marker_and_dns_names(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            marker = root / 'public-https.enabled'
            name = 'www.python.org'
            allow_for_session(root, 'example.org')
            self.assertEqual(session_domains(root, name), ['example.org'])
            set_public_mode(root, True)
            self.assertEqual(session_domains(root, name), [name])
            self.assertEqual(session_domains(root / 'another', name), [])
            for value in ('localhost', 'app.localhost', 'files.home.arpa', 'x.local', 'git.internal',
                          'dev.test', 'my.lan', 'x.onion', '127.0.0.1', '::1', 'site.org:993'):
                with self.assertRaises(ValueError):
                    session_domains(root, value)
            marker.write_bytes(marker.read_bytes() + b'x')
            self.assertEqual(session_domains(root, name), ['example.org'])
            set_public_mode(root, False)
            self.assertEqual(session_domains(root, name), ['example.org'])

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
