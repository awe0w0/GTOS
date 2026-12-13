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
            if record['profile'] in ('qemu','test-high'):
                markers += ['NVME FILES READY', 'WORKER READY 00000007',
                            'PAE HIGH PAGE READ WRITE PASS', 'PAE HIGH FRAME REAP PASS']
            markers += ['UI LOCALE zh-CN', 'NATIVE RUNTIME PASS', 'SCHEDULER RUNTIME PASS']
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
            devices = [d['class_info']['class'] for bus in pci for d in bus['devices']]
            assert 0x108 in devices and 0x106 in devices and 0xc03 in devices
            assert sum(c>>8==3 for c in devices)==(2 if 'GTOS UEFI - issue8' in command else 1)
            time.sleep(1)
            dimensions, first = screen('desktop')
            assert dimensions == (1920,1080), dimensions
            assert len(first)==1920*1080*3 and len(set(first[::211]))>32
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
