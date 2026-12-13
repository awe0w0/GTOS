"""Boot proof: firmware handoff, kernel, visible desktop and a real key event."""
import json
import re
import socket
import subprocess
import time


def verify(command, memory, record, work):
    (work/'argv.json').write_text(json.dumps(command, indent=2))
    log = work/'debugcon.log'
    def read():
        return log.read_text(errors='replace') if log.exists() else ''

    with (work/'qemu.log').open('xb') as out, socket.socket(socket.AF_UNIX) as sock:
        child = subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic()+155
            while not (work/'qmp.sock').exists():
                if child.poll() is not None or time.monotonic()>deadline:
                    raise RuntimeError((work/'qemu.log').read_text())
                time.sleep(.1)
            sock.settimeout(12)
            sock.connect(str(work/'qmp.sock'))
            channel = sock.makefile('rwb')
            assert 'QMP' in json.loads(channel.readline())

            def call(name, **kwargs):
                channel.write(json.dumps(dict(execute=name, arguments=kwargs)).encode()+b'\n')
                channel.flush()
                while True:
                    answer = json.loads(channel.readline())
                    if 'event' not in answer:
                        if 'error' in answer:
                            raise RuntimeError(answer)
                        return answer['return']

            def screen(name):
                path = work/(name+'.ppm')
                if record['profile']=='test-high' and name!='failure':
                    address = int(re.search(r'^GTOS EFI TEST HIGH SURFACE ([0-9A-F]+)', read(), re.M)[1],16)
                    assert address >= 2**32 and 'FB PAE WINDOW ' in read()
                    assert 'FB PHYSICAL %016X' % address in read()
                    assert 'FB PITCH 00001E00' in read() and 'FB COLOR INFO 100808080008' in read()
                    raw = work/(name+'.bgrx')
                    call('pmemsave', val=address, size=1920*1080*4, filename=str(raw))
                    data = raw.read_bytes()
                    rgb = bytearray(1920*1080*3)
                    rgb[::3], rgb[1::3], rgb[2::3] = data[2::4], data[1::4], data[::4]
                    path.write_bytes(b'P6\n1920 1080\n255\n'+rgb)
                    return (1920,1080), rgb
                call('screendump', filename=str(path))
                with path.open('rb') as stream:
                    assert stream.readline().strip() == b'P6'
                    dimensions = tuple(map(int, stream.readline().split()))
                    assert stream.readline().strip() == b'255'
                    pixels = stream.read()
                return dimensions, pixels

            call('qmp_capabilities')
            assert call('query-memory-size-summary')['base-memory'] == memory*1048576
            assert len(call('query-cpus-fast')) == 8
            markers = ['GTOS EFI E10 native x64', 'GTOS EFI E20 kernel + 4 modules',
                       'GTOS EFI E30 handoff', 'GTOS EFI E40 services exited',
                       'BOOT B01 HANDOFF', 'MULTIBOOT2 EFI HANDOFF', 'BOOT FIRMWARE UEFI X64',
                       'FB CONFIGURED', 'DESKTOP MODE FRAMEBUFFER', 'DESKTOP READY']
            browser = 'chromium.img' in record['sha256']
            if browser:
                markers += ['CONTENT ASSET VOLUME READY', 'CHROMIUM DESKTOP READY']
            elif record['profile'] in ('qemu','test-high'):
                markers += ['NVME FILES READY', 'WORKER READY 00000007',
                            'PAE HIGH PAGE READ WRITE PASS', 'PAE HIGH FRAME REAP PASS']
            markers += ['UI LOCALE zh-CN', 'SCHEDULER RUNTIME PASS']
            if not browser:
                markers.append('NATIVE RUNTIME PASS')
            resumed = False
            while True:
                lines = read()
                if record['profile']=='log' and not resumed and 'BOOT LOG PAUSED' in lines:
                    screen('boot-log')
                    call('send-key', keys=[dict(type='qcode',data='spc')], **{'hold-time':80})
                    resumed = True
                missing = [m for m in markers if m not in lines]
                if not missing:
                    break
                if (time.monotonic()>deadline or 'PANIC' in lines or 'GTOS EFI STOP' in lines
                        or 'NATIVE RUNTIME LIMITED' in lines or 'RUNTIME FAIL' in lines):
                    screen('failure')
                    raise RuntimeError(missing)
                time.sleep(.25)
            if record['profile']=='log':
                assert resumed and 'BOOT LOG RESUME' in lines
                assert 'BOOT LOG PAUSED' in (work/'serial.log').read_text()
            assert lines.index('GTOS EFI E40') < lines.index('BOOT B01') < lines.index('DESKTOP READY')
            assert 'PANIC' not in lines and 'CPU DETECTED 00000008' in lines
            pci = call('query-pci')
            (work/'pci.json').write_text(json.dumps(pci, indent=2))
            def classes(devices):
                for d in devices:
                    yield d['class_info']['class']
                    yield from classes(d.get('pci_bridge',{}).get('devices',[]))
            devices = [c for bus in pci for c in classes(bus['devices'])]
            assert 0x108 in devices and 0x106 in devices and 0xc03 in devices
            assert sum(c>>8==3 for c in devices)==(2 if 'GTOS UEFI - issue8' in command else 1)
            time.sleep(1)
            dimensions, first = screen('desktop')
            assert dimensions == (1920,1080), dimensions
            assert len(first)==1920*1080*3 and len(set(first[::211]))>32
            if any('usb-kbd,' in arg for arg in command):
                assert 'USB KEYBOARD ' in lines and 'USB MOUSE ' in lines
                assert 'i8042=off' in ' '.join(command)
                if 'usb-kbd,id=keyboard,bus=hc1.0,port=1' in command:
                    assert lines.count('USB XHCI READY ') == 2 and lines.count(' PORT 09') >= 2
                    call('device_del', id='keyboard')
                    time.sleep(.7)
                    call('device_add', driver='usb-kbd', id='replacement', bus='hc1.0', port='1')
                    for _ in range(60):
                        if read().count('USB KEYBOARD ') >= 2:
                            break
                        time.sleep(.1)
                    assert read().count('USB KEYBOARD ') == 2
                    # Exercise producer link TRBs and event cycle wrap, then prove
                    # the mouse and keyboard still operate on both controllers.
                    for i in range(360):
                        call('input-send-event', events=[
                            dict(type='rel',data=dict(axis='x',value=1 if i%2 else -1))])
                        time.sleep(.015)
                        if i%10 == 0 and 'USB EVENT RING WRAP' in read():
                            break
                    assert 'USB EVENT RING WRAP' in read()
                    time.sleep(.3)
                    _, first = screen('after-wrap')
                call('input-send-event', events=[
                    dict(type='rel',data=dict(axis='x',value=-105)),
                    dict(type='rel',data=dict(axis='y',value=104))])
                time.sleep(.4)
                _, moved = screen('pointer')
                assert 'USB MOUSE MOTION' in read() and first != moved
                for down in (True,False):
                    call('input-send-event', events=[dict(type='btn',data=dict(button='right',down=down))])
                    time.sleep(.25)
                assert 'USB BUTTON DOWN' in read() and 'USB BUTTON UP' in read()
                _, menu = screen('context-menu')
                assert sum(a!=b for a,b in zip(moved,menu)) > 3000
                call('send-key', keys=[dict(type='qcode',data='esc')], **{'hold-time':80})
                time.sleep(.35)
            call('send-key', keys=[dict(type='qcode',data='m')], **{'hold-time':80})
            for _ in range(50):
                if 'UI HARDWARE' in read():
                    break
                time.sleep(.1)
            assert 'UI HARDWARE' in read()
            time.sleep(.8)
            _, second = screen('monitor')
            changed = sum(a!=b for a,b in zip(first,second))
            assert changed>30000, changed
            if browser:
                assert 'CHROMIUM BROWSER ADMITTED' not in read()
                call('send-key', keys=[dict(type='qcode',data='esc')])
                time.sleep(.4)
                def key(code):
                    call('send-key', keys=[dict(type='qcode',data=code)], **{'hold-time':60})
                    time.sleep(.22)
                if record.get('restore'):
                    assert 'UI DESKTOP RESTORED' in read()
                    print('RESTORED PREVIOUS WORKSPACE', flush=True)
                key('n')
                key('h')
                key('i')
                time.sleep(.8)
                assert 'UI DESKTOP SAVED' in read()
                screen('notes')
                key('esc')
                key('w')
                key('k')
                for code in ('4','2','asterisk','2','ret'):
                    key(code)
                screen('calculator')
                key('esc')
                key('f')
                time.sleep(1)
                assert 'UI FILE MANAGER' in read()
                for _ in range(70):
                    if 'UI HOST VOLUMES' in read(): break
                    time.sleep(.1)
                screen('files')
                assert 'UI HOST VOLUMES' in read()
                key('ret')
                for _ in range(220):
                    if 'UI HOST DIRECTORY' in read(): break
                    time.sleep(.1)
                if 'UI HOST DIRECTORY' not in read():
                    screen('failure')
                    raise RuntimeError('volume did not open')
                key('backspace')
                for _ in range(100):
                    if read().count('UI HOST VOLUMES') >= 2: break
                    time.sleep(.1)
                assert read().count('UI HOST VOLUMES') >= 2
                key('esc')
                key('3')
                screen('applications')
                key('b')
                limit = time.monotonic() + 440
                while 'UI CHROMIUM FRAME' not in read():
                    if time.monotonic() > limit or any(x in read() for x in (
                            'BROWSER LAUNCH FAILED', 'BROWSER EXIT', 'PANIC', 'BROWSER LIMITED')):
                        screen('failure')
                        raise RuntimeError('Chromium did not present')
                    time.sleep(.4)
                assert 'CHROMIUM BROWSER CPL3' in read()
                assert 'CONTENT AP SCHEDULER WORKERS 00000007' in read()
                time.sleep(6)
                screen('chromium')
            call('quit')
            assert child.wait(timeout=10)==0
            print('DIRECT EFI DESKTOP PASS', memory, dimensions, 'changed RGB bytes', changed)
        except Exception:
            print(read()[-3400:], (work/'qemu.log').read_text()[-500:], flush=True)
            raise
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
