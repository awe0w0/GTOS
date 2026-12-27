"""Seven live sites in the Windows GTOS Chromium package. Run from the unpacked kit."""
import json
from pathlib import Path
import runpy
import sys
import time
from types import SimpleNamespace
from unittest import mock

# Minimum counts of characteristic RGB pixels in the content area at 800x600.
# Sites can change their layout. Inspect error.png before attributing a timeout.
PAGES = {
    'news': ('https://news.ycombinator.com/', {0xff6600: 1800, 0xf6f6ef: 2500}),
    'blog': ('https://daringfireball.net/colophon/', {0x4a525a: 54000, 0xdddddd: 140}),
    'go': ('https://go.dev/doc/', {0x007d9c: 3400, 0x202224: 300}),
    'w3': ('https://www.w3.org/', {0x005a9c: 90, 0xf8f8fb: 1000, 0: 300}),
    'wiki': ('https://www.wikipedia.org/', {0x3366cc: 500, 0: 90}),
    'cn': ('https://www.runoob.com/', {0x96b97d: 1900, 0xf5f5fb: 2500}),
    'baidu': ('https://www.baidu.com/', {0xe10602: 400, 0x2932e1: 300}),
}
ROUNDS = 16
CTRL = 0xffe3


def visible(frame):
    if frame.size != (800, 600):
        raise ValueError('Expected an 800x600 guest display')
    body = frame.crop((226, 295, 646, 514)).convert('RGB')
    pixels = {int.from_bytes(bytes(rgb), 'big'): count
              for count, rgb in body.getcolors(body.width * body.height)}
    matches = [label for label, (_, colors) in PAGES.items()
               if all(pixels.get(key, 0) >= n for key, n in colors.items())]
    return matches[0] if len(matches) == 1 else None


def check_session(directory, output, *, windows=False):
    for name in ('prepare', 'web'):
        rows = (directory / (name + '-runs.jsonl')).read_bytes().splitlines()
        row = json.loads(rows[-1])
        if not (row['stage'] == name and row['ok'] and row['exit_code'] == 0
                and row['verdict'] and all(row['verdict'].values())):
            raise RuntimeError('Guard failed: ' + name)
    if (directory / 'session-end.txt').read_text() != 'closed':
        raise RuntimeError('Viewer did not close normally')
    lines = (directory / 'debugcon.log').read_bytes().splitlines()
    verify = runpy.run_path('tools/web_session.py')['verify_browser_exit']
    verify(lines, require_high=True, require_workers=True)
    for name in (b'CONTENT TASK PEAK SLOTS ', b'CONTENT EVENT PEAK OBJECTS '):
        if not any(line.startswith(name) for line in lines):
            raise RuntimeError('Missing capacity counters')
    if windows:
        return
    expected = [(str(i), label) for i in range(ROUNDS) for label in PAGES]
    measured = (output / 'many.tsv').read_text().splitlines()
    if len(measured) != len(expected):
        raise RuntimeError('Missing switch samples')
    for event, (index, site) in zip(measured, expected):
        run, target, elapsed = event.split()
        if (run, target) != (index, site) or not 0 < float(elapsed) <= 40000:
            raise RuntimeError('Unexpected switch: ' + event)


def exercise(view, output, *, windows=False):
    def frame():
        return view['latest'][1]

    def send(*keys):
        for code in keys:
            view['key'](SimpleNamespace(keysym_num=code), True)
        for code in reversed(keys):
            view['key'](SimpleNamespace(keysym_num=code), False)

    def ready(condition, seconds, name):
        deadline = time.monotonic() + seconds
        while not view['latest'] or not condition(frame()):
            if time.monotonic() >= deadline:
                raise TimeoutError('Missing ' + name)
            yield .2
        frame().save(output / (name + '.png'))
        print(name, flush=True)

    def blank(image):
        return (image.size == (800, 600) and image.getpixel((300, 190)) != (255, 255, 255)
                and image.crop((270, 390, 560, 480)).getextrema() == ((255, 255),) * 3)

    started = time.monotonic()
    yield from ready(blank, 255, 'initial')
    (output / 'first.txt').write_text('%.6f\n' % (time.monotonic() - started))
    opened = []
    for name, (url, _) in PAGES.items():
        if opened:
            if visible(frame()) != opened[-1]:
                raise RuntimeError('Lost previous page before ' + name)
            send(CTRL, ord('t'))
            yield 2
            yield from ready(blank, 60, 'blank-' + name)
        yield 1
        send(CTRL, ord('l'))
        yield .6
        for char in url:
            if char == ':':
                send(0xffe1, ord(char))
                yield .45
            else:
                send(ord(char))
                yield .22
        send(0xff0d)
        yield from ready(lambda image: visible(image) == name, 105, 'first-' + name)
        yield 8
        frame().save(output / ('steady-' + name + '.png'))
        opened.append(name)
        if windows:
            yield from transient_windows(view, frame, send, ready, blank, output)
            break

    if windows:
        send(CTRL, ord('w'))
        yield 45
        frame().save(output / 'end.png')
        return

    yield 12
    with (output / 'many.tsv').open('x', encoding='ascii') as timings:
        for i in range(ROUNDS):
            for j, name in enumerate(opened):
                if visible(frame()) != opened[j - 1]:
                    raise RuntimeError('Unexpected page before ' + name)
                start = time.monotonic()
                send(CTRL, ord(str(j + 1)))
                while visible(frame()) != name:
                    if time.monotonic() - start > 40:
                        raise TimeoutError(('switch', name, i))
                    yield .05
                elapsed = (time.monotonic() - start) * 1000
                print(i, name, '%.3f' % elapsed, sep='\t', file=timings, flush=True)
                if i in (0, ROUNDS - 1):
                    frame().save(output / ('switch-%d-%s.png' % (i, name)))
                yield .25
    while len(opened) > 1:
        name = opened.pop()
        send(CTRL, ord('w'))
        yield from ready(lambda image: visible(image) == opened[-1], 50, 'closed-' + name)
        yield 1
    send(CTRL, ord('w'))
    yield 45
    frame().save(output / 'end.png')


def transient_windows(view, frame, send, ready, blank, output):
    # Coordinates from the 800x600 GTOS Chromium window. Probe the actual
    # desktop pointer rather than inferring clicks from queued events.
    def point(px, py):
        left, top, dw, dh, w, h = view['transform']
        return SimpleNamespace(x=left + (dw * px + w - 1) // w,
                               y=top + (dh * py + h - 1) // h, num=1)

    def at(image, x, y):
        return (image.crop((x, y, x + 1, y + 17)).tobytes() == bytes.fromhex('081119') * 17
                and image.getpixel((x + 2, y + 10)) == (250, 252, 254))

    def hover(x, y, name):
        view['pointer'](point(x, y))
        yield from ready(lambda im: at(im, x, y), 8, name)
        yield 3
        frame().save(output / (name + '-steady.png'))

    def news(image):
        return visible(image) == 'news'

    def menu(image):
        # The news header remains partially visible to the left of the popup.
        band = image.crop((370, 298, 630, 330)).tobytes()
        return band.count(b'\xff\xff\xff') > 6000 and b'\xff\x66\x00' not in band

    yield from ready(news, 30, 'before-menu')
    for i in range(1000):
        view['pointer'](point(265 + i % 150, 310))
    yield .5
    yield from hover(509, 227, 'new-tab-hover')
    yield from hover(645, 269, 'menu-hover')
    for how in ('keyboard', 'click'):
        if how == 'keyboard':
            send(0xffe9, ord('f'))
        else:
            view['mouse'](point(645, 269), True)
            yield .25
            view['mouse'](point(645, 269), False)
        yield 3
        yield from ready(lambda im: menu(im) and not blank(im), 15, 'menu-' + how)
        send(0xff1b)
        yield from ready(lambda im: news(im) and not menu(im), 15, 'dismissed-' + how)
        yield 1
    for key in ('n', 't'):
        send(CTRL, ord(key))
        yield from ready(blank, 40, 'new-' + key)
        yield 2
        send(CTRL, ord('w'))
        yield from ready(news, 40, 'closed-' + key)
        yield 1

    # Changing a private-window request into a standard tab would lose
    # isolation. Keep the original page focused when private mode is disabled.
    send(CTRL, 0xffe1, ord('N'))
    yield 5
    if not news(frame()):
        raise RuntimeError('Incognito shortcut replaced the current page')
    frame().save(output / 'private-shortcut.png')

    def opener(image):
        return image.crop((390, 325, 610, 483)).getextrema() == ((0, 0), (128, 128), (128, 128))

    # Use a real user gesture and window features. A plain target=_blank
    # link would not go through Chromium's NEW_POPUP disposition.
    url = ('data:text/html,<body%20bgcolor=teal%20onclick="'
           "window.open('https://news.ycombinator.com/','','width=300')\">")
    send(CTRL, ord('t'))
    yield 2
    yield from ready(blank, 40, 'popup-tab')
    send(CTRL, ord('l'))
    yield .6
    for ch in url:
        if ch in ':<>"%()':
            send(0xffe1, ord(ch))
            yield .45
        else:
            send(ord(ch))
            yield .22
    send(0xff0d)
    yield from ready(opener, 40, 'popup-source')
    yield 1
    view['mouse'](point(317, 390), True)
    yield .25
    view['mouse'](point(317, 390), False)
    yield from ready(news, 80, 'popup-content')
    yield 1
    send(CTRL, ord('w'))
    yield from ready(opener, 40, 'popup-closed')
    send(CTRL, ord('w'))
    yield from ready(news, 40, 'opener-closed')


def run(output, *, windows=False):
    import tkinter
    from tkinter import messagebox

    output.mkdir()
    loop = tkinter.Tk.mainloop
    failures = []
    sessions = []

    def mainloop(window):
        # viewer.py enters the Tk loop directly at module scope. Drive its real
        # keyboard and RFB display without taking focus on the host desktop.
        view = sys._getframe(1).f_globals
        window.withdraw()
        directory = view['directory']
        sessions.append(directory)
        (output / 'session.txt').write_text(str(directory), encoding='utf-8')
        print('Session', directory, flush=True)
        steps = exercise(view, output, windows=windows)
        deadline = time.monotonic() + 1100

        def tick():
            try:
                if view['failure'] or view['vm'].poll() is not None:
                    raise RuntimeError('Viewer or guest stopped')
                if time.monotonic() >= deadline:
                    raise TimeoutError('Browser session')
                window.after(round(1000 * next(steps)), tick)
            except StopIteration:
                view['close']()
            except Exception as error:
                failures.append(error)
                try:
                    if view['latest']:
                        view['latest'][1].save(output / 'error.png')
                finally:
                    view['close']()

        window.after(1000, tick)
        loop(window)

    def on_error(*args, **kwargs):
        failures.append(RuntimeError(str(args)))

    with mock.patch.object(tkinter.Tk, 'mainloop', mainloop), \
            mock.patch.object(messagebox, 'showerror', on_error), \
            mock.patch.object(sys, 'argv', ['tools/launcher.py', 'show']):
        runpy.run_path('tools/launcher.py', run_name='__main__')
    if failures:
        raise failures[0]
    directory, = sessions
    check_session(directory, output, windows=windows)
    if windows:
        print('Toolbar, menus, new tabs and browser cleanup passed')
    else:
        print('Seven sites, %d switches, guards and browser cleanup passed' % (len(PAGES) * ROUNDS))


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3) or sys.argv[2:] not in ([], ['--windows']):
        raise SystemExit('Usage from the unpacked package: gtos_web_tabs_live.py FRESH_OUTPUT [--windows]')
    run(Path(sys.argv[1]).resolve(), windows=len(sys.argv) == 3)
