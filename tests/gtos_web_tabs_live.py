"""Live sites, window commands and hover previews in the unpacked GTOS kit."""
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
SOAK_ROUNDS = 700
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


def check_session(directory, output, rounds):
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
    if not rounds:
        return
    return check_switches((output / 'many.tsv').read_text(encoding='ascii').splitlines(), rounds)


def check_switches(measured, rounds):
    expected = [(str(i), label) for i in range(rounds) for label in PAGES]
    if len(measured) != len(expected):
        raise RuntimeError('Missing switch samples')
    samples = []
    for event, (index, site) in zip(measured, expected):
        run, target, elapsed = event.split()
        ms = float(elapsed)
        if (run, target) != (index, site) or not 0 < ms <= 40000:
            raise RuntimeError('Unexpected switch: ' + event)
        samples.append(ms)
    return samples


def exercise(view, output, mode, rounds):
    def frame():
        return view['painted_frame']

    def send(*keys):
        for code in keys:
            view['key'](SimpleNamespace(keysym_num=code), True)
        for code in reversed(keys):
            view['key'](SimpleNamespace(keysym_num=code), False)

    def ready(condition, seconds, name):
        deadline = time.monotonic() + seconds
        while frame() is None or not condition(frame()):
            if time.monotonic() >= deadline:
                raise TimeoutError('Missing ' + name)
            yield .2
        frame().save(output / (name + '.png'))
        print(name, flush=True)

    started = time.monotonic()
    yield from ready(new_tab_surface, 255, 'initial')
    (output / 'first.txt').write_text('%.6f\n' % (time.monotonic() - started))
    if mode == '--previews':
        yield from tab_previews(view, send, ready)
        return
    if mode == '--display':
        yield from display_switches(view, frame, send, ready, output)
        return
    if mode == '--new-tabs':
        yield from new_tabs(frame, send, ready, output)
        return
    if mode == '--ten-tabs':
        yield from ten_tabs(send, ready)
        return
    opened = []
    addresses = {}
    for name, (url, _) in PAGES.items():
        if opened:
            if visible(frame()) != opened[-1]:
                raise RuntimeError('Lost previous page before ' + name)
            send(CTRL, ord('t'))
            yield 2
            yield from ready(new_tab_surface, 60, 'blank-' + name)
        yield 1
        yield from navigate(send, url)
        yield from ready(lambda image: visible(image) == name, 105, 'first-' + name)
        yield 8
        frame().save(output / ('steady-' + name + '.png'))
        opened.append(name)
        if mode in ('--dozen', '--sixteen'):
            addresses[name] = address_prefix(frame())
            continue
        if not rounds:
            scenario = {'--windows': transient_windows, '--media': game_and_video, '--pixels': large_images,
                        '--repaint': recover_viewer,
                        '--public-tabs': public_tabs, '--recover': recover_tab,
                        '--history': restore_history, '--reload': reload_tabs,
                        '--reading': read_articles, '--daily': daily_pages}[mode]
            steps = scenario(view, frame, send, ready, output)
            if mode in ('--public-tabs', '--daily'):
                yield from public_browsing(view, steps)
            else:
                yield from steps
            send(CTRL, ord('w'))
            yield 45
            frame().save(output / 'end.png')
            return

    if mode in ('--dozen', '--sixteen'):
        steps = dozen_tabs(frame, send, ready, output, addresses, mode == '--sixteen')
        yield from public_browsing(view, steps)
        send(CTRL, ord('w'))
        yield 45
        frame().save(output / 'end.png')
        return

    yield 12
    with (output / 'many.tsv').open('x', encoding='ascii') as timings:
        for i in range(rounds):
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
                if i in (0, rounds - 1) or i % 50 == 0:
                    frame().save(output / ('switch-%d-%s.png' % (i, name)))
                yield .25
            if mode == '--mixed' and (i + 1) % 50 == 0:
                # Exercise renderer creation and teardown without repeatedly
                # reloading public sites. Keep the original tabs alive.
                with (output / 'reload.tsv').open('x' if i == 49 else 'a', encoding='ascii') as log:
                    yield from reload_tab(view, frame, send, ready, opened[-1], i + 1, log)
    while len(opened) > 1:
        name = opened.pop()
        send(CTRL, ord('w'))
        yield from ready(lambda image: visible(image) == opened[-1], 50, 'closed-' + name)
        yield 1
    send(CTRL, ord('w'))
    yield 45
    frame().save(output / 'end.png')


def display_switches(view, frame, send, ready, output):
    def page(image):
        for i, color in enumerate(((0, 128, 128), (255, 0, 0))):
            if all(image.getpixel((x, y)) == color
                   for x in (239, 420, 625) for y in (315, 404, 502)):
                return i
        return None

    # The RFB receiver and Tk run on separate threads. Match
    # the first target-colour frame actually drawn, even if Tk skipped one.
    now = time.perf_counter
    receive, transmit, draw = view['receive'], view['send'], view['draw']
    wires, frames, shown = {}, {}, []

    def incoming(size):
        data = receive(size)
        if size == 1 and data == b'\0':
            wires[view['seq'] + 1] = now()
        return data

    def outgoing(packet):
        if packet[0] == 3:
            number, image = view['latest']
            if number not in frames:
                frames[number] = now(), page(image)
        transmit(packet)

    def painted():
        old = view['displayed']
        draw()
        signature = view['displayed']
        if signature and signature != old:
            shown.append((now(), signature[0]))

    view.update(receive=incoming, send=outgoing, draw=painted)
    try:
        # Install the hooks before setup. The reader may already be blocked
        # inside the previous receive(1) when the hooks are installed.
        for i, background in enumerate(('teal', 'red')):
            if i:
                send(CTRL, ord('t'))
                yield from ready(new_tab_surface, 50, 'second')
                yield 1
            yield from navigate_html(send, '<body%20bgcolor=' + background + '>')
            yield from ready(lambda im: page(im) == i, 60, background)
            yield 2
        if not shown or shown[-1][1] not in wires:
            raise RuntimeError('Display timestamps missing after warm-up')
        with (output / 'display.tsv').open('x', encoding='ascii') as log:
            print('index pause_ms key_ms wire_ms frame_ms tk_ms sequence', file=log)
            for i in range(80):
                target = i % 2
                if page(frame()) != 1 - target:
                    raise RuntimeError('Unexpected source tab')
                pause = (20, 250, 500, 1000, 1000, 500, 250, 20)[i // 10]
                yield pause / 1000
                shown.clear()
                start = now()
                send(CTRL, ord('1') + target)
                sent = now()
                while True:
                    choice = next(((t, n) for t, n in shown if n in frames and
                                   frames[n][1] == target and wires.get(n, 0) >= start), None)
                    if choice:
                        break
                    if now() - start > 20:
                        raise TimeoutError(('Switch', i, page(frame()), shown[-4:],
                                            list(wires.items())[-4:], list(frames.items())[-4:]))
                    yield .01
                painted_at, number = choice
                times = [sent, wires[number], frames[number][0], painted_at]
                print(i, pause, *('%.3f' % ((t - start) * 1000) for t in times),
                      number, file=log, flush=True)
                if i % 10 == 9:
                    print('Rendered', i + 1, flush=True)

        # The compositor may coalesce intermediate tabs. Check that the last
        # tab stays selected for a full second after each burst.
        for i in range(6):
            target = i % 2
            for j in range(5):
                send(CTRL, ord('1') + (target ^ (j % 2)))
                yield .04
            yield 2
            yield from ready(lambda im: page(im) == target, 20, 'burst-%d' % i)
            for _ in range(20):
                yield .05
                if page(frame()) != target:
                    raise RuntimeError('Unstable selection after burst %d' % i)
    finally:
        view.update(receive=receive, send=transmit, draw=draw)
    send(CTRL, ord('w'))
    yield from ready(lambda im: page(im) == 0, 40, 'returned')
    send(CTRL, ord('w'))
    yield 45


def pointer_at(view, px, py):
    left, top, dw, dh, w, h = view['transform']
    return SimpleNamespace(x=left + (dw * px + w - 1) // w,
                           y=top + (dh * py + h - 1) // h, num=1)


CLICK_PAGE = '<body%20bgcolor=teal%20onclick="this.style.background=\'lime\'">'


def navigate(send, url):
    send(CTRL, ord('l'))
    yield .6
    yield from type_address(send, url)


def type_address(send, url):
    for ch in url:
        if ch in ':<>"%()?':
            send(0xffe1, ord(ch))
            yield .45
        else:
            send(ord(ch))
            yield .22
    send(0xff0d)


def navigate_html(send, html):
    yield from navigate(send, 'data:text/html,' + html)


def large_images(view, frame, send, ready, output):
    # Encode a real opaque PNG for every click. Check the rendered pixels,
    # not just onload. The first two RGBA images need 1023 and 1024 pages.
    page = ('<body%20bgcolor=silver%20onerror="document.body.innerText=event"'
            '%20onload="a=Array(1023,1024,2048);p=Array(\'teal\',\'lime\',\'red\');document.body.click()"'
            '%20onclick="a.push(c.height=a.shift());g=c.getContext(\'2d\');'
            'p.push(g.fillStyle=p.shift());g.fillRect(0,0,1024,c.height);i.src=c.toDataURL()">'
            '<img%20id=i><canvas%20hidden%20id=c%20width=1024>')
    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 40, 'new-images')
    yield 1
    # Avoid the VNC server synthesizing Shift releases for lowercase keysyms.
    yield from navigate_html(send, ''.join('%%%02x' % ord(c) if c.isupper() else c for c in page))
    colors = ((0, 128, 128), (0, 255, 0), (255, 0, 0))
    for i in range(9):
        if i:
            yield from click_page(view)
        color = colors[i % 3]

        def matches(image):
            return image.crop((427, 344, 581, 446)).getextrema() == tuple((v, v) for v in color)

        yield from ready(matches, 60, 'pixels-%d' % i)
        send(CTRL, ord('1'))
        yield from ready(lambda im: visible(im) == 'news', 30, 'news-%d' % i)
        send(CTRL, ord('2'))
        yield from ready(matches, 30, 'returned-%d' % i)
        yield 1
    send(CTRL, ord('w'))
    yield from ready(lambda im: visible(im) == 'news', 30, 'images-closed')


def public_page(image, name):
    if name == 'news':
        return visible(image) == name

    def pixels(box, rgb):
        area = image.crop(box)
        return dict((color, count) for count, color in area.getcolors(area.width * area.height)).get(rgb, 0)

    logo = (226, 295, 352, 380)
    if name == 'python':
        return (pixels(logo, (62, 123, 172)) >= 4 and
                pixels((240, 386, 613, 420), (0, 0, 0)) > 400)
    if name == 'rust':
        return (pixels((410, 302, 466, 361), (0, 0, 0)) > 900 and
                pixels((250, 390, 636, 465), (42, 52, 57)) > 300)
    if name == 'baidu':
        return (visible(image) == 'baidu' and
                pixels((330, 390, 647, 510), (36, 64, 179)) > 60)
    if name == 'bing':
        # The domestic selector and the cookie notice move the whole header.
        # "All" can come before or after AI Mode. Require the query and
        # the active underline together so an unstyled page won't pass.
        colors = [(242, 80, 34), (128, 186, 1), (2, 164, 239), (255, 185, 2)]
        for y in (330, 358, 373):
            badge = (258, y - 3, 282, y + 20)
            if not all(pixels(badge, color) >= 35 for color in colors):
                continue
            # Dark columns occupied by "linux" in the search field.
            query = image.crop((430, y, 470, y + 18))
            ink = ''.join('#' if any(max(query.getpixel((x, row))) <= 32
                                     for row in range(query.height)) else '.'
                          for x in range(query.width))
            if ink != '...........##.###...####.#...######.....':
                continue
            for left in (242, 353):
                if (pixels((left, y + 49, left + 34, y + 70), (0, 0, 0)) > 25 and
                        pixels((left, y + 76, left + 30, y + 82), (64, 64, 64)) >= 70):
                    return True
        return False
    if name == 'bilibili':
        # The download popover at the former close-button position disappears
        # on a tab switch. Check the two channel icons in the page itself.
        icons = (249, 445, 356, 510)
        return (pixels(icons, (255, 146, 18)) > 350 and
                pixels(icons, (240, 119, 117)) > 350 and
                pixels((367, 322, 599, 451), (241, 242, 243)) < 10000)
    raise ValueError(name)


def close_icon(image):
    # Only dismiss the known modal, never click a link when the layout changes.
    area = image.crop((367, 322, 599, 451))
    if area.tobytes().count(bytes.fromhex('f1f2f3')) < 23000:
        return False
    cross = image.crop((571, 324, 585, 338))
    return all((cross.getpixel((x, y)) == (255, 255, 255)) == (x == y or x + y == 13)
               for x in range(14) for y in range(14))


def public_browsing(view, scenario):
    from tkinter import messagebox

    choice = '本次会话浏览公网（HTTPS）'
    token = view['directory'] / 'public-https.enabled'
    if view['public_mode'].get() or token.exists():
        raise RuntimeError('Expected a fresh session')
    with mock.patch.object(messagebox, 'askokcancel', return_value=True) as ask:
        view['web'].invoke(choice)
        ask.assert_called_once()
    try:
        if not view['public_mode'].get() or token.read_bytes() != b'public-https-443\n':
            raise RuntimeError('Public mode did not start')
        yield from scenario
    except BaseException:
        # A stopped guest can destroy the Tk menu before the generator closes.
        # Revoke the grant without a Tcl call and preserve the original failure.
        view['set_public_mode'](view['directory'], False)
        raise
    else:
        if view['public_mode'].get():
            view['web'].invoke(choice)
        if token.exists() or view['public_mode'].get():
            raise RuntimeError('Public mode was not revoked')


def address_prefix(image):
    # The leading text of the address bar excludes the site settings button,
    # extensions and load progress. A title or spinner can change in flight.
    return image.crop((344, 262, 418, 278)).tobytes()


def daily_document(image, name, address):
    return address_prefix(image) == address and daily_body(image, name)


def daily_body(image, name):
    # A new address can arrive while the old page is still on screen.
    # Inspect captures for challenges and login overlays as well.
    if name in ('news', 'go'):
        return visible(image) == name
    body = image.crop((227, 296, 643, 510))
    counts = {rgb: n for n, rgb in body.getcolors(body.width * body.height)}

    def count(rgb):
        return counts.get(tuple(bytes.fromhex(rgb)), 0)

    if name == 'mdn':
        return count('ecf4fe') > 10000 and count('000000') > 1000
    if name == 'git':
        return count('f6f8fa') > 15000 and count('000000') > 7000
    if name == 'movie':
        return count('f0f3f5') > 10000 and count('545652') > 3500
    if name == 'shop':
        # The white home page has a red logo and a bordered search box.
        # A campaign can replace both with a large red banner.
        if count('ffffff') > 40000 and count('e2211c') > 850 and count('ff0f23') > 140:
            return True
        return sum(n for (r, g, b), n in counts.items() if r > 90 and g * 3 < r and b * 3 < r) > 12000
    raise ValueError(name)


EXTRA_PAGES = {
    'python': 'https://docs.python.org/3/',
    'rust': 'https://www.rust-lang.org/',
    'mdn': 'https://developer.mozilla.org/zh-CN/docs/Web',
    'git': 'https://github.com/python/cpython',
    'movie': 'https://movie.douban.com/',
}


def dozen_document(image, name, address=None):
    if address is not None and address_prefix(image) != address:
        return False
    if name in PAGES:
        return visible(image) == name
    if name in ('python', 'rust'):
        return public_page(image, name)
    return daily_body(image, name)


def extra_documents(send, ready, addresses):
    # Keep all twelve sites alive. Exercise more renderers without relying
    # on the load times or the layouts of four more third-party sites.
    colors = ('red', 'lime', 'blue', 'teal')
    rgb = ((255, 0, 0), (0, 255, 0), (0, 0, 255), (0, 128, 128))

    def page(i):
        return lambda im: all(im.getpixel((x, y)) == rgb[i]
                              for x in (240, 360, 540, 610) for y in (325, 406, 497))

    for i, color in enumerate(colors):
        send(CTRL, ord('t'))
        yield from ready(new_tab_surface, 65, 'blank-' + color)
        yield 1
        yield from navigate_html(send, '<body%20bgcolor=' + color + '>')
        yield from ready(page(i), 65, 'full-' + color)
        yield 2
    send(CTRL, ord('1'))
    yield from ready(lambda im: dozen_document(im, 'news', addresses['news']), 55, 'full-news')
    yield 1
    send(CTRL, ord('9'))
    yield from ready(page(3), 55, 'full-last')
    for i in (2, 1, 0):
        yield 1
        send(CTRL, ord('w'))
        yield from ready(page(i), 55, 'back-' + colors[i])
    yield 1
    send(CTRL, ord('w'))
    yield from ready(lambda im: dozen_document(im, 'movie', addresses['movie']), 55, 'back-movie')
    yield 1


def dozen_tabs(frame, send, ready, output, addresses, extra=False):
    """Switch beyond the range of Ctrl+1 through Ctrl+8, then unwind the tabs."""
    for name, url in EXTRA_PAGES.items():
        send(CTRL, ord('t'))
        yield from ready(new_tab_surface, 65, 'blank-' + name)
        yield 1
        url = ''.join('%%%02x' % ord(c) if c.isupper() else c for c in url)
        yield from navigate(send, url)
        yield from ready(lambda im: dozen_document(im, name), 120, 'first-' + name)
        yield 8
        if not dozen_document(frame(), name):
            raise RuntimeError('Lost ' + name)
        addresses[name] = address_prefix(frame())
        frame().save(output / ('steady-' + name + '.png'))
    tabs = list(addresses)
    if len(set(addresses.values())) != 12:
        raise RuntimeError('Expected twelve distinct addresses')
    if extra:
        yield from extra_documents(send, ready, addresses)

    def select(operation, keys, name):
        if dozen_document(frame(), name, addresses[name]):
            raise RuntimeError('Unexpected source for ' + name)
        start = time.monotonic()
        send(*keys)
        while not dozen_document(frame(), name, addresses[name]):
            if time.monotonic() - start > 55:
                raise TimeoutError((operation, name))
            yield .05
        elapsed = (time.monotonic() - start) * 1000
        yield .75
        if not dozen_document(frame(), name, addresses[name]):
            raise RuntimeError('Lost page after ' + operation + ' ' + name)
        frame().save(output / (operation + '-' + name + '.png'))
        print(operation, name, '%.3f' % elapsed, file=timings, sep='\t', flush=True)

    with (output / 'dozen.tsv').open('x', encoding='ascii') as timings:
        for name in tabs:
            yield from select('next', (CTRL, 0xff09), name)
        for name in reversed(tabs[:-1]):
            yield from select('prev', (CTRL, 0xffe1, 0xff09), name)
        yield from select('prev', (CTRL, 0xffe1, 0xff09), tabs[-1])
        yield from select('first-tab', (CTRL, ord('1')), tabs[0])
        # Ctrl+9 must select the last tab, even when it isn't tab nine.
        yield from select('last-tab', (CTRL, ord('9')), tabs[-1])
        for name in reversed(tabs[:-1]):
            yield from select('close-to', (CTRL, ord('w')), name)


def daily_pages(view, frame, send, ready, output):
    """Sample real pages. Only a manual check can judge sign-in and challenge screens."""
    sites = [('mdn', EXTRA_PAGES['mdn'], 40),
             ('git', EXTRA_PAGES['git'], 70),
             ('go', 'https://go.dev/doc/', 55),
             ('movie', EXTRA_PAGES['movie'], 65),
             ('shop', 'https://www.jd.com/', 105)]

    addresses = {'news': address_prefix(frame())}
    with (output / 'pages.tsv').open('x', encoding='ascii') as log, \
            (output / 'returns.tsv').open('x', encoding='ascii') as returns:
        for i, (name, url, limit) in enumerate(sites, 2):
            send(CTRL, ord('t'))
            yield from ready(new_tab_surface, 65, 'new-' + name)
            yield 1
            # Avoid synthetic Shift events for capitals over VNC.
            url = ''.join('%%%02x' % ord(c) if c.isupper() else c for c in url)
            yield from navigate(send, url)
            start = time.monotonic()
            for offset in (15, limit - 10, limit):
                yield max(.1, start + offset - time.monotonic())
                frame().save(output / ('%s-%d.png' % (name, offset)))
            sample = frame()
            addresses[name] = address_prefix(sample)
            if len(set(addresses.values())) != len(addresses):
                raise RuntimeError('Did not reach a distinct address for ' + name)
            if not daily_document(sample, name, addresses[name]):
                raise RuntimeError('No matching document for ' + name)
            start = time.monotonic()
            send(CTRL, ord('1'))
            yield from ready(lambda im: daily_document(im, 'news', addresses['news']),
                             45, 'news-' + name)
            print(name, i, round((time.monotonic() - start) * 1000), sep='\t', file=log, flush=True)
            yield 1
            start = time.monotonic()
            send(CTRL, ord(str(i)))
            yield from ready(lambda im: daily_document(im, name, addresses[name]), 45, name + '-return')
            print('return', name, round((time.monotonic() - start) * 1000),
                  sep='\t', file=returns, flush=True)
            yield 1
        for name, _, _ in reversed(sites):
            # Never close another tab on a timer. A busy page can take longer
            # to close than the next capture interval.
            yield from ready(lambda im: daily_document(im, name, addresses[name]), 45, name + '-end')
            if name != sites[-1][0]:
                print('close-to', name, round((time.monotonic() - start) * 1000),
                      sep='\t', file=returns, flush=True)
            yield 1
            start = time.monotonic()
            send(CTRL, ord('w'))
        yield from ready(lambda im: daily_document(im, 'news', addresses['news']), 45, 'back-to-news')
        print('close-to', 'news', round((time.monotonic() - start) * 1000),
              sep='\t', file=returns, flush=True)


def public_tabs(view, frame, send, ready, output):
    pages = [('python', EXTRA_PAGES['python']), ('rust', EXTRA_PAGES['rust']),
             ('baidu', 'https://www.baidu.com/s?wd=chromium'), ('bing', 'https://www.bing.com/search?q=linux'),
             ('bilibili', 'https://www.bilibili.com/')]
    tabs = ['news']
    for name, url in pages:
        send(CTRL, ord('t'))
        yield 1
        yield from ready(new_tab_surface, 55, 'tab-' + name)
        yield from navigate(send, url)
        if name == 'bilibili':
            yield from ready(close_icon, 150, 'before-dismiss')
            point = pointer_at(view, 578, 331)
            view['mouse'](point, True)
            yield .25
            view['mouse'](point, False)
            yield .25
            view['pointer'](pointer_at(view, 635, 259), immediate=True)
        yield from ready(lambda image: public_page(image, name), 120, 'body-' + name)
        yield 5
        tabs.append(name)
    with (output / 'public-tabs.tsv').open('x', encoding='ascii') as log:
        for i in range(10):
            for j, name in enumerate(tabs):
                if not public_page(frame(), tabs[j - 1]):
                    raise RuntimeError('Lost preceding tab ' + tabs[j - 1])
                start = time.monotonic()
                send(CTRL, ord(str(j + 1)))
                while not public_page(frame(), name):
                    if time.monotonic() - start > 45:
                        raise TimeoutError('Switch to ' + name)
                    yield .05
                elapsed = (time.monotonic() - start) * 1000
                print(i, name, '%.3f' % elapsed, sep='\t', file=log, flush=True)
                if i in (0, 9):
                    frame().save(output / ('public-%d-%s.png' % (i, name)))
                yield .5
    for name in reversed(tabs[:-1]):
        send(CTRL, ord('w'))
        yield from ready(lambda image: public_page(image, name), 55, 'returned-' + name)
        yield 1


def read_articles(view, frame, send, ready, output):
    """Verify focused wheel input, per-tab scroll position and real Find matches."""
    def news(image):
        return visible(image) == 'news'

    def thumb(image):
        # Ignore the arrows. Reject a missing or incomplete thumb.
        ys = [y for y in range(308, 518) if image.getpixel((660, y)) == (192, 192, 192)]
        return ys[0] if len(ys) >= 24 and ys[-1] - ys[0] + 1 == len(ys) else -1

    def articles(image):
        return image.crop((244, 340, 640, 500)).tobytes()

    def blog(image):
        return visible(image) == 'blog'

    def wheel(delta):
        point = pointer_at(view, 236, 404)
        point.delta, point.state = delta, 0
        view['scroll'](point)

    def match(image):
        # Blink paints the active match orange and other matches yellow.
        # Inspect only the left column of the actual page, below the toolbar.
        body = image.crop((248, 333, 410, 524))
        if body.tobytes().count(b'\xff\x96\x32') < 90:
            return -1
        for y in range(body.height):
            if any(body.getpixel((x, y)) == (255, 150, 50) for x in range(body.width)):
                return y
        return -1

    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 45, 'reading-tab')
    yield from navigate(send, PAGES['blog'][0])
    yield from ready(blog, 105, 'reading-blog')
    yield 4
    send(CTRL, ord('1'))
    yield from ready(lambda im: news(im) and thumb(im) == 308, 45, 'reading-top')
    yield 1
    top = articles(frame())
    with (output / 'reading.tsv').open('x', encoding='ascii') as log:
        for i in range(6):
            if i % 2:
                # Replay the Windows Tk sequence for Shift+A, releasing
                # Shift first. A stale key suppresses the next wheel turn.
                for code, sym, down in [(16, 0xffe1, True), (65, ord('A'), True),
                                        (16, 0xffe1, False), (65, ord('a'), False)]:
                    view['key'](SimpleNamespace(keycode=code, keysym_num=sym), down)
                yield .6
            wheel(-120)
            yield from ready(lambda im: thumb(im) >= 319 and articles(im) != top, 20, 'down-%d' % i)
            yield 1
            before = thumb(frame())
            body = articles(frame())
            if before < 319 or before > 344 or body == top or body.count(b'\xf6\xf6\xef') < 15000:
                raise RuntimeError('Missing news text after paging')
            send(CTRL, ord('2'))
            yield from ready(blog, 30, 'blog-%d' % i)
            send(CTRL, ord('1'))
            yield from ready(lambda im: thumb(im) == before and articles(im) == body,
                             30, 'restored-%d' % i)
            yield .6
            if articles(frame()) != body or thumb(frame()) != before:
                raise RuntimeError('Lost scroll position after first frame')
            wheel(120)
            yield from ready(lambda im: news(im) and thumb(im) == 308 and articles(im) == top,
                             30, 'top-%d' % i)
            print(i, before, thumb(frame()), sep='\t', file=log, flush=True)
            yield .5

    if match(frame()) != -1:
        raise RuntimeError('Find already active')
    send(CTRL, ord('f'))
    yield 1.5
    for ch in 'points':
        send(ord(ch))
        yield .35
    yield from ready(lambda im: match(im) >= 0, 20, 'match')
    yield .8
    first = match(frame())
    if first < 0:
        raise RuntimeError('Find lost its first match')
    send(0xff0d)
    yield from ready(lambda im: match(im) >= 0 and abs(match(im) - first) > 15, 20, 'next-match')
    yield .8
    send(0xffe1, 0xff0d)
    yield from ready(lambda im: match(im) == first, 20, 'previous-match')
    send(0xff1b)
    yield from ready(lambda im: news(im) and match(im) == -1, 20, 'find-closed')
    send(CTRL, ord('w'))
    yield from ready(blog, 45, 'reading-done')


def recover_tab(view, frame, send, ready, output):
    """Refuse a real page, allow just that hostname and retry in the same tab."""
    from tkinter import messagebox, simpledialog

    session = view['directory']
    host = 'docs.python.org'
    grants = session / 'allowed-sites.txt'
    marker = session / 'public-https.enabled'
    if grants.exists() or marker.exists():
        raise RuntimeError('Expected an unmodified site list')
    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 40, 'new-doc')
    yield 1
    yield from navigate(send, 'https://' + host + '/3/')

    def blocked(image):
        # The folded-file error icon and heading must both be visible.
        icon = image.crop((248, 344, 280, 385))
        title = image.crop((246, 400, 600, 429))
        return (icon.tobytes().count(b'\x53\x53\x53') > 200 and
                title.tobytes().count(b'\x20\x21\x24') > 120 and
                host in dict(view['recent_refusals'](session)))

    yield from ready(blocked, 80, 'denied')
    for approved in (False, True):
        with mock.patch.object(simpledialog, 'askstring', return_value=host), \
                mock.patch.object(messagebox, 'askokcancel', return_value=approved) as prompt, \
                mock.patch.object(messagebox, 'showinfo') as info:
            view['web'].invoke('临时放行站点…')
            prompt.assert_called_once()
            if grants.exists() != approved or info.called != approved:
                raise RuntimeError('Incorrect temporary grant')
    if grants.read_bytes() != (host + '\n').encode('ascii') or marker.exists():
        raise RuntimeError('Unexpected hosts allowed')
    send(CTRL, ord('r'))
    yield from ready(lambda im: public_page(im, 'python'), 105, 'recovered')
    if b'CONNECT_OPEN docs.python.org' not in (session / 'connections.log').read_bytes().splitlines():
        raise RuntimeError('No connection to the recovered tab')

    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 40, 'new-blog')
    yield 1
    yield from navigate(send, PAGES['blog'][0])
    yield from ready(lambda im: visible(im) == 'blog', 105, 'blog')
    yield 3
    # With just two tabs or an immediate reversal, ignoring Shift can pass.
    # Always complete a full cycle of three distinct documents each way.
    with (output / 'tab-cycle.tsv').open('x', encoding='ascii') as log:
        for i in range(12):
            backwards = i % 2
            keys = (CTRL, 0xffe1, 0xff09) if backwards else (CTRL, 0xff09)
            for target in (('python', 'news', 'blog') if backwards else ('news', 'python', 'blog')):
                def matches(image):
                    return public_page(image, 'python') if target == 'python' else visible(image) == target

                if matches(frame()):
                    raise RuntimeError('Unexpected source page: ' + target)
                start = time.monotonic()
                send(*keys)
                while not matches(frame()):
                    if time.monotonic() - start >= 40:
                        raise TimeoutError(('Ctrl+Tab', i, target))
                    yield .05
                elapsed = (time.monotonic() - start) * 1000
                print(i, target, '%.3f' % elapsed, sep='\t', file=log, flush=True)
                if i < 2:
                    frame().save(output / ('cycle-%d-%s.png' % (i, target)))
                yield .25
    send(CTRL, ord('w'))
    yield from ready(lambda im: public_page(im, 'python'), 45, 'returned-doc')
    send(CTRL, ord('w'))
    yield from ready(lambda im: visible(im) == 'news', 45, 'returned-news')


def restore_history(view, frame, send, ready, output):
    # Require both the URL and the body when moving through history.
    # A new title on top of the previous document is not a completed move.
    addresses = {'news': address_prefix(frame())}

    def page(name, label):
        def matches(im):
            return dozen_document(im, name, addresses.get(name))
        yield from ready(matches, 100, label)
        yield 3
        image = frame()
        if not matches(image):
            raise RuntimeError('Page lost after ' + label)
        if name not in addresses:
            prefix = address_prefix(image)
            if prefix in addresses.values():
                raise RuntimeError('Duplicate address on ' + name)
            addresses[name] = prefix
        image.save(output / (label + '-settled.png'))

    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 40, 'history-tab')
    pages = ('blog', 'go', 'wiki', 'w3')
    for name in pages:
        yield from navigate(send, PAGES[name][0])
        yield from page(name, 'visit-' + name)

    # First restore the last entry, then close in the middle of the list.
    # Both the back and forward histories must survive the second restore.
    for index in range(2):
        if index:
            send(CTRL, 0xffe1, ord('T'))
            yield from page(pages[-1], 'restored')
        for name in reversed(pages[:-1]):
            send(0xffe9, 0xff51)
            yield from page(name, 'back-%d-%s' % (index, name))
        for name in pages[1:]:
            send(0xffe9, 0xff53)
            yield from page(name, 'forward-%d-%s' % (index, name))
            if index and name == 'go':
                send(CTRL, ord('w'))
                yield from page('news', 'closed-middle')
                send(CTRL, 0xffe1, ord('T'))
                yield from page(name, 'restored-middle')
                send(0xffe9, 0xff51)
                yield from page('blog', 'back-middle')
                send(0xffe9, 0xff53)
                yield from page('go', 'forward-middle')
        send(CTRL, ord('w'))
        yield from page('news', 'closed-history-%d' % index)


def click_page(view):
    point = pointer_at(view, 367, 418)
    view['mouse'](point, True)
    yield .25
    view['mouse'](point, False)


def new_tab_surface(image):
    # Look for the focused address bar and the new page's white background.
    # Leave a gap for the pointer after the user clicks the game board.
    return (image.size == (800, 600)
            and image.crop((355, 253, 530, 254)).getextrema() == ((11, 11), (87, 87), (208, 208))
            and image.crop((270, 360, 410, 395)).getextrema() == ((255, 255),) * 3
            and image.crop((465, 360, 575, 395)).getextrema() == ((255, 255),) * 3)


def ten_tabs(send, ready):
    """Cross the memory saver threshold twice without relying on a live site."""
    colors = ('red', 'lime', 'blue')
    rgb = ((255, 0, 0), (0, 255, 0), (0, 0, 255))

    def page(index):
        return lambda image: all(image.getpixel((x, y)) == rgb[index % 3]
                                 for x in (240, 360, 540, 610) for y in (325, 406, 497))

    def add(i, name):
        if i:
            send(CTRL, ord('t'))
            yield from ready(new_tab_surface, 55, 'blank-' + name)
            yield 1
        yield from navigate_html(send, '<body%20bgcolor=' + colors[i % 3] + '>')
        yield from ready(page(i), 55, name)
        yield 1

    for i in range(10):
        yield from add(i, 'document-%d' % (i + 1))
    send(CTRL, ord('w'))
    yield from ready(page(8), 30, 'first-return')
    yield 2
    yield from add(9, 'tenth-again')
    for i in reversed(range(9)):
        send(CTRL, ord('w'))
        yield from ready(page(i), 35, 'returned-%d' % (i + 1))
        yield .5
    send(CTRL, ord('w'))
    yield 45


def new_tabs(frame, send, ready, output):
    """Time the new tab separately from paint after Enter. No address refocus."""
    def solid(rgb):
        return all(frame().getpixel((x, y)) == rgb
                   for x in (240, 360, 540, 610) for y in (325, 406, 497))

    def until(check, name):
        start = time.monotonic()
        while not check():
            if time.monotonic() - start > 55:
                raise TimeoutError(name)
            yield .05
        return time.monotonic()

    original = (0, 128, 128)
    yield from navigate_html(send, '<body%20bgcolor=teal>')
    yield from ready(lambda image: solid(original), 60, 'original')
    with (output / 'new-tabs.tsv').open('x', encoding='ascii') as log:
        for i in range(8):
            if not solid(original):
                raise RuntimeError('Lost the original tab')
            start = time.monotonic()
            send(CTRL, ord('t'))
            opened = yield from until(lambda: new_tab_surface(frame()), 'New tab')
            frame().save(output / ('new-%d.png' % i))
            if i in (0, 7):
                # Let the local page settle. The next navigation must still
                # work without Ctrl+L, even after WebUI initialization.
                yield 32
                frame().save(output / ('settled-%d.png' % i))
            color, rgb = ('lime', (0, 255, 0)) if i % 2 else ('blue', (0, 0, 255))
            yield from type_address(send, 'data:text/html,<body%20bgcolor=' + color + '>')
            submit = time.monotonic()
            painted = yield from until(lambda: solid(rgb), 'New document')
            frame().save(output / ('body-%d.png' % i))
            close = time.monotonic()
            send(CTRL, ord('w'))
            returned = yield from until(lambda: solid(original), 'Previous document')
            print(i, opened - start, painted - submit, returned - close,
                  sep='\t', file=log, flush=True)
            frame().save(output / ('back-%d.png' % i))
            yield .8
    send(CTRL, ord('w'))
    yield 45


def recover_viewer(view, frame, send, ready, output):
    """Lose a real Tk display image during a switch and a DOM change."""
    win, canvas = view['win'], view['canvas']
    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 50, 'blank')
    yield 1
    yield from navigate_html(send, CLICK_PAGE)

    def displayed(image, colour):
        # Confirm the actual photo attached to the canvas as well as the
        # unscaled RFB frame. Disabled or dropped paints must fail here.
        if image.getpixel((458, 397)) != colour or view['rebuild_photo']:
            return False
        photo = str(view['photo'])
        if canvas.itemcget('screen', 'image') != photo:
            return False
        left, top, _, _, _, _ = view['transform']
        pt = pointer_at(view, 458, 397)
        return win.tk.call(photo, 'get', pt.x - left, pt.y - top) == colour

    teal, lime = (0, 128, 128), (0, 255, 0)
    yield from ready(lambda im: displayed(im, teal), 55, 'teal')
    for i in range(3):
        old = view['photo']
        win.tk.call('image', 'delete', str(old))
        if i == 0:
            yield from click_page(view)
            target = lambda im: displayed(im, lime)
        elif i == 1:
            send(CTRL, ord('1'))
            target = lambda im: visible(im) == 'news'
        else:
            send(CTRL, ord('9'))
            target = lambda im: displayed(im, lime)
        yield from ready(lambda im: view['photo'] is not old and target(im), 50, 'recovered-%d' % i)
        if len(canvas.find_withtag('screen')) != 1 or view['rebuild_photo']:
            raise RuntimeError('Stale display after replacement')
        yield .5
    send(CTRL, ord('r'))
    yield from ready(lambda im: displayed(im, teal), 50, 'reloaded')
    send(CTRL, ord('w'))
    yield from ready(lambda im: visible(im) == 'news', 50, 'returned')


def reload_tabs(view, frame, send, ready, output):
    with (output / 'reload.tsv').open('x', encoding='ascii') as timings:
        for i in range(12):
            yield from reload_tab(view, frame, send, ready, 'news', i, timings)


def reload_tab(view, frame, send, ready, original, i, timings):
    # A reload of an unmodified page could look identical even if ignored.
    # Change the DOM first, then require the original colour to return.
    def teal(image):
        return image.crop((410, 350, 585, 440)).getextrema() == ((0, 0), (128, 128), (128, 128))

    def lime(image):
        return image.crop((410, 350, 585, 440)).getextrema() == ((0, 0), (255, 255), (0, 0))

    if visible(frame()) != original:
        raise RuntimeError('Lost the original tab')
    start = time.monotonic()
    send(CTRL, ord('t'))
    yield from ready(new_tab_surface, 40, 'new-%d' % i)
    opened = time.monotonic() - start
    yield 1
    yield from navigate_html(send, CLICK_PAGE)
    yield from ready(teal, 45, 'loaded-%d' % i)
    yield 1
    yield from click_page(view)
    yield from ready(lime, 20, 'changed-%d' % i)
    start = time.monotonic()
    send(CTRL, ord('r'))
    yield from ready(teal, 45, 'reloaded-%d' % i)
    refreshed = time.monotonic() - start
    start = time.monotonic()
    send(CTRL, ord('w'))
    yield from ready(lambda im: visible(im) == original, 40, 'closed-%d' % i)
    closed = time.monotonic() - start
    print(i, opened, refreshed, closed, sep='\t', file=timings, flush=True)
    yield 1


def tab_previews(view, send, ready):
    # Use saturated solid colours large enough to distinguish a page from its
    # favicon.
    def matches(image, target, minimum):
        area = image.crop((225, 293, 649, 512))
        return sum(n for n, rgb in area.getcolors(area.width * area.height)
                   if all(abs(c - t) < 10 for c, t in zip(rgb, target))) >= minimum

    teal, lime, red = (0, 128, 128), (0, 255, 0), (255, 0, 0)
    yield from navigate_html(send, CLICK_PAGE)
    for i, color in enumerate((teal, lime, red)):
        if i == 1:
            yield from click_page(view)
        elif i == 2:
            yield from navigate_html(send, '<body%20bgcolor=red>')
        yield from ready(lambda im: matches(im, color, 80000), 45, 'page-%d' % i)
        yield 4
        send(CTRL, ord('2' if i else 't'))
        yield from ready(new_tab_surface, 40, 'foreground-%d' % i)
        yield 2
        view['pointer'](pointer_at(view, 305, 227))
        yield from ready(lambda im: matches(im, color, 5500), 30, 'preview-%d' % i)
        yield 2
        view['pointer'](pointer_at(view, 569, 439))
        yield from ready(new_tab_surface, 20, 'dismissed-%d' % i)
        send(CTRL, ord('1'))
        yield from ready(lambda im: matches(im, color, 80000), 40, 'returned-%d' % i)
    send(CTRL, ord('w'))
    yield from ready(new_tab_surface, 40, 'last-tab')
    send(CTRL, ord('w'))
    yield 45


def transient_windows(view, frame, send, ready, output):
    # Coordinates from the 800x600 GTOS Chromium window. Probe the actual
    # desktop pointer rather than inferring clicks from queued events.
    def point(px, py):
        return pointer_at(view, px, py)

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
        yield from ready(lambda im: menu(im) and not new_tab_surface(im), 15, 'menu-' + how)
        send(0xff1b)
        yield from ready(lambda im: news(im) and not menu(im), 15, 'dismissed-' + how)
        yield 1
    for key in ('n', 't'):
        send(CTRL, ord(key))
        yield from ready(new_tab_surface, 40, 'new-' + key)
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
    yield from ready(new_tab_surface, 40, 'popup-tab')
    yield from navigate(send, url)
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


def board_bounds(image):
    # The score boxes have the same colour as the board. Require wide bands
    # and check for a complete square before reading all sixteen cells.
    edge = bytes.fromhex('bbada0')
    bands = []
    for y in range(294, 532):
        line = image.crop((224, y, 651, y + 1)).tobytes()
        left = line.find(edge * 104)
        if left < 0 or left % 3:
            continue
        right = left + 312
        while line[right:right + 3] == edge:
            right += 3
        bands.append((224 + left // 3, 224 + right // 3, y))
    if bands:
        return min(x for x, _, _ in bands), bands[0][2], max(x for _, x, _ in bands), bands[-1][2] + 1


def read_tiles(image):
    bounds = board_bounds(image)
    if not bounds:
        return None
    x, y, right, bottom = bounds
    w, h = right - x, bottom - y
    if abs(w - h) > 5:
        return None
    palette = {(204, 192, 180): 0, (238, 228, 218): 2, (237, 224, 200): 4, (242, 177, 121): 8}
    # Sample away from the printed numbers.
    values = tuple(palette.get(image.getpixel((x + w * (4 * c + 1) // 16,
                                               y + h * (4 * r + 1) // 16)))
                   for r in range(4) for c in range(4))
    return None if None in values else values


def first_move(tiles, right):
    # Only the initial two tiles are present. Check the direction, the
    # preserved total and any merge independently of the random new tile.
    expected = [0] * 16
    for i in range(0, 16, 4):
        row = [value for value in tiles[i:i + 4] if value]
        if len(row) == 2 and row[0] == row[1]:
            row = [sum(row)]
        start = i + (4 - len(row) if right else 0)
        expected[start:start + len(row)] = row
    return tuple(expected)


def game_and_video(view, frame, send, ready, output):
    def visit(url, label):
        send(CTRL, ord('t'))
        yield 2
        yield from ready(new_tab_surface, 60, label + '-tab')
        yield from navigate(send, url)

    def news(image):
        return visible(image) == 'news'

    yield from visit('https://www.mathsisfun.com/games/a/2048/index.html', 'game')
    yield from ready(board_bounds, 180, 'game')
    for _ in range(7):
        send(CTRL, ord('-'))
        yield .6

    def fresh(image):
        tiles = read_tiles(image)
        return tiles and tiles.count(0) == 14 and set(tiles) <= {0, 2, 4}

    yield from ready(fresh, 100, 'board-before')
    before = read_tiles(frame())
    right = first_move(before, True) != before
    expected = first_move(before, right)
    x, y, end, _ = board_bounds(frame())
    click = pointer_at(view, (x + end) // 2, y + 5)
    view['mouse'](click, True)
    yield .25
    view['mouse'](click, False)
    yield .6
    if read_tiles(frame()) != before:
        raise RuntimeError('Board changed before the arrow')
    send(0xff53 if right else 0xff51)

    def moved(image):
        tiles = read_tiles(image)
        if not tiles or tiles == before:
            return False
        extra = [(a, b) for a, b in zip(expected, tiles) if a != b]
        return extra in ([(0, 2)], [(0, 4)])

    yield from ready(moved, 50, 'board-after')
    yield 1
    if not moved(frame()):
        raise RuntimeError('Board did not settle')
    print('Arrow', 'right' if right else 'left', before, read_tiles(frame()), flush=True)
    send(CTRL, ord('w'))
    yield from ready(news, 40, 'back-after-game')
    yield 1

    yield from visit('https://media.w3.org/2010/05/sintel/trailer.webm', 'film')
    # Keep the timing of gtos_web_media_replay.py, including the tab switch.
    start = time.monotonic()
    for sec in (10, 20, 25, 30, 35, 40, 45, 50, 60, 75, 90, 95, 100, 105, 110, 120,
                130, 140, 150, 160, 170, 180):
        yield max(.05, start + sec - time.monotonic())
        frame().save(output / ('webm-%d.png' % sec))
        if sec == 25:
            send(0x20)
        if sec == 90:
            send(CTRL, ord('1'))
            yield from ready(news, 30, 'back-during-video')
            send(CTRL, ord('2'))
            yield 2
            frame().save(output / 'webm-return.png')
    send(CTRL, ord('w'))
    yield from ready(news, 55, 'back-after-video')


def check_connections(debug, relay):
    hits = [line for line in debug if line.startswith(b'CONTENT TCP LIMIT HITS ')]
    if hits != [b'CONTENT TCP LIMIT HITS 00000000'] or b'CONNECT_LIMIT' in relay:
        raise RuntimeError('Missing TCP counters or exhausted guest/relay connection slots')
    if not any(line.startswith(b'CONNECT_OPEN ') for line in relay):
        raise RuntimeError('Missing relay traffic')


def run(output, mode):
    import tkinter
    from tkinter import messagebox

    rounds = {None: ROUNDS, '--soak': SOAK_ROUNDS, '--mixed': SOAK_ROUNDS}.get(mode, 0)
    output.mkdir()
    loop = tkinter.Tk.mainloop
    failures = []
    sessions = []

    def mainloop(window):
        # viewer.py enters the Tk loop directly at module scope. Drive its real
        # keyboard and RFB display without taking focus on the host desktop.
        view = sys._getframe(1).f_globals
        window.withdraw()
        # A live RFB receiver can outlast a broken Tk callback. Only sample
        # frames after they reached the canvas, and fail on callback errors.
        paint = view['paint']
        view['painted_frame'] = None

        def record_paint(image, room):
            paint(image, room)
            view['painted_frame'] = image

        def callback_error(kind, value, trace):
            failures.append(value.with_traceback(trace))

        view['paint'] = record_paint
        window.report_callback_exception = callback_error
        directory = view['directory']
        sessions.append(directory)
        (output / 'session.txt').write_text(str(directory), encoding='utf-8')
        print('Session', directory, flush=True)
        steps = exercise(view, output, mode, rounds)
        deadline = time.monotonic() + 1100 + max(0, rounds - ROUNDS) * len(PAGES) * 2

        def tick():
            try:
                if failures:
                    view['close']()
                    return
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
                    if view['painted_frame'] is not None:
                        view['painted_frame'].save(output / 'error.png')
                    if view['latest']:
                        view['latest'][1].save(output / 'received.png')
                finally:
                    view['close']()

        window.after(1000, tick)
        try:
            loop(window)
        finally:
            steps.close()
            view['paint'] = paint
            view.pop('painted_frame', None)

    def on_error(*args, **kwargs):
        failures.append(RuntimeError(str(args)))

    with mock.patch.object(tkinter.Tk, 'mainloop', mainloop), \
            mock.patch.object(messagebox, 'showerror', on_error), \
            mock.patch.object(sys, 'argv', ['tools/launcher.py', 'show']):
        runpy.run_path('tools/launcher.py', run_name='__main__')
    if failures:
        raise failures[0]
    directory, = sessions
    check_session(directory, output, rounds)
    if mode in ('--mixed', '--public-tabs', '--recover', '--history', '--repaint',
                '--reading', '--daily', '--dozen', '--sixteen'):
        debug = (directory / 'debugcon.log').read_bytes().splitlines()
        relay = (directory / 'connections.log').read_bytes().splitlines()
        check_connections(debug, relay)
    if mode == '--media':
        print('Game input and cleanup passed. Check the video with gtos_web_media_replay.py')
    elif mode == '--repaint':
        print('Three Tk image replacements, click, tab switching, reload and cleanup passed')
    elif mode == '--display':
        print('80 rendered switches, six input bursts and cleanup passed')
    elif mode == '--new-tabs':
        print('Eight new tabs, focused address input, painted pages and cleanup passed')
    elif mode == '--ten-tabs':
        print('Ten painted documents, a second tenth tab and all returns passed')
    elif mode == '--reload':
        print('Repeated open, click, reload, close and cleanup passed')
    elif mode == '--pixels':
        print('Nine PNG draws across the shared memory boundary and cleanup passed')
    elif mode == '--public-tabs':
        print('Six public tabs, modal dismissal, 60 switches and cleanup passed')
    elif mode == '--recover':
        print('Site refusal, per-host retry, 36 forward/reverse tab switches and cleanup passed')
    elif mode == '--history':
        print('Back, forward, tab restore with history and cleanup passed')
    elif mode == '--reading':
        print('Wheel paging, tab position, Find and cleanup passed')
    elif mode == '--daily':
        print('Returned to news and cleaned up. Inspect each site screenshot for loading errors.')
    elif mode == '--dozen':
        print('Twelve sites, 26 tab switches, closing back to news and cleanup passed')
    elif mode == '--sixteen':
        print('Twelve sites plus four documents, switching, closing and cleanup passed')
    elif mode == '--mixed':
        events = (output / 'reload.tsv').read_text(encoding='ascii').splitlines()
        if [int(line.split()[0]) for line in events] != list(range(50, rounds + 1, 50)):
            raise RuntimeError('Missing open/reload/close sequence')
        print('Seven sites, %d switches, %d reload cycles and cleanup passed' %
              (len(PAGES) * rounds, len(events)))
    elif mode == '--previews':
        print('Initial preview, live refresh, navigation and cleanup passed')
    elif mode == '--windows':
        print('Toolbar, menus, new tabs and browser cleanup passed')
    else:
        print('Seven sites, %d switches, guards and browser cleanup passed' % (len(PAGES) * rounds))


if __name__ == '__main__':
    mode = sys.argv[2] if len(sys.argv) == 3 else None
    if len(sys.argv) not in (2, 3) or mode not in (
            None, '--windows', '--previews', '--soak', '--mixed', '--media', '--reload', '--history',
            '--pixels', '--public-tabs', '--recover', '--display', '--reading', '--daily', '--new-tabs',
            '--ten-tabs', '--dozen', '--sixteen', '--repaint'):
        raise SystemExit('Usage from the unpacked package: gtos_web_tabs_live.py FRESH_OUTPUT '
                         '[--windows | --previews | --soak | --mixed | --media | --reload | --history | '
                         '--pixels | --public-tabs | --recover | --display | --reading | --daily | --new-tabs | '
                         '--ten-tabs | --dozen | --sixteen | --repaint]')
    run(Path(sys.argv[1]).resolve(), mode)
