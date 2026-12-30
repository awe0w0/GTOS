"""Lifetime of the packaged GTOS viewer, guest and its HTTPS relay."""
import errno
import hashlib
import math
import os
import shutil
import struct
import threading
import time


SESSION_SECONDS = 8 * 60 * 60
HEARTBEAT_SECONDS = 12
VIEWER_TIMEOUT = 90
SELF_TEST_SECONDS = 600
WARNING_SECONDS = 10 * 60
VM_FREE_RESERVE = 256 * 1024 ** 2


def prepare_disk(source, destination, expected):
    """Stage the immutable NVMe base in the private runtime directory if it fits."""
    size = expected['bytes']
    if source.is_symlink() or not source.is_file() or source.stat().st_size != size:
        raise ValueError('Invalid Chromium resource disk')
    if shutil.disk_usage(destination.parent).free < size + VM_FREE_RESERVE:
        return False
    created = False
    try:
        with source.open('rb') as image, destination.open('xb') as copy:
            created = True
            shutil.copyfileobj(image, copy, 1024 * 1024)
        digest = hashlib.sha256()
        with destination.open('rb') as copy:
            for chunk in iter(lambda: copy.read(1024 * 1024), b''):
                digest.update(chunk)
        if destination.stat().st_size != size or digest.hexdigest() != expected['sha256']:
            raise ValueError('Chromium resource disk copy failed verification')
        # Windows cannot unlink a read-only copy if verification fails.
        destination.chmod(0o444)
        return True
    except (OSError, ValueError) as error:
        if created:
            destination.unlink()
        if isinstance(error, OSError) and error.errno == errno.ENOSPC:
            return False
        raise


class DisplayWriter(threading.Thread):
    """One ordered RFB byte stream, without blocking Tk on the WSL pipe."""

    BUFFER_LIMIT = 65536

    def __init__(self, stream, on_error):
        super().__init__(daemon=True)
        self.stream = stream
        self.on_error = on_error
        self.ready = threading.Condition()
        self.pending = bytearray()
        self.stopped = False

    def send(self, packet):
        with self.ready:
            if self.stopped:
                raise OSError('Display writer closed')
            if len(self.pending) + len(packet) > self.BUFFER_LIMIT:
                message = '画面连接持续阻塞，输入队列已满'
            else:
                try:
                    self.pending.extend(packet)
                except MemoryError:
                    message = '内存不足，无法继续发送输入'
                else:
                    self.ready.notify()
                    return
            # Never discard just one key release or part of an RFB message.
            self.stopped = True
            self.pending.clear()
            self.ready.notify()
        self.on_error(message)
        raise OSError(message)

    def stop(self):
        with self.ready:
            self.stopped = True
            self.pending.clear()
            self.ready.notify()

    def run(self):
        try:
            fd = self.stream.fileno()
            while True:
                with self.ready:
                    self.ready.wait_for(lambda: self.stopped or self.pending)
                    if self.stopped:
                        return
                    block, self.pending = self.pending, bytearray()
                # No queue lock or Python buffered stream lock during a stall.
                data = memoryview(block)
                while data:
                    n = os.write(fd, data)
                    if n <= 0:
                        raise OSError('Display pipe closed')
                    data = data[n:]
        except (OSError, ValueError, MemoryError) as error:
            self.stop()
            self.on_error(str(error) or type(error).__name__)


class HoverMotion:
    """Bound idle mouse traffic while keeping input transitions ordered."""

    def __init__(self, timer, send):
        self.timer = timer
        self.send = send
        self.pending = None
        self.handle = None

    def move(self, x, y):
        self.pending = (x, y)
        if self.handle is None:
            self.handle = self.timer.after(8, self.emit)

    def emit(self):
        point = self.pending
        self.pending = self.handle = None
        if point is not None:
            self.send(*point)

    def flush(self, *, discard=False):
        if self.handle is not None:
            self.timer.after_cancel(self.handle)
            if discard:
                self.pending = None
            self.emit()


class WheelPaging:
    """Translate a wheel detent to a single focused-page key pair on this image."""

    def __init__(self):
        self.partial = 0
        self.last = None

    def step(self, delta, now, *, enabled, busy):
        # No synthetic keys in the middle of drags, shortcuts or text input.
        if busy or not enabled or not delta:
            self.partial = 0
            return False
        if self.partial * delta < 0:
            self.partial = 0
        self.partial += delta
        if abs(self.partial) < 120:
            return False
        self.partial = 0
        # Drop fast repeats instead of accumulating pages after the user stops.
        if self.last is not None and now - self.last < .15:
            return False
        self.last = now
        return True

    def packet(self, delta, now, *, enabled, busy):
        if not self.step(delta, now, enabled=enabled, busy=busy):
            return b''
        symbol = 0xff55 if delta > 0 else 0xff56  # X11 Prior / Next
        return b''.join(struct.pack('>BB2xI', 4, down, symbol) for down in (1, 0))


def limits(mode):
    """Stop the guest first, then its guard, then the private relay."""
    if mode == 'test':
        guard = SELF_TEST_SECONDS
    elif mode == 'show':
        guard = SESSION_SECONDS + 60
    else:
        raise ValueError('Unexpected session mode')
    return guard, guard + 60


def warning_minutes(elapsed):
    remaining = SESSION_SECONDS - elapsed
    if remaining > WARNING_SECONDS:
        return None
    return max(0, math.ceil(remaining / 60))


def check_browser_status(lines):
    """Keep other tabs usable if a single renderer reports a failure."""
    for line in lines:
        if line == b'CHROMIUM BROWSER RTC UNAVAILABLE':
            raise RuntimeError('Browser clock unavailable')
        if (line in (b'CHROMIUM BROWSER LIMITED', b'CHROMIUM BROWSER CLEANUP FAIL') or
                (line.startswith(b'CHROMIUM BROWSER EXIT ') and
                 line != b'CHROMIUM BROWSER EXIT 00000000')):
            raise RuntimeError('Browser stopped: ' + line[:120].decode('ascii', 'replace'))


def check_browser_faults(lines):
    """One renderer can die while the main process still shuts down cleanly."""
    check_browser_status(lines)
    faults = (b'CONTENT AP SCHEDULER UNAVAILABLE', b'WORKER POOL LIMITED',
              b'NATIVE USER FAULT', b'CONTENT SHELL FAULT', b'V8 javascript OOM',
              b'V8 process OOM', b'GTOS CONTENT HEAP FAIL', b':FATAL:',
              b'Native thread creation returned ', b'GTOS Mojo frame exceeds the channel budget',
              b'GTOS Mojo outgoing queue exhausted')
    for line in lines:
        if any(marker in line for marker in faults):
            raise RuntimeError('Browser fault: ' + line[:240].decode('utf-8', 'replace'))


def verify_browser_exit(lines, *, require_high=False, require_workers=False):
    check_browser_faults(lines)
    exits = [line for line in lines if line.startswith(b'CHROMIUM BROWSER EXIT ')]
    cleanup = b'CHROMIUM BROWSER CLEANUP PASS'
    if (exits != [b'CHROMIUM BROWSER EXIT 00000000'] or lines.count(cleanup) != 1 or
            lines[-1] != cleanup):
        raise RuntimeError('Missing clean browser exit')

    def counter(name):
        values = [line[len(name):] for line in lines if line.startswith(name)]
        if len(values) != 1 or len(values[0]) != 8 or not all(
                byte in b'0123456789ABCDEF' for byte in values[0]):
            raise RuntimeError('Missing or invalid counter: ' + name.decode())
        return int(values[0], 16)

    if require_workers:
        # A booted AP may still fail its memory-type check before accepting work.
        for name in (b'WORKER READY ', b'WORKER VERIFIED CPUS ', b'CONTENT AP SCHEDULER WORKERS '):
            if counter(name) != 7:
                raise RuntimeError('Expected seven workers: ' + name.decode())
        if counter(b'WORKER FAILED ') or counter(b'CONTENT AP EXECUTED CPU MASK ') != 0xfe:
            raise RuntimeError('Incomplete browser CPU coverage')
        entries = [counter(b'CONTENT AP SLOT %08X APIC %08X USER ENTRIES ' % (i, i))
                   for i in range(1, 8)]
        if not all(entries) or sum(entries) != counter(b'CONTENT AP USER ENTRIES '):
            raise RuntimeError('Inconsistent browser worker activity')

    for name in (b'CONTENT AP FAULTS ', b'CONTENT AP FAILURES ', b'CONTENT SHELL SLOTS AFTER REAP ',
                 b'CONTENT TCP HANDLES AFTER REAP ', b'CONTENT EVENT OBJECTS AFTER REAP ',
                 b'CONTENT EVENT HANDLES AFTER REAP '):
        if counter(name):
            raise RuntimeError('Nonzero counter: ' + name.decode())
    if any(line.startswith((b'CHROMIUM EVENT ', b'CONTENT EVENT LIMIT HITS ')) for line in lines):
        if counter(b'CONTENT EVENT LIMIT HITS '):
            raise RuntimeError('Browser event pool exhausted')
        for name in (b'OBJECT', b'HANDLE'):
            peak = counter(b'CONTENT EVENT PEAK ' + name + b'S ')
            if not 0 < peak <= counter(b'CHROMIUM EVENT ' + name + b' LIMIT '):
                raise RuntimeError('Invalid browser event peak')
    if any(line.startswith((b'CHROMIUM SHARED ', b'CONTENT SHARED ')) for line in lines):
        if counter(b'CONTENT SHARED LIMIT HITS '):
            raise RuntimeError('Browser shared memory table exhausted')
        for name in (b'OBJECT', b'HANDLE', b'MAPPING'):
            peak = counter(b'CONTENT SHARED PEAK ' + name + b'S ')
            if not 0 < peak <= counter(b'CHROMIUM SHARED ' + name + b' LIMIT '):
                raise RuntimeError('Invalid browser shared memory peak')
            if counter(b'CONTENT SHARED ' + name + b'S AFTER REAP '):
                raise RuntimeError('Browser shared memory still in use after exit')
    if any(line.startswith(b'CONTENT EVENT WAIT') for line in lines):
        # Both cumulative counts can wrap independently in a long session.
        counter(b'CONTENT EVENT WAITS AT NOTIFICATION ')
        counter(b'CONTENT EVENT WAIT CANDIDATES ')
        if counter(b'CONTENT EVENT WAITS AFTER REAP '):
            raise RuntimeError('Event waits left after browser exit')
    if any(line.startswith(b'CHROMIUM TASK SLOT LIMIT ') for line in lines):
        if not 0 < counter(b'CONTENT TASK PEAK SLOTS ') <= counter(b'CHROMIUM TASK SLOT LIMIT '):
            raise RuntimeError('Invalid browser task peak')
        for name in (b'CONTENT TASK SLOT LIMIT HITS ', b'CONTENT PROCESS THREAD LIMIT HITS ',
                     b'CONTENT SCHEDULER REFUSALS '):
            if counter(name):
                raise RuntimeError('Browser task admission failed: ' + name.decode())
    created = counter(b'CONTENT SHELL TASKS CREATED ')
    baseline = counter(b'CONTENT SHELL FREE BASELINE ')
    if not created or created != counter(b'CONTENT SHELL TASKS RETIRED '):
        raise RuntimeError('Browser tasks not retired')
    if not baseline or baseline != counter(b'CONTENT SHELL FREE AFTER REAP '):
        raise RuntimeError('Guest pages not reclaimed')
    if require_high or any(line.startswith(b'CONTENT HIGH FREE ') for line in lines):
        high = counter(b'CONTENT HIGH FREE BASELINE ')
        if (require_high and not high) or high != counter(b'CONTENT HIGH FREE AFTER REAP '):
            raise RuntimeError('Guest high pages not reclaimed')


def watch_viewer(control, proc, log):
    """Only a changing heartbeat counts. A stale file must not pin QEMU."""
    beat = control / 'viewer-alive'
    last = None
    start = time.monotonic()
    deadline = start + VIEWER_TIMEOUT
    position = 0
    pending = b''
    while True:
        # QEMU appends to a private file. A register value or line ending can
        # straddle two polls, so act on complete records only.
        try:
            with log.open('rb') as stream:
                stream.seek(position)
                fresh = stream.read(65536)
                position = stream.tell()
        except FileNotFoundError:
            fresh = b''
        if fresh:
            *lines, pending = (pending + fresh).split(b'\n')
            check_browser_status(line.rstrip(b'\r') for line in lines)
            pending = pending[:256]
        # Control files live on the Windows share. A failed stat is neither
        # a close request nor a heartbeat. Keep polling without extending
        # the deadline until the viewer actually updates its marker.
        try:
            if (control / 'close').exists():
                return 'closed'
        except OSError:
            pass
        if proc.poll() is not None:
            raise RuntimeError('QEMU stopped unexpectedly')
        now = time.monotonic()
        if now - start >= SESSION_SECONDS:
            return 'expired'
        try:
            stamp = beat.stat().st_mtime_ns
        except OSError:
            stamp = None
        if stamp is not None and stamp != last:
            last = stamp
            deadline = now + VIEWER_TIMEOUT
        elif now >= deadline:
            raise RuntimeError('No local viewer heartbeat')
        time.sleep(.5)
