"""Lifetime of the packaged GTOS viewer, guest and its HTTPS relay."""
import math
import struct
import time


SESSION_SECONDS = 8 * 60 * 60
HEARTBEAT_SECONDS = 12
VIEWER_TIMEOUT = 90
SELF_TEST_SECONDS = 600
WARNING_SECONDS = 10 * 60


class WheelPaging:
    """Translate a wheel detent to a single focused-page key pair on this image."""

    def __init__(self):
        self.partial = 0
        self.last = None

    def packet(self, delta, now, *, enabled, busy):
        # No synthetic keys in the middle of drags, shortcuts or text input.
        if busy or not enabled or not delta:
            self.partial = 0
            return b''
        if self.partial * delta < 0:
            self.partial = 0
        self.partial += delta
        if abs(self.partial) < 120:
            return b''
        self.partial = 0
        # Drop fast repeats instead of accumulating pages after the user stops.
        if self.last is not None and now - self.last < .15:
            return b''
        self.last = now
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


def check_browser_faults(lines):
    """One renderer can die while the main process still shuts down cleanly."""
    faults = (b'NATIVE USER FAULT', b'CONTENT SHELL FAULT', b'V8 javascript OOM',
              b'V8 process OOM', b':FATAL:', b'GTOS Mojo frame exceeds the channel budget',
              b'GTOS Mojo outgoing queue exhausted')
    for line in lines:
        if any(marker in line for marker in faults):
            raise RuntimeError('Browser fault: ' + line[:240].decode('utf-8', 'replace'))


def verify_browser_exit(lines, *, require_high=False):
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

    for name in (b'CONTENT AP FAULTS ', b'CONTENT AP FAILURES ', b'CONTENT SHELL SLOTS AFTER REAP ',
                 b'CONTENT TCP HANDLES AFTER REAP ', b'CONTENT EVENT OBJECTS AFTER REAP ',
                 b'CONTENT EVENT HANDLES AFTER REAP '):
        if counter(name):
            raise RuntimeError('Nonzero counter: ' + name.decode())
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


def watch_viewer(control, proc):
    """Only a changing heartbeat counts. A stale file must not pin QEMU."""
    beat = control / 'viewer-alive'
    last = None
    start = time.monotonic()
    deadline = start + VIEWER_TIMEOUT
    while not (control / 'close').exists():
        if proc.poll() is not None:
            raise RuntimeError('QEMU stopped unexpectedly')
        now = time.monotonic()
        if now - start >= SESSION_SECONDS:
            return 'expired'
        try:
            stamp = beat.stat().st_mtime_ns
        except FileNotFoundError:
            stamp = None
        if stamp is not None and stamp != last:
            last = stamp
            deadline = now + VIEWER_TIMEOUT
        elif now >= deadline:
            raise RuntimeError('No local viewer heartbeat')
        time.sleep(.5)
    return 'closed'
