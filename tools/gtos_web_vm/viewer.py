import json
import struct
import subprocess
import threading
import traceback
import tkinter as tk
from PIL import Image, ImageTk

import time
from tkinter import messagebox, simpledialog
from extra_sites import allow_for_session, needs_host_dns, public_name, recent_refusals, set_public_mode
from web_session import DisplayWriter, HEARTBEAT_SECONDS, HoverMotion, WheelPaging, warning_minutes

started = time.monotonic()
display_socket = stage + '/vm/screen.sock'
bridge_code = """
import os, socket, sys, threading, time
with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
    for attempt in range(200):
        try:
            sock.connect(sys.argv[1])
            break
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.25)
    else:
        raise RuntimeError('GTOS display socket did not appear')
    def input_loop():
        try:
            while True:
                data = os.read(0, 65536)
                if not data:
                    sock.shutdown(socket.SHUT_RDWR)
                    break
                sock.sendall(data)
        except OSError:
            pass
    threading.Thread(target=input_loop, daemon=True).start()
    while True:
        data = sock.recv(65536)
        if not data:
            break
        rest = memoryview(data)
        while rest:
            rest = rest[os.write(1, rest):]
"""
bridge = subprocess.Popen(
    [wsl, '-d', dist, '--exec',
     '/usr/bin/python3', '-I', '-B', '-u', '-c', bridge_code, display_socket],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    stderr=(directory / 'viewer-bridge.log').open('wb'),
    creationflags=subprocess.CREATE_NO_WINDOW)

latest = None
failure = None
seq = 0
transform = None
displayed = None
photo = None
pixel_block = None
memory_wait = False
receiver_wait = False
rebuild_photo = False
previous_size = None
buttons = 0
sent_pointer = None
held_keys = {}
win = tk.Tk()
title = 'GTOS · Chromium 网页测试 · 8 核 · 8 GiB · 临时会话'
if globals().get('via_proxy'):
    title += ' · 宿主代理'
host_dns_hint = False
win.title(title)
win.geometry('1000x750')


def add_site():
    if closing or vm.poll() is not None:
        return
    release(None)
    value = simpledialog.askstring('本次会话临时放行',
        '输入要访问的公网域名，例如 docs.python.org。\n'
        '仅允许 HTTPS，网站用到的图片和视频可能来自其他域名。', parent=win)
    if value:
        confirm_site(value, win)
    canvas.focus_set()


def change_public_mode():
    enabled = public_mode.get()
    if closing or vm.poll() is not None:
        public_mode.set(not enabled)
        return
    release(None)
    if enabled and not messagebox.askokcancel('本次会话浏览公网',
            '允许本窗口的所有标签页和后台服务连接清单外的公网 HTTPS 站点吗？\n'
            '这也会加载第三方图片、脚本、广告等内容。请勿输入敏感信息。\n'
            '开启后可刷新页面。取消勾选只限制新连接，关闭窗口会断开所有连接。',
            parent=win, default=messagebox.CANCEL):
        public_mode.set(False)
        canvas.focus_set()
        return
    try:
        set_public_mode(directory, enabled)
        win.title(window_title())
    except OSError as error:
        public_mode.set(not enabled)
        messagebox.showerror('未能更改联网范围', str(error), parent=win)
    canvas.focus_set()


def window_title():
    minutes = warning_minutes(time.monotonic() - started)
    prefix = '公网 HTTPS · ' if public_mode.get() else ''
    if memory_wait or receiver_wait:
        prefix += '内存不足，正在重试画面刷新 · '
    elif rebuild_photo:
        prefix += '正在恢复画面 · '
    if host_dns_hint:
        prefix += '检测到 DNS 映射，请查看「网页 → 联网说明」 · '
    if minutes is None:
        return prefix + title
    return prefix + f'临时会话剩余约 {minutes} 分钟 · 请保存需要的内容 · GTOS Chromium'


def network_help():
    release(None)
    messagebox.showinfo('联网说明',
        '默认仅连接清单内的 HTTPS 网站。缺少资源时，请查看「最近拦截的域名」。\n\n'
        '需要使用代理时，关闭后运行 Start-Host-Proxy.cmd。请只使用可信代理，代理会看到访问的域名。'
        '此入口读取 HTTPS_PROXY，未设置时会询问地址。仅支持 WSL 可达的无认证 HTTP 代理。\n\n'
        '如果标题栏提示 DNS 映射，说明有网站仅解析到宿主机的映射地址。'
        '添加域名或切换到公网模式都不会解除这项限制。\n\n'
        '仅当你确认本机正在使用可信的映射服务时，才请关闭本窗口并运行 '
        'Start-Host-DNS.cmd。否则请检查本机 DNS 和代理配置。关闭窗口会丢弃本次会话。', parent=win)
    canvas.focus_set()


def confirm_site(value, parent):
    try:
        name = public_name(value)
        if messagebox.askokcancel('确认临时放行',
                f'本次运行允许访问 {name} 及其子域名吗？\n关闭虚拟机后失效。',
                parent=parent, default=messagebox.CANCEL):
            allow_for_session(directory, name)
            messagebox.showinfo('已放行', f'已添加 {name}。请刷新网页或重新打开网址。', parent=parent)
    except (ValueError, OSError) as error:
        messagebox.showerror('未添加站点', str(error), parent=parent)


def blocked_sites():
    if closing or vm.poll() is not None:
        return
    release(None)
    panel = tk.Toplevel(win)
    panel.transient(win)
    panel.title('最近拦截的域名')
    tk.Label(panel, justify='left', anchor='w', text=(
        '这里列出本次会话各标签和后台服务最近被拦截的 HTTPS 域名。\n'
        '网页缺少图片或视频时，可选择信任的域名临时放行，然后刷新网页。'
    )).pack(fill='x', padx=16, pady=12)
    rows = tk.Listbox(panel, height=10, width=68, exportselection=False)
    rows.pack(fill='both', expand=True, padx=16)
    scroll_bar = tk.Scrollbar(panel, orient='horizontal', command=rows.xview)
    rows.configure(xscrollcommand=scroll_bar.set)
    scroll_bar.pack(fill='x', padx=16)
    bar = tk.Frame(panel)
    bar.pack(fill='x', padx=16, pady=12)
    names = []

    def update():
        rows.delete(0, 'end')
        names.clear()
        grant.configure(state='disabled')
        try:
            for name, count in recent_refusals(directory):
                names.append(name)
                rows.insert('end', f'{count:>4} 次    {name}')
        except (OSError, ValueError) as error:
            rows.insert('end', '无法读取记录 · ' + str(error))
            return
        if not names:
            rows.insert('end', '最近没有尚未放行的域名记录')

    def allow_selected():
        selection = rows.curselection()
        if selection and names and vm.poll() is None:
            confirm_site(names[selection[0]], panel)
            update()

    tk.Button(bar, text='刷新列表', command=update).pack(side='left')
    tk.Button(bar, text='关闭', command=panel.destroy).pack(side='right')
    grant = tk.Button(bar, text='临时放行所选域名…', command=allow_selected)
    grant.pack(side='right', padx=8)
    rows.bind('<<ListboxSelect>>', lambda event: grant.configure(
        state='normal' if names and rows.curselection() else 'disabled'))
    panel.bind('<Escape>', lambda event: panel.destroy())
    update()
    panel.grab_set()
    rows.focus_set()
    win.wait_window(panel)
    if not closing:
        canvas.focus_set()


controls = {0xffe3, 0xffe4}


def zoom(shortcut):
    """Ask Chromium to reflow the focused site, preserving any held Ctrl."""
    keys = set(held_keys.values())
    if closing or failure or not latest or buttons or keys - controls:
        return
    hover.flush()
    strokes = [(down, ord(char)) for char in shortcut for down in (1, 0)]
    if not keys:
        strokes = [(1, 0xffe3), *strokes, (0, 0xffe3)]
    try:
        send(b''.join(struct.pack('>BB2xI', 4, down, symbol) for down, symbol in strokes))
    except OSError:
        pass


menu = tk.Menu(win)
web = tk.Menu(menu, tearoff=False)
public_mode = tk.BooleanVar(master=win, value=False)
web.add_checkbutton(label='本次会话浏览公网（HTTPS）', variable=public_mode,
                    command=change_public_mode)
web.add_command(label='临时放行站点…', command=add_site)
web.add_command(label='最近拦截的域名…', command=blocked_sites)
web.add_command(label='联网说明', command=network_help)
web.add_separator()
web.add_command(label='宽页面（50%）', command=lambda: zoom('0-----'))
web.add_command(label='放大网页', accelerator='Ctrl + 滚轮向上', command=lambda: zoom('='))
web.add_command(label='缩小网页', accelerator='Ctrl + 滚轮向下', command=lambda: zoom('-'))
web.add_command(label='恢复默认缩放', accelerator='Ctrl + 0', command=lambda: zoom('0'))
web.add_separator()
wheel_enabled = tk.BooleanVar(master=win, value=True)
wheel = WheelPaging()
zoom_wheel = WheelPaging()
web.add_checkbutton(label='滚轮翻页（当前焦点）', variable=wheel_enabled)
menu.add_cascade(label='网页', menu=web)
win.configure(menu=menu)
canvas = tk.Canvas(win, bg='#111822', highlightthickness=0, takefocus=True)
canvas.pack(fill='both', expand=True)
win.update_idletasks()

def receive(size):
    data = bridge.stdout.read(size)
    if len(data) != size:
        raise EOFError('GTOS display connection closed')
    return data

def write_failed(message):
    global failure
    if not closing and not failure:
        failure = message or '画面通道已停止'

writer = DisplayWriter(bridge.stdin, write_failed)
send = writer.send

def packed(pattern, *values):
    send(struct.pack(pattern, *values))


def receive_image(operation, *args):
    """Retry only in-memory work. Never consume the same RFB payload twice."""
    global receiver_wait
    try:
        while True:
            try:
                return operation(*args)
            except MemoryError:
                if closing or failure:
                    raise OSError('Display closing')
                receiver_wait = True
            # Drop the exception and its references before the next attempt.
            time.sleep(.25)
    finally:
        receiver_wait = False


def paste_rectangle(frame, x, y, w, h, pixels):
    frame.paste(Image.frombytes('RGB', (w, h), pixels, 'raw', 'BGRX'), (x, y))


def updates():
    global latest, failure, seq
    try:
        if receive(12) != b'RFB 003.008\n':
            raise RuntimeError('Unexpected QEMU display protocol')
        send(b'RFB 003.008\n')
        if 1 not in receive(receive(1)[0]):
            raise RuntimeError('QEMU local display authentication mismatch')
        send(b'\x01')
        if receive(4) != b'\x00\x00\x00\x00':
            raise RuntimeError('QEMU local display rejected the window')
        send(b'\x01')
        init = receive(24)
        width, height = struct.unpack_from('>HH', init)
        receive(struct.unpack_from('>I', init, 20)[0])
        packed('>B3xBBBBHHHBBB3x', 0, 32, 24, 0, 1, 255, 255, 255, 16, 8, 0)
        packed('>BxHii', 2, 2, 0, -223)
        frame = receive_image(Image.new, 'RGB', (width, height))
        pixels = None
        # Keep exactly one outstanding request. Bells and clipboard messages
        # can arrive between updates and do not answer that request.
        packed('>BBHHHH', 3, 0, 0, 0, width, height)
        incremental = 0
        while True:
            kind = receive(1)[0]
            if kind == 2:
                continue
            if kind == 3:
                receive(struct.unpack('>I', receive(7)[3:])[0])
                continue
            if kind != 0:
                raise RuntimeError('Unexpected QEMU screen message: ' + str(kind))
            rects = struct.unpack('>xH', receive(3))[0]
            changed = False
            for _ in range(rects):
                x, y, w, h, mode = struct.unpack('>HHHHi', receive(12))
                if mode == -223:
                    width, height = w, h
                    pixels = None
                    frame = receive_image(Image.new, 'RGB', (w, h))
                    incremental = 0
                    changed = False
                elif mode == 0:
                    if not w or not h:
                        continue
                    if x + w > width or y + h > height:
                        raise RuntimeError('GTOS rectangle outside display')
                    # Allocate before consuming bytes. A failed read itself
                    # cannot safely be replayed on a non-seekable pipe.
                    size = w * h * 4
                    if pixels is None or len(pixels) < size:
                        pixels = None
                        pixels = receive_image(bytearray, size)
                    with memoryview(pixels)[:size] as data:
                        offset = 0
                        while offset < size:
                            n = bridge.stdout.readinto(data[offset:])
                            if not n:
                                raise EOFError('GTOS display connection closed')
                            offset += n
                        receive_image(paste_rectangle, frame, x, y, w, h, data)
                    changed = True
                    incremental = 1
                else:
                    raise RuntimeError('Unexpected QEMU screen encoding: ' + str(mode))
            # A resize describes the next buffer, not a new black frame.
            # Empty updates must not trigger a full copy and window resize.
            if changed:
                snapshot = receive_image(frame.copy)
                seq += 1
                latest = (seq, snapshot)
            packed('>BBHHHH', 3, incremental, 0, 0, width, height)
    except Exception as error:
        if closing and isinstance(error, (EOFError, OSError)):
            return
        write_failed(str(error) or type(error).__name__)
        (directory / 'viewer-error.log').write_text(traceback.format_exc(), encoding='utf-8')
    finally:
        writer.stop()

def paint(screen, room):
    global photo, pixel_block, transform
    width, height = screen.size
    ratio = min(room[0] / width, room[1] / height)
    target = max(1, int(width * ratio)), max(1, int(height * ratio))
    left, top = (room[0] - target[0]) // 2, (room[1] - target[1]) // 2
    scaled = screen if target == screen.size else screen.resize(target, Image.Resampling.BILINEAR)
    # The bundled Pillow otherwise allocates a full contiguous scratch image
    # on every ImageTk paste. Only Tk writes this block, never the RFB thread.
    if pixel_block is None or pixel_block.size != target:
        pixel_block = Image.Image()._new(Image.core.new_block('RGB', target))
    pixel_block.paste(scaled)
    if rebuild_photo or photo is None or (photo.width(), photo.height()) != target:
        # Keep the previous item and the matching pointer transform until
        # its replacement is actually on the canvas.
        replacement = ImageTk.PhotoImage(pixel_block)
        old = canvas.find_withtag('screen')
        canvas.create_image(left, top, anchor='nw', image=replacement, tags='screen')
        if old:
            canvas.delete(*old)
        photo = replacement
    else:
        photo.paste(pixel_block)
        if displayed[1] != room:
            canvas.coords('screen', left, top)
    transform = (left, top, target[0], target[1], width, height)


def draw():
    global displayed, previous_size, memory_wait, rebuild_photo
    if closing:
        return
    if vm.poll() is not None:
        end = directory / 'session-end.txt'
        expired = vm.returncode == 0 and end.is_file() and end.read_text() == 'expired'
        log = directory / 'debugcon.log'
        if expired:
            text = '本次临时会话已到时。请重新启动 GTOS。'
        elif log.is_file() and b'CHROMIUM BROWSER RTC UNAVAILABLE' in log.read_bytes().splitlines():
            text = 'GTOS 无法读取有效日期和时间。请检查主机时钟后重新启动。'
        else:
            text = '虚拟机已停止，请查看 ' + str(directory / 'launch.log')
        canvas.delete('screen')
        canvas.create_text(canvas.winfo_width()//2, canvas.winfo_height()//2,
                           text=text, fill='white', width=max(200,canvas.winfo_width()-80), tags='screen')
        return
    if receiver_wait and not memory_wait:
        memory_wait = True
        win.title(window_title())
    if latest is None or failure:
        if failure:
            text = '画面连接失败 · ' + failure
        else:
            text = '正在连接 GTOS 虚拟机…'
        canvas.delete('screen')
        canvas.create_text(max(1, canvas.winfo_width()) // 2, max(1, canvas.winfo_height()) // 2,
                           text=text, fill='white', tags='screen', font=('Microsoft YaHei UI', 13))
    else:
        number, screen = latest
        room = max(1, canvas.winfo_width()), max(1, canvas.winfo_height())
        signature = number, room
        if signature != displayed or rebuild_photo:
            try:
                paint(screen, room)
            except tk.TclError:
                # A lost Tk image can never accept another paste. Retry
                # with a replacement, keeping the previous image alive
                # until the new one is attached. Do not replay any input.
                if not closing:
                    win.after(250, draw)
                    if not rebuild_photo:
                        rebuild_photo = True
                        win.title(window_title())
                return
            except MemoryError:
                # Retry the newest frame, even if the guest stops sending.
                # A failed Tk callback would otherwise stop repainting forever.
                win.after(250, draw)
                if not memory_wait:
                    memory_wait = True
                    win.title(window_title())
                return
            displayed = signature
            if rebuild_photo:
                rebuild_photo = False
                win.title(window_title())
            if screen.size != previous_size:
                previous_size = screen.size
                width, height = screen.size
                try:
                    (directory / 'viewer.json').write_text(json.dumps({
                        'visible': True, 'width': width, 'height': height,
                        'host_window': int(win.winfo_id()),
                        'frames': number}, indent=2), encoding='utf-8')
                except (OSError, MemoryError):
                    # Diagnostics are optional. Keep scheduling the next draw.
                    pass
        if memory_wait and not receiver_wait:
            memory_wait = False
            win.title(window_title())
    # Poll once per display interval, still drawing only the latest frame.
    # The connection and failure views need no high-frequency repaint.
    win.after(16 if latest and not failure else 100, draw)

def initial_pointer(w, h):
    return max(0, w - 30), min(16, h - 1)


def send_point(x, y):
    global sent_pointer
    if closing or failure or not transform:
        return
    w, h = transform[-2:]
    try:
        # QEMU uses the first VNC position as its relative mouse origin. Match
        # ModernDesktop's initial pointer instead of losing the first motion.
        if sent_pointer is None or sent_pointer[2:] != (w, h):
            sx, sy = initial_pointer(w, h)
            packed('>BBHH', 5, 0, sx, sy)
        else:
            sx, sy = sent_pointer[:2]
        # MouseDriver clamps each PS/2 delta to +/-127. A coalesced jump must
        # not leave the guest cursor permanently offset from the next click.
        steps = max(1, (max(abs(x - sx), abs(y - sy)) + 126) // 127)
        for i in range(1, steps + 1):
            packed('>BBHH', 5, buttons, sx + (x - sx) * i // steps,
                   sy + (y - sy) * i // steps)
        sent_pointer = x, y, w, h
    except OSError:
        pass

hover = HoverMotion(win, send_point)
refresh_timer = None


def cancel_refresh():
    global refresh_timer
    if refresh_timer is not None:
        win.after_cancel(refresh_timer)
        refresh_timer = None


def refresh_tab(number, remaining):
    global refresh_timer, sent_pointer
    refresh_timer = None
    if (closing or failure or not transform or seq != number or buttons or
            hover.pending is not None or set(held_keys.values()) - controls):
        return
    # QEMU backs off display polling on a quiet screen. Reassert the current
    # relative pointer position without changing any buttons or requesting
    # another frame. Stop on the first new frame or after four polls.
    w, h = transform[-2:]
    if sent_pointer is None:
        x, y = initial_pointer(w, h)
    elif sent_pointer[2:] != (w, h):
        return
    else:
        x, y = sent_pointer[:2]
    try:
        packed('>BBHH', 5, 0, x, y)
    except OSError:
        return
    sent_pointer = x, y, w, h
    if remaining > 1:
        refresh_timer = win.after(90, refresh_tab, number, remaining - 1)


def pointer(event, *, immediate=False):
    if closing or failure or not transform:
        return
    cancel_refresh()
    left, top, dw, dh, w, h = transform
    px = min(w - 1, max(0, (event.x - left) * w // dw))
    py = min(h - 1, max(0, (event.y - top) * h // dh))
    if immediate or buttons:
        send_point(px, py)
    else:
        hover.move(px, py)

def mouse(event, pressed):
    global buttons
    hover.flush()
    canvas.focus_set()
    mask = 1 << (event.num - 1)
    pointer(event, immediate=True)
    buttons = (buttons | mask) if pressed else (buttons & ~mask)
    pointer(event, immediate=True)
    return 'break'

def scroll(event):
    global buttons
    cancel_refresh()
    hover.flush()
    if not transform or failure or closing:
        return 'break'
    keys = set(held_keys.values())
    if event.state & 4 or keys & controls:
        wheel.partial = 0
        busy = bool(buttons or keys - controls or event.state & (0x0001 | 0x0008 | 0x20000))
        if zoom_wheel.step(event.delta, time.monotonic(), enabled=True, busy=busy):
            zoom('=' if event.delta > 0 else '-')
        return 'break'
    zoom_wheel.partial = 0
    # The PS/2 driver only understands three-byte packets. Use
    # focused-window paging until the native window ABI carries wheel events.
    paging = wheel_enabled.get()
    modifiers = 0x0001 | 0x0004 | 0x0008 | 0x20000  # Shift, Ctrl, Mod1, Windows Alt
    packet = wheel.packet(event.delta, time.monotonic(), enabled=paging,
                          busy=bool(buttons or keys or event.state & modifiers))
    if paging:
        if packet:
            try:
                send(packet)
            except OSError:
                pass
        return 'break'
    mask = 8 if event.delta > 0 else 16
    buttons |= mask
    pointer(event, immediate=True)
    buttons &= ~mask
    pointer(event, immediate=True)
    return 'break'

def key(event, pressed):
    global refresh_timer
    hover.flush()
    if closing or failure or not latest:
        return 'break'
    try:
        symbol = int(event.keysym_num)
    except (ValueError, TypeError):
        symbol = 0
    # Tk can report A down, Shift up, a up. Pair repeats and releases by
    # virtual key, keeping the keysym sent to QEMU on the first press.
    # Windows shares a keycode between both sides of Shift, Ctrl and Alt.
    code = getattr(event, 'keycode', None)
    if not isinstance(code, int) or code in (0, 16, 17, 18):
        code = -symbol
    if pressed:
        if not symbol:
            return 'break'
        cancel_refresh()
        symbol = held_keys.setdefault(code, symbol)
    else:
        symbol = held_keys.pop(code, None)
        if symbol is None:
            return 'break'
    if symbol in controls:
        wheel.partial = zoom_wheel.partial = 0
    try:
        packed('>BB2xI', 4, int(pressed), symbol)
        if (pressed and not buttons and not controls.isdisjoint(held_keys.values()) and
                (ord('1') <= symbol <= ord('9') or symbol in (0xff09, 0xfe20))):
            refresh_timer = win.after(95, refresh_tab, seq, 4)
    except OSError:
        pass
    return 'break'

def release(_event):
    global buttons
    cancel_refresh()
    hover.flush(discard=True)
    wheel.partial = zoom_wheel.partial = 0
    for symbol in tuple(held_keys.values()):
        try:
            packed('>BB2xI', 4, 0, symbol)
        except OSError:
            break
    held_keys.clear()
    if buttons:
        buttons = 0
        if sent_pointer:
            send_point(*sent_pointer[:2])

def ping():
    global host_dns_hint
    if closing or failure or vm.poll() is not None:
        return
    # A temporary failure to update the marker or the optional DNS hint
    # must not permanently drop the next heartbeat.
    win.after(HEARTBEAT_SECONDS * 1000, ping)
    try:
        if control.exists():
            (control / 'viewer-alive').touch()
    except (OSError, MemoryError):
        pass
    try:
        if not host_dns_hint:
            host_dns_hint = needs_host_dns(directory)
        if host_dns_hint or warning_minutes(time.monotonic() - started) is not None:
            win.title(window_title())
    except (OSError, ValueError, MemoryError):
        pass

closing = False


def close():
    global closing
    if closing:
        return
    closing = True
    cancel_refresh()
    hover.flush(discard=True)
    win.title('GTOS · 正在结束临时会话')
    canvas.delete('screen')
    canvas.create_text(canvas.winfo_width() // 2, canvas.winfo_height() // 2,
                       text='正在关闭虚拟机，请稍候…', fill='white', tags='screen')
    deadline = time.monotonic() + 60

    def wait_for_exit():
        status = vm.poll()
        if status is None and time.monotonic() < deadline:
            try:
                if not (control / 'close').exists():
                    (control / 'close').touch()
            except OSError:
                pass
            win.after(200, wait_for_exit)
            return
        writer.stop()
        if bridge.poll() is None:
            bridge.terminate()
        if status != 0:
            messagebox.showerror('GTOS 退出失败', '请查看本次启动日志。', parent=win)
        win.destroy()

    wait_for_exit()

canvas.bind('<Motion>', pointer)
canvas.bind('<MouseWheel>', scroll)
for button in (1, 2, 3):
    canvas.bind('<ButtonPress-%d>' % button, lambda event: mouse(event, True))
    canvas.bind('<ButtonRelease-%d>' % button, lambda event: mouse(event, False))
win.bind('<KeyPress>', lambda event: key(event, True))
win.bind('<KeyRelease>', lambda event: key(event, False))
win.bind('<FocusOut>', release)
canvas.focus_set()
win.protocol('WM_DELETE_WINDOW', close)
writer.start()
threading.Thread(target=updates, daemon=True).start()
win.after(0, draw)
win.after(3000, ping)
win.mainloop()
