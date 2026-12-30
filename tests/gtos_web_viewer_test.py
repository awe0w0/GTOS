"""Windows Tk integration checks using the packaged viewer, without starting WSL."""
import io
import os
from pathlib import Path
import runpy
import struct
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest import mock


@unittest.skipUnless(sys.platform == 'win32', 'requires Windows Tk')
class ProxyPromptTest(unittest.TestCase):
    def test_prompt_only_when_explicitly_selected(self):
        from tkinter import simpledialog
        tools = Path(__file__).resolve().parents[1] / 'tools'
        with mock.patch.object(sys, 'path', [str(tools)] + sys.path), \
                mock.patch.dict(os.environ), mock.patch.object(simpledialog, 'askstring') as ask:
            for key in ('HTTPS_PROXY', 'GTOS_HOST_PROXY', 'GTOS_HOST_MAPPED_DNS'):
                os.environ.pop(key, None)
            options = runpy.run_path(str(tools / 'gtos_web_vm/launcher.py'))['network_options']
            self.assertEqual(options('show'), [])
            os.environ['GTOS_HOST_PROXY'] = '1'
            with self.assertRaises(ValueError):
                options('test')
            ask.assert_not_called()
            replies = iter([None, 'http://bad:secret@192.168.1.2:8080/', 'http://192.168.1.2:8080/'])

            def reply(title, prompt, parent):
                # Process the initial Tk events as a real modal dialog would.
                parent.update_idletasks()
                return next(replies)

            ask.side_effect = reply
            with self.assertRaises(SystemExit) as cancelled:
                options('show')
            self.assertEqual(cancelled.exception.code, 0)
            with self.assertRaises(ValueError) as rejected:
                options('show')
            self.assertNotIn('secret', str(rejected.exception))
            self.assertEqual(options('show'), ['proxy', 'http://192.168.1.2:8080'])
            self.assertEqual(ask.call_count, 3)
            self.assertNotIn('HTTPS_PROXY', os.environ)


@unittest.skipUnless(sys.platform == 'win32', 'requires Windows Tk and Pillow')
class ViewerTest(unittest.TestCase):
    def setUp(self):
        import tkinter as tk
        import PIL.ImageTk
        self.tk = tk
        tools = Path(__file__).resolve().parents[1] / 'tools' / 'gtos_web_vm'
        self.addCleanup(sys.path.remove, str(tools))
        sys.path.insert(0, str(tools))
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        machine = mock.Mock()
        machine.poll.return_value = None
        with mock.patch('subprocess.Popen') as popen, mock.patch.object(threading.Thread, 'start'), \
                mock.patch.object(tk.Tk, 'mainloop', tk.Tk.withdraw):
            module = runpy.run_path(str(tools / 'viewer.py'), init_globals=dict(
                directory=self.root, control=self.root, stage='/private', wsl='wsl', dist='test',
                vm=machine))
        self.scope = module['pointer'].__globals__
        self.win = self.scope['win']
        self.addCleanup(popen.call_args.kwargs['stderr'].close)
        self.addCleanup(self.win.destroy)
        self.addCleanup(self.stop_timers)
        self.scope['transform'] = 0, 0, 800, 600, 800, 600
        self.send = self.scope['send']
        self.packets = []
        self.scope['send'] = self.packets.append

    def stop_timers(self):
        for timer in self.win.tk.call('after', 'info'):
            self.win.after_cancel(timer)

    def test_input_keeps_running_while_display_write_stalls(self):
        self.scope['send'] = self.send
        self.scope['latest'] = True
        writer = self.scope['writer']
        entered, resume, complete = threading.Event(), threading.Event(), threading.Event()
        received = bytearray()
        event = SimpleNamespace(keysym_num=97)
        pair = struct.pack('>BB2xI', 4, 1, 97) + struct.pack('>BB2xI', 4, 0, 97)
        expected = pair * 1400
        def stall(fd, data):
            entered.set()
            if not resume.wait(3):
                raise OSError('UI blocked')
            received.extend(data)
            if len(received) >= len(expected):
                complete.set()
            return len(data)
        with mock.patch.object(os, 'write', stall):
            writer.start()
            try:
                self.scope['key'](event, True)
                self.assertTrue(entered.wait(3))
                self.scope['key'](event, False)
                for _ in range(1399):
                    self.scope['key'](event, True)
                    self.scope['release'](None)
                self.scope['ping']()
                self.assertTrue((self.root / 'viewer-alive').is_file())
                self.assertFalse(received)
                resume.set()
                self.assertTrue(complete.wait(3))
            finally:
                resume.set()
                writer.stop()
                writer.join(3)
        self.assertEqual(received, expected)
        self.assertIsNone(self.scope['failure'])

    def test_clock_error_after_vm_exit(self):
        vm = self.scope['vm']
        vm.poll.return_value = vm.returncode = 1
        (self.root / 'debugcon.log').write_bytes(b'CHROMIUM BROWSER RTC UNAVAILABLE\n')
        self.scope['draw']()
        canvas = self.scope['canvas']
        item, = canvas.find_withtag('screen')
        self.assertIn('主机时钟', canvas.itemcget(item, 'text'))

    def stream(self, messages):
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        self.scope['bridge'].stdout = io.BytesIO(greeting + messages)
        self.scope['closing'] = True  # End the receiver on EOF as on a normal close.
        self.scope['updates']()
        self.assertIsNone(self.scope['failure'])
        return [struct.unpack('>BBHHHH', p)[1:] for p in self.packets if p[0] == 3]

    def test_screen_request_survives_bells_and_clipboard(self):
        control = b'\x02' + struct.pack('>B3xI', 3, 5) + b'hello'
        red = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 3, 2, 0) + b'\0\0\xff\0' * 6
        blue = struct.pack('>BxHHHHHi', 0, 1, 2, 1, 1, 1, 0) + b'\xff\0\0\0'
        requests = self.stream(control * 8 + red + control * 8 + blue)
        self.assertEqual(len(requests), 3)
        self.assertEqual(requests, [(0, 0, 0, 3, 2)] + [(1, 0, 0, 3, 2)] * 2)
        number, screen = self.scope['latest']
        self.assertEqual(number, 2)
        self.assertEqual(screen.getpixel((0, 0)), (255, 0, 0))
        self.assertEqual(screen.getpixel((2, 1)), (0, 0, 255))

    def test_empty_updates_and_resize_do_not_publish_blank_frames(self):
        green = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 3, 2, 0) + b'\0\xff\0\0' * 6
        resize = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 4, 3, -223)
        requests = self.stream(green + bytes(4) * 100 + resize + bytes(4))
        self.assertEqual(requests[-2:], [(0, 0, 0, 4, 3)] * 2)
        number, screen = self.scope['latest']
        self.assertEqual((number, screen.size), (1, (3, 2)))
        self.assertEqual(screen.getpixel((2, 1)), (0, 255, 0))

    def test_repaint_after_resize(self):
        resize = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 4, 3, -223)
        image = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 4, 3, 0) + b'\x11\x22\x33\0' * 12
        requests = self.stream(resize + bytes(4) + image)
        self.assertEqual(requests, [(0, 0, 0, 3, 2), (0, 0, 0, 4, 3),
                                    (0, 0, 0, 4, 3), (1, 0, 0, 4, 3)])
        number, screen = self.scope['latest']
        self.assertEqual((number, screen.size), (1, (4, 3)))
        self.assertEqual(screen.getpixel((3, 2)), (51, 34, 17))

    def test_incomplete_frame_keeps_previous_image_and_reports_disconnect(self):
        red = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 3, 2, 0) + b'\0\0\xff\0' * 6
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        self.scope['bridge'].stdout = io.BytesIO(greeting + red + red[:-1])
        self.scope['updates']()
        self.assertIn('connection closed', self.scope['failure'])
        number, screen = self.scope['latest']
        self.assertEqual(number, 1)
        self.assertEqual(screen.getpixel((0, 0)), (255, 0, 0))

    def test_stream_failure_without_a_message_is_visible(self):
        data = mock.Mock()
        data.read.side_effect = MemoryError
        self.scope['bridge'].stdout = data
        self.scope['updates']()
        self.assertTrue(self.scope['failure'])
        self.scope['draw']()
        screen, = self.scope['canvas'].find_withtag('screen')
        message = self.scope['canvas'].itemcget(screen, 'text')
        self.assertIn('画面连接失败', message)
        self.assertIn('MemoryError', message)
        self.scope['ping']()
        self.assertFalse((self.root / 'viewer-alive').exists())

    def test_receive_pixels_reserves_before_reading_and_reuses_after_short_reads(self):
        from PIL import Image
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        red = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 3, 2, 0) + b'\0\0\xff\0' * 6
        blue = struct.pack('>BxHHHHHi', 0, 1, 2, 1, 1, 1, 0) + b'\xff\0\0\0'
        blocks = []

        class ShortReader(io.BytesIO):
            def read(self, size=-1):
                if self.tell() == len(greeting) + 16:
                    raise MemoryError
                return super().read(size)

            def readinto(self, buffer):
                blocks.append(buffer.obj)
                return super().readinto(buffer[:5])

        self.scope['bridge'].stdout = data = ShortReader(greeting + red + blue)
        sizes = []

        def allocate(size):
            sizes.append(size)
            if len(sizes) == 1:
                raise MemoryError
            return bytearray(size)

        def blocked(seconds):
            self.assertEqual(data.tell(), len(greeting) + 16)
            self.assertIn('内存', self.scope['window_title']())

        with mock.patch.dict(self.scope, bytearray=allocate), \
                mock.patch('time.sleep', side_effect=blocked) as wait:
            self.scope['updates']()
            self.assertIn('connection closed', self.scope['failure'])
            number, frame = self.scope['latest']
        self.assertEqual(sizes, [24, 24])
        self.assertEqual(wait.call_count, 1)
        self.assertEqual(len(blocks), 6)
        self.assertTrue(all(item is blocks[0] for item in blocks))
        self.assertEqual(number, 2)
        self.assertIsInstance(frame, Image.Image)
        self.assertEqual(frame.getpixel((0, 0)), (255, 0, 0))
        self.assertEqual(frame.getpixel((2, 1)), (0, 0, 255))
        self.assertEqual(sum(p[0] == 3 for p in self.packets), 3)

    def test_partial_frame_failure_never_replays_the_pipe(self):
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 1, 1)
        rect = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 1, 1, 0)
        complete = greeting + rect + b'\0\0\xff\0'

        class BrokenReader(io.BytesIO):
            def readinto(self, buffer):
                if self.tell() == len(complete) + len(rect) + 2:
                    raise MemoryError
                return super().readinto(buffer[:2])

        self.scope['bridge'].stdout = data = BrokenReader(complete + rect + b'\xff\0\0\0')
        with mock.patch('time.sleep', side_effect=AssertionError) as wait:
            self.scope['updates']()
        self.assertIn('MemoryError', self.scope['failure'])
        self.assertEqual(data.tell(), len(complete) + len(rect) + 2)
        wait.assert_not_called()
        number, frame = self.scope['latest']
        self.assertEqual(number, 1)
        self.assertEqual(frame.getpixel((0, 0)), (255, 0, 0))
        self.assertEqual(sum(p[0] == 3 for p in self.packets), 2)

    def test_invalid_rectangle_is_rejected_before_allocating_pixels(self):
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        for x, y, w, h in [(2, 1, 2, 1), (1, 0, 1, 3), (0, 0, 65535, 65535)]:
            with self.subTest(bounds=(x, y, w, h)):
                self.scope['failure'] = None
                rect = struct.pack('>BxHHHHHi', 0, 1, x, y, w, h, 0)
                self.scope['bridge'].stdout = io.BytesIO(greeting + rect)
                allocate = mock.Mock(side_effect=AssertionError)
                with mock.patch.dict(self.scope, bytearray=allocate):
                    self.scope['updates']()
                    self.assertIn('rectangle', self.scope['failure'])
                    self.assertIsNone(self.scope['latest'])
                    allocate.assert_not_called()

    def test_receiver_retries_same_rectangle_and_snapshot(self):
        from PIL import Image
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        red = struct.pack('>BxHHHHHi', 0, 1, 0, 0, 3, 2, 0) + b'\0\0\xff\0' * 6
        blue = struct.pack('>BxHHHHHi', 0, 1, 2, 1, 1, 1, 0) + b'\xff\0\0\0'
        data = io.BytesIO(greeting + red + blue)
        self.scope['bridge'].stdout = data
        decode, copy = Image.frombytes, Image.Image.copy
        failures = []

        def decode_twice(*args):
            if args[1] == (1, 1) and not failures:
                failures.append('decode')
                raise MemoryError
            return decode(*args)

        def copy_twice(frame):
            if failures == ['decode']:
                failures.append('copy')
                raise MemoryError
            return copy(frame)

        def blocked(seconds):
            self.assertGreaterEqual(seconds, .05)
            self.assertEqual(data.tell(), len(greeting + red + blue))
            number, previous = self.scope['latest']
            self.assertEqual(number, 1)
            self.assertEqual(previous.getpixel((2, 1)), (255, 0, 0))
            self.assertIn('内存', self.scope['window_title']())

        # EOF is a real failure, even after recoverable memory pressure.
        with mock.patch.object(Image, 'frombytes', side_effect=decode_twice), \
                mock.patch.object(Image.Image, 'copy', copy_twice), \
                mock.patch('time.sleep', side_effect=blocked) as wait:
            self.scope['updates']()
        self.assertEqual(failures, ['decode', 'copy'])
        self.assertEqual(wait.call_count, 2)
        self.assertEqual(self.scope['seq'], 2)
        self.assertEqual(sum(p[0] == 3 for p in self.packets), 3)
        self.assertIn('connection closed', self.scope['failure'])
        self.assertNotIn('内存', self.scope['window_title']())
        _, screen = self.scope['latest']
        self.assertEqual(screen.getpixel((0, 0)), (255, 0, 0))
        self.assertEqual(screen.getpixel((2, 1)), (0, 0, 255))

    def test_receiver_stops_retrying_on_shutdown(self):
        from PIL import Image
        greeting = b'RFB 003.008\n\x01\x01' + bytes(4) + struct.pack('>HH20x', 3, 2)
        self.scope['bridge'].stdout = io.BytesIO(greeting)

        def shutdown(seconds):
            if self.scope['closing']:
                raise AssertionError('Retried after shutdown')
            self.scope['closing'] = True

        with mock.patch.object(Image, 'new', side_effect=MemoryError), \
                mock.patch('time.sleep', side_effect=shutdown) as wait:
            self.scope['updates']()
        self.assertEqual(wait.call_count, 1)
        self.assertIsNone(self.scope['failure'])
        self.assertIsNone(self.scope['latest'])
        self.assertFalse(self.scope['receiver_wait'])

    def test_diagnostic_write_failure_does_not_stop_paint(self):
        from PIL import Image, ImageTk
        self.stop_timers()
        self.scope['latest'] = 1, Image.new('RGB', (160, 120), 'red')
        with mock.patch.object(self.win, 'after') as schedule, \
                mock.patch.object(Path, 'write_text', side_effect=OSError('busy')):
            self.scope['draw']()
            schedule.assert_called_once_with(16, self.scope['draw'])
            self.scope['latest'] = 2, Image.new('RGB', (160, 120), 'blue')
            schedule.call_args.args[1]()
        self.assertEqual(self.scope['displayed'][0], 2)
        self.assertEqual(ImageTk.getimage(self.scope['photo']).getpixel((0, 0))[:3], (0, 0, 255))

    def test_refresh_and_resize(self):
        from PIL import Image, ImageTk
        canvas = self.scope['canvas']
        room = [160, 120]
        with mock.patch.object(canvas, 'winfo_width', side_effect=lambda: room[0]), \
                mock.patch.object(canvas, 'winfo_height', side_effect=lambda: room[1]), \
                mock.patch.object(self.win, 'after') as schedule:
            def draw(number, size=(80, 60)):
                image = Image.new('RGB', size, (number % 256, 172, 221))
                image.putpixel((0, 0), (128, 28, 220))
                self.scope['latest'] = number, image
                self.scope['draw']()
                item, = canvas.find_withtag('screen')
                photo = self.scope['photo']
                self.assertEqual(canvas.itemcget(item, 'image'), str(photo))
                target = self.scope['transform'][2:4]
                expected = image.resize(target, Image.Resampling.BILINEAR)
                self.assertEqual(ImageTk.getimage(photo).convert('RGB').tobytes(), expected.tobytes())
                return item, photo

            first = draw(1)
            schedule.assert_called_once_with(16, self.scope['draw'])
            with mock.patch.object(first[1], 'paste') as paste:
                self.scope['draw']()
                paste.assert_not_called()
            for i in range(2, 66):
                self.assertEqual(draw(i), first)
            room[0] += 40
            self.assertEqual(draw(66), first)
            self.assertEqual(canvas.coords(first[0]), [20, 0])
            room[1] += 30
            second = draw(67)
            self.assertNotEqual(second, first)
            self.assertEqual(canvas.coords(second[0]), [0, 0])
            self.assertEqual(draw(68, (200, 150)), second)
            self.assertEqual(self.scope['transform'], (0, 0, 200, 150, 200, 150))
            self.assertNotEqual(draw(69, (200, 100)), second)
            self.assertEqual(self.scope['transform'], (0, 25, 200, 100, 200, 100))

    def test_draw_retries_the_latest_frame_after_paste_runs_out_of_memory(self):
        from PIL import Image, ImageTk
        self.stop_timers()
        draw = self.scope['draw']
        canvas = self.scope['canvas']
        with mock.patch.object(canvas, 'winfo_width', return_value=160), \
                mock.patch.object(canvas, 'winfo_height', return_value=120), \
                mock.patch.object(self.win, 'after') as schedule:
            self.scope['latest'] = 1, Image.new('RGB', (160, 120), 'red')
            draw()
            old = self.scope['displayed']
            photo = self.scope['photo']
            schedule.reset_mock()
            self.scope['latest'] = 2, Image.new('RGB', (160, 120), 'green')
            with mock.patch.object(photo, 'paste', side_effect=MemoryError):
                draw()
                self.assertEqual(self.scope['displayed'], old)
                self.assertEqual(ImageTk.getimage(photo).getpixel((10, 10))[:3], (255, 0, 0))
                schedule.assert_called_once_with(250, draw)
                self.assertIn('内存', self.win.title())
                schedule.reset_mock()
                draw()
                schedule.assert_called_once_with(250, draw)
            self.scope['latest'] = 3, Image.new('RGB', (160, 120), 'blue')
            resume = schedule.call_args.args[1]
            schedule.reset_mock()
            resume()
            self.assertEqual(self.scope['displayed'][0], 3)
            self.assertEqual(ImageTk.getimage(photo).getpixel((10, 10))[:3], (0, 0, 255))
            self.assertEqual(self.win.title(), self.scope['window_title']())
            self.assertNotIn('内存', self.win.title())
            schedule.assert_called_once_with(16, draw)
            self.scope['closing'] = True
            schedule.reset_mock()
            resume()
            schedule.assert_not_called()

    def test_draw_recreates_lost_tk_image_and_shows_the_latest_frame(self):
        from PIL import Image, ImageTk
        self.stop_timers()
        canvas, draw = self.scope['canvas'], self.scope['draw']
        with mock.patch.object(canvas, 'winfo_width', return_value=160), \
                mock.patch.object(canvas, 'winfo_height', return_value=120), \
                mock.patch.object(self.win, 'after') as schedule:
            self.scope['latest'] = 1, Image.new('RGB', (160, 120), 'red')
            draw()
            old = self.scope['photo']
            self.win.tk.call('image', 'delete', str(old))
            self.scope['latest'] = 2, Image.new('RGB', (160, 120), 'green')
            schedule.reset_mock()
            draw()
            self.assertEqual(self.scope['displayed'][0], 1)
            schedule.assert_called_once_with(250, draw)
            self.scope['latest'] = 3, Image.new('RGB', (160, 120), 'blue')
            schedule.reset_mock()
            draw()
            self.assertEqual(self.scope['displayed'][0], 3)
            self.assertIsNot(self.scope['photo'], old)
            self.assertEqual(len(canvas.find_withtag('screen')), 1)
            image = ImageTk.getimage(self.scope['photo'])
            self.assertEqual(image.getpixel((85, 65))[:3], (0, 0, 255))
            schedule.assert_called_once_with(16, draw)

    def test_tk_resize_retries_keep_the_previous_transform_until_replacement(self):
        from PIL import Image, ImageTk
        self.stop_timers()
        canvas, draw = self.scope['canvas'], self.scope['draw']
        with mock.patch.object(canvas, 'winfo_width', return_value=160), \
                mock.patch.object(canvas, 'winfo_height', return_value=120), \
                mock.patch.object(self.win, 'after') as schedule:
            self.scope['latest'] = 1, Image.new('RGB', (80, 60), 'red')
            draw()
            old = self.scope['photo']
            self.scope['latest'] = 2, Image.new('RGB', (80, 40), 'blue')
            with mock.patch.object(canvas, 'create_image', side_effect=self.tk.TclError('busy')):
                for _ in range(3):
                    schedule.reset_mock()
                    draw()
                    self.assertEqual(self.scope['transform'], (0, 0, 160, 120, 80, 60))
                    self.assertIs(self.scope['photo'], old)
                    self.assertIn('恢复画面', self.win.title())
                    self.assertEqual(len(canvas.find_withtag('screen')), 1)
                    schedule.assert_called_once_with(250, draw)
            draw()
            self.assertEqual(self.scope['transform'], (0, 20, 160, 80, 80, 40))
            self.assertNotIn('恢复画面', self.win.title())
            self.assertEqual(len(canvas.find_withtag('screen')), 1)
            image = ImageTk.getimage(self.scope['photo'])
            self.assertEqual(image.getpixel((85, 65))[:3], (0, 0, 255))
            self.assertFalse(self.packets)

    def test_first_block_allocation_recovers_on_the_tk_loop_without_new_input(self):
        from PIL import Image, ImageTk
        self.stop_timers()
        canvas = self.scope['canvas']
        first = Image.new('RGB', (800, 600), (50, 80, 100))
        self.scope['latest'] = 1, first
        waiting, errors = [], []
        self.win.report_callback_exception = lambda *args: errors.append(args)
        new_block = Image.core.new_block

        def allocate(mode, size):
            waiting.append(self.scope['memory_wait'])
            if len(waiting) == 1:
                raise MemoryError
            return new_block(mode, size)

        with mock.patch.object(canvas, 'winfo_width', return_value=1000), \
                mock.patch.object(canvas, 'winfo_height', return_value=750), \
                mock.patch.object(Image.core, 'new_block', side_effect=allocate):
            self.win.after(0, self.scope['draw'])
            self.win.after(900, self.win.quit)
            self.tk.Misc.mainloop(self.win)
        self.assertFalse(errors)
        self.assertEqual(waiting, [False, True])
        self.assertFalse(self.scope['memory_wait'])
        self.assertEqual(self.scope['displayed'], (1, (1000, 750)))
        output = ImageTk.getimage(self.scope['photo']).convert('RGB')
        self.assertEqual(output.getextrema(), ((50, 50), (80, 80), (100, 100)))

    def test_resize_failure_keeps_previous_image_and_coordinates(self):
        from PIL import Image, ImageTk
        canvas = self.scope['canvas']
        self.scope['latest'] = 1, Image.new('RGB', (80, 60), 'red')
        with mock.patch.object(self.win, 'after') as schedule, \
                mock.patch.object(canvas, 'winfo_width', return_value=160), \
                mock.patch.object(canvas, 'winfo_height', return_value=120):
            self.scope['draw']()
            old = self.scope['transform']
            photo = self.scope['photo']
            self.scope['latest'] = 2, Image.new('RGB', (80, 40), 'blue')
            with mock.patch.object(ImageTk, 'PhotoImage', side_effect=MemoryError):
                self.scope['draw']()
                self.assertEqual(self.scope['transform'], old)
                self.assertIs(self.scope['photo'], photo)
            schedule.call_args.args[1]()
            self.assertEqual(self.scope['transform'], (0, 20, 160, 80, 80, 40))
            self.assertEqual(self.scope['displayed'][0], 2)
            self.assertEqual(len(canvas.find_withtag('screen')), 1)

    def test_paste_reuses_the_pillow_block_until_dimensions_change(self):
        from PIL import Image, ImageTk
        canvas = self.scope['canvas']
        new_block = Image.core.new_block
        with mock.patch.object(canvas, 'winfo_width', return_value=160), \
                mock.patch.object(canvas, 'winfo_height', return_value=120), \
                mock.patch.object(self.win, 'after'), \
                mock.patch.object(Image.core, 'new_block', wraps=new_block) as alloc:
            for number in range(1, 81):
                self.scope['latest'] = number, Image.new('RGB', (80, 60), (number, 10, 99))
                self.scope['draw']()
            self.assertEqual(alloc.call_count, 1)
            self.scope['latest'] = 81, Image.new('RGB', (80, 40), 'blue')
            self.scope['draw']()
            self.assertEqual(alloc.call_count, 2)
            self.assertEqual(ImageTk.getimage(self.scope['photo']).getpixel((1, 1))[:3], (0, 0, 255))

    def test_hover_drag_and_release(self):
        def event(x):
            return SimpleNamespace(num=1, x=x, y=234)
        for i in range(700):
            self.scope['pointer'](event(i))
        self.assertEqual(self.packets, [])
        self.scope['mouse'](event(700), True)
        self.scope['pointer'](event(701))
        self.scope['mouse'](event(702), False)
        self.scope['pointer'](event(703))
        self.scope['release'](None)
        self.scope['hover'].flush()
        self.assertEqual([struct.unpack('>BBHH', packet) for packet in self.packets], [
            (5, 0, 770, 16), (5, 0, 734, 125), (5, 0, 699, 234),
            (5, 0, 700, 234), (5, 1, 700, 234), (5, 1, 701, 234),
            (5, 1, 702, 234), (5, 0, 702, 234)])

    def test_first_click_and_large_jumps_fit_mouse_packets(self):
        self.scope['mouse'](SimpleNamespace(num=1, x=-1, y=700), True)
        self.scope['pointer'](SimpleNamespace(x=800, y=-5))
        self.scope['release'](None)
        packets = [struct.unpack('>BBHH', packet) for packet in self.packets]
        self.assertEqual(packets[0], (5, 0, 770, 16))
        press = next(i for i, row in enumerate(packets) if row[1])
        self.assertEqual(packets[press - 1:press + 1], [(5, 0, 0, 599), (5, 1, 0, 599)])
        self.assertEqual(packets[-2:], [(5, 1, 799, 0), (5, 0, 799, 0)])
        for before, after in zip(packets, packets[1:]):
            for axis in (2, 3):
                self.assertLessEqual(abs(before[axis] - after[axis]), 127)
        self.scope['transform'] = 0, 0, 800, 600, 400, 300
        self.scope['pointer'](SimpleNamespace(x=760, y=50), immediate=True)
        self.assertEqual([struct.unpack('>BBHH', p) for p in self.packets[-2:]],
                         [(5, 0, 370, 16), (5, 0, 380, 25)])

    def shortcut(self, symbol):
        self.scope['latest'] = True
        ctrl, key = [SimpleNamespace(keysym_num=n) for n in (0xffe3, symbol)]
        for event in (ctrl, key):
            self.scope['key'](event, True)
        for event in (key, ctrl):
            self.scope['key'](event, False)

    def test_tab_refresh_has_no_motion_or_extra_frame_requests(self):
        self.stop_timers()
        self.shortcut(ord('1'))
        self.assertIsNotNone(self.scope['refresh_timer'])
        self.win.after(650, self.win.quit)
        self.tk.Misc.mainloop(self.win)
        self.assertIsNone(self.scope['refresh_timer'])
        self.assertEqual([p[0] for p in self.packets], [4] * 4 + [5] * 4)
        self.assertEqual(self.packets[4:], [struct.pack('>BBHH', 5, 0, 770, 16)] * 4)
        self.scope['send_point'](771, 16)
        self.assertEqual(self.packets[8:], [struct.pack('>BBHH', 5, 0, 771, 16)])

    def test_tab_refresh_stops_at_first_frame_and_preserves_pointer(self):
        self.stop_timers()
        self.scope['sent_pointer'] = 405, 328, 800, 600
        self.shortcut(0xff09)
        self.win.after(120, self.scope.update, {'seq': 1})
        self.win.after(340, self.win.quit)
        self.tk.Misc.mainloop(self.win)
        self.assertEqual(self.packets[4:], [struct.pack('>BBHH', 5, 0, 405, 328)])
        self.assertIsNone(self.scope['refresh_timer'])

    def test_tab_refresh_cancels_on_input_focus_and_resize(self):
        self.stop_timers()
        for symbol in (ord('0'), ord('a'), 0xff0d):
            self.shortcut(symbol)
            self.assertIsNone(self.scope['refresh_timer'])
        self.shortcut(ord('2'))
        self.shortcut(ord('9'))
        self.assertEqual(len(self.win.tk.call('after', 'info')), 1)
        self.scope['release'](None)
        self.assertIsNone(self.scope['refresh_timer'])
        self.shortcut(ord('4'))
        self.scope['mouse'](SimpleNamespace(num=1, x=65, y=50), True)
        self.assertIsNone(self.scope['refresh_timer'])
        self.shortcut(ord('3'))
        self.assertIsNone(self.scope['refresh_timer'])
        self.scope['release'](None)
        self.shortcut(ord('4'))
        self.scope['transform'] = 0, 0, 800, 600, 400, 300
        sent = len(self.packets)
        self.win.after(260, self.win.quit)
        self.tk.Misc.mainloop(self.win)
        self.assertEqual(len(self.packets), sent)
        self.assertIsNone(self.scope['refresh_timer'])

    def test_keyboard_and_wheel_preserve_order(self):
        self.scope['latest'] = True
        self.scope['sent_pointer'] = 75, 80, 800, 600
        event = SimpleNamespace(x=75, y=80, keysym_num=97, state=0, delta=120)
        self.scope['pointer'](event)
        self.scope['key'](event, True)
        self.scope['key'](event, False)
        self.scope['pointer'](event)
        self.scope['scroll'](event)
        self.assertEqual([p[0] for p in self.packets], [5, 4, 4, 5, 4])
        self.scope['wheel_enabled'].set(False)
        self.scope['scroll'](event)
        self.assertEqual([p[:2] for p in self.packets[-2:]], [b'\x05\x08', b'\x05\x00'])

    def test_releasing_shift_first_does_not_block_wheel_or_zoom(self):
        self.scope['latest'] = True
        # Windows Tk reports the same virtual key but a new character on key-up.
        for code, sym, down in [(16, 0xffe1, True), (65, ord('A'), True),
                                (16, 0xffe1, False), (65, ord('a'), False)]:
            self.scope['key'](SimpleNamespace(keycode=code, keysym_num=sym), down)
        self.scope['scroll'](SimpleNamespace(delta=-120, state=0))
        self.scope['zoom']('0')
        self.assertEqual(list(struct.iter_unpack('>BB2xI', b''.join(self.packets))), [
            (4, 1, 0xffe1), (4, 1, ord('A')), (4, 0, 0xffe1), (4, 0, ord('A')),
            (4, 1, 0xff56), (4, 0, 0xff56),
            (4, 1, 0xffe3), (4, 1, ord('0')), (4, 0, ord('0')), (4, 0, 0xffe3)])

    def test_changed_digit_on_repeat_release_and_focus_loss(self):
        self.scope['latest'] = True
        def digit(sym, down):
            self.scope['key'](SimpleNamespace(keycode=49, keysym_num=sym), down)
        digit(ord('!'), True)
        digit(ord('1'), True)
        digit(ord('1'), False)
        digit(ord('1'), True)
        digit('??', False)
        digit(ord('!'), True)
        self.scope['release'](None)
        digit(ord('1'), False)  # late key-up after focus loss
        digit(ord('1'), True)
        digit(ord('!'), False)
        self.assertEqual(list(struct.iter_unpack('>BB2xI', b''.join(self.packets))), [
            (4, 1, 33), (4, 1, 33), (4, 0, 33), (4, 1, 49), (4, 0, 49),
            (4, 1, 33), (4, 0, 33), (4, 1, 49), (4, 0, 49)])

    def test_both_controls_with_same_virtual_key_have_separate_releases(self):
        self.scope['latest'] = True
        left, right = [SimpleNamespace(keycode=17, keysym_num=n) for n in (0xffe3, 0xffe4)]
        self.scope['key'](left, True)
        self.scope['key'](right, True)
        self.scope['key'](left, False)
        self.scope['zoom']('=')
        self.scope['release'](None)
        self.assertEqual(list(struct.iter_unpack('>BB2xI', b''.join(self.packets))), [
            (4, 1, 0xffe3), (4, 1, 0xffe4), (4, 0, 0xffe3),
            (4, 1, ord('=')), (4, 0, ord('=')), (4, 0, 0xffe4)])

    def test_zoom_does_not_release_held_control_or_leak_scroll(self):
        self.scope['latest'] = True
        def wheel(delta, state=4):
            self.scope['scroll'](SimpleNamespace(delta=delta, state=state))
        ctrl = SimpleNamespace(keysym_num=0xffe3)
        self.scope['key'](ctrl, True)
        wheel(60)
        wheel(60)
        wheel(-120, 5)
        self.scope['key'](ctrl, False)
        self.assertEqual(list(struct.iter_unpack('>BB2xI', b''.join(self.packets))), [
            (4, 1, 0xffe3), (4, 1, ord('=')), (4, 0, ord('=')), (4, 0, 0xffe3)])
        self.packets.clear()
        wheel(-60)
        self.scope['release'](None)
        wheel(-60)
        wheel(-60, 0)
        self.assertFalse(self.packets)

    def test_heartbeat_recovers_from_file_and_hint_allocation_failures(self):
        self.stop_timers()
        beat = self.root / 'viewer-alive'
        ping = self.scope['ping']
        with mock.patch.object(self.win, 'after') as schedule:
            with mock.patch.object(Path, 'touch', side_effect=MemoryError), \
                    mock.patch.dict(self.scope, needs_host_dns=mock.Mock(side_effect=MemoryError)):
                ping()
            self.assertFalse(beat.exists())
            schedule.assert_called_once_with(self.scope['HEARTBEAT_SECONDS'] * 1000, ping)
            schedule.reset_mock()
            with mock.patch.dict(self.scope, needs_host_dns=mock.Mock(side_effect=MemoryError)):
                ping()
            self.assertTrue(beat.is_file())
            schedule.assert_called_once()
            self.assertFalse(self.scope['host_dns_hint'])
            (self.root / 'connections.log').write_bytes(
                b'CONNECT_UNREACHABLE example.org HostMappingRequired 13\n')
            schedule.reset_mock()
            ping()
            self.assertTrue(self.scope['host_dns_hint'])
            self.assertIn('DNS 映射', self.win.title())
            self.assertFalse(self.scope['public_mode'].get())
            schedule.assert_called_once()
            schedule.reset_mock()
            self.scope['failure'] = 'disconnected'
            ping()
            schedule.assert_not_called()

    def test_mapped_dns_hint_does_not_change_access_or_interrupt_browsing(self):
        from tkinter import messagebox
        with mock.patch.object(messagebox, 'showinfo') as show:
            self.scope['ping']()
            self.assertEqual(self.win.title(), self.scope['title'])
            (self.root / 'connections.log').write_bytes(
                b'CONNECT_UNREACHABLE example.org HostMappingRequired 13\n')
            self.scope['ping']()
            self.assertIn('DNS 映射', self.win.title())
            show.assert_not_called()
            self.scope['web'].invoke('联网说明')
            self.assertIn('Start-Host-DNS.cmd', show.call_args.args[1])
            self.assertFalse(self.scope['public_mode'].get())
            self.assertFalse((self.root / 'public-https.enabled').exists())
            self.assertFalse((self.root / 'allowed-sites.txt').exists())

    def test_public_mode_requires_confirmation_and_can_be_revoked(self):
        from tkinter import messagebox
        command = '本次会话浏览公网（HTTPS）'
        marker = self.root / 'public-https.enabled'
        web = self.scope['web']
        self.assertFalse(self.scope['public_mode'].get())
        with mock.patch.object(messagebox, 'askokcancel', side_effect=[False, True]) as ask:
            web.invoke(command)
            self.assertFalse(marker.exists())
            self.assertEqual(ask.call_args.kwargs['default'], messagebox.CANCEL)
            web.invoke(command)
            self.assertEqual(marker.read_bytes(), b'public-https-443\n')
            self.assertIn('公网 HTTPS', self.win.title())
            with mock.patch.object(Path, 'unlink', side_effect=OSError('busy')), \
                    mock.patch.object(messagebox, 'showerror') as refused:
                web.invoke(command)
                self.assertTrue(self.scope['public_mode'].get())
                refused.assert_called_once()
            web.invoke(command)
            self.assertFalse(marker.exists())
            self.assertEqual(self.win.title(), self.scope['title'])
            self.assertEqual(ask.call_count, 2)

    def test_wide_page_menu_and_reset(self):
        self.scope['latest'] = True
        web = self.scope['web']
        for label, text in [('宽页面（50%）', '0-----'), ('放大网页', '='), ('缩小网页', '-'), ('恢复默认缩放', '0')]:
            self.packets.clear()
            web.invoke(label)
            self.assertEqual(len(self.packets), 1)
            strokes = list(struct.iter_unpack('>BB2xI', self.packets[0]))
            self.assertEqual(strokes[0], (4, 1, 0xffe3))
            self.assertEqual(strokes[-1], (4, 0, 0xffe3))
            self.assertEqual(strokes[1:-1], [(4, d, ord(c)) for c in text for d in (1, 0)])
        self.packets.clear()
        self.scope['buttons'] = 1
        web.invoke('宽页面（50%）')
        self.assertFalse(self.packets)

    def test_inspect_cancel_confirm_refresh_and_reopen(self):
        from tkinter import messagebox
        # Tk does not dispatch selection events to an unmapped list box.
        self.win.attributes('-alpha', 0.0)
        self.win.deiconify()
        self.win.update()
        log = self.root / 'connections.log'
        grants = self.root / 'allowed-sites.txt'
        log.write_bytes(b'CONNECT_REFUSED img.example.org\n' * 2)
        inspected = []

        def inspect(panel):
            panel.attributes('-alpha', 0.0)
            panel.update()
            rows = next(w for w in panel.winfo_children() if isinstance(w, self.tk.Listbox))
            buttons = {b.cget('text'): b for w in panel.winfo_children() for b in w.winfo_children()
                       if isinstance(b, self.tk.Button)}
            grant = buttons['临时放行所选域名…']
            self.assertTrue(rows.winfo_ismapped())
            self.assertEqual(str(grant.cget('state')), 'disabled')
            if not inspected:
                for approved in (False, True):
                    self.assertEqual(rows.get(0).strip(), '2 次    img.example.org')
                    rows.selection_set(0)
                    rows.event_generate('<<ListboxSelect>>')
                    rows.update_idletasks()
                    self.assertEqual(str(grant.cget('state')), 'normal')
                    with mock.patch.object(messagebox, 'askokcancel', return_value=approved) as ask, \
                            mock.patch.object(messagebox, 'showinfo') as info:
                        grant.invoke()
                        self.assertEqual(ask.call_args.kwargs['default'], messagebox.CANCEL)
                        self.assertEqual(info.called, approved)
                    self.assertEqual(grants.exists(), approved)
                self.assertEqual(grants.read_bytes(), b'img.example.org\n')
                self.assertIn('没有', rows.get(0))
                with log.open('ab') as out:
                    out.write(b'CONNECT_REFUSED other.example.org\n')
                buttons['刷新列表'].invoke()
            self.assertEqual(rows.get(0).strip(), '1 次    other.example.org')
            self.assertEqual(rows.size(), 1)
            inspected.append(True)
            buttons['关闭'].invoke()

        with mock.patch.object(self.win, 'wait_window', side_effect=inspect):
            self.scope['blocked_sites']()
            self.scope['blocked_sites']()
        self.assertEqual(inspected, [True, True])


if __name__ == '__main__':
    unittest.main()
