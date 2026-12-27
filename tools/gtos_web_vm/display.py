"""GTOS Chromium in a throwaway NVMe snapshot. Never attach host storage."""
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
import time

mode, session, supply, relay, host_network = sys.argv[1:]
if os.readlink('/proc/self/ns/net') == host_network:
    raise RuntimeError('Expected a private network namespace')
runpy.run_path(str(Path(__file__).with_name('content-proxy-loopback-20261116.py')),
               run_name='__main__')
control = Path(session)
work = Path.cwd() / 'vm'
work.mkdir(mode=0o700)
data = Path(__file__).resolve().parent.parent / 'vm'
qemu = Path(supply) / 'qemu'
disk = Path(supply) / 'assets.img'
if not disk.is_file():
    disk = data/'assets.img'
screen = work / 'screen.sock'
log = work / 'debugcon.log'
command = [
    qemu/'lib/ld-linux-x86-64.so.2', '--library-path', qemu/'lib',
    qemu/'qemu-system-x86_64', '-L', qemu/'data', '-machine', 'pc,max-ram-below-4g=1G',
    '-accel', 'tcg,thread=multi', '-cpu', 'max', '-m', '8192M', '-smp', '8',
    '-cdrom', data/'GTOS-chromium-browser.iso', '-boot', 'd',
    '-drive', 'file='+str(disk)+',format=raw,if=none,id=content-assets,snapshot=on',
    '-nic', 'none', '-display', 'none', '-monitor', 'none', '-serial', 'none',
    '-debugcon', 'file:'+str(log), '-no-reboot',
    '-netdev', 'user,id=proxy,restrict=on,ipv6=off,guestfwd=tcp:10.0.2.100:8080-cmd:'
               '/usr/bin/python3 -I -B '+supply+'/forward.py '+relay,
    '-device', 'pcnet,addr=0x05,netdev=proxy,romfile=',
    '-device', 'nvme,drive=content-assets,serial=GTOS-WEB-NVME',
    '-vnc', 'unix:'+str(screen)
]
if mode == 'test':
    command += ['-qmp', 'stdio']
(work/'argv.json').write_text(json.dumps(list(map(str, command)), indent=2))


def smoke(proc):
    session_checks = runpy.run_path(str(Path(__file__).with_name('web_session.py')))

    def receive():
        data = proc.stdout.readline()
        if not data:
            raise RuntimeError('No QMP response')
        return json.loads(data)

    def qmp(name, **args):
        proc.stdin.write((json.dumps(dict(execute=name, arguments=args))+'\n').encode())
        proc.stdin.flush()
        response = receive()
        while 'event' in response:
            response = receive()
        if 'error' in response:
            raise RuntimeError(response['error'])
        return response['return']

    def key(*keys):
        qmp('input-send-event', events=[
            dict(type='key', data=dict(down=down, key=dict(type='qcode', data=k)))
            for down, seq in [(True, keys), (False, reversed(keys))] for k in seq])
        time.sleep(.19)

    def navigate(url):
        symbols = {'.': 'dot', '/': 'slash', ',': 'comma', ';': 'semicolon', '=': 'equal',
                   '[': 'bracket_left', ']': 'bracket_right', "'": 'apostrophe'}
        shifted = {':': 'semicolon', '<': 'comma', '>': 'dot',
                   '(': '9', ')': '0', '+': 'equal', '%': '5', '&': '7'}
        key('ctrl', 'l')
        time.sleep(.6)
        for ch in url:
            if ch in shifted or ch.isupper():
                key('shift', shifted.get(ch, ch.lower()))
            else:
                key(symbols.get(ch, ch))
        key('ret')

    def wait_for(predicate, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if (control/'close').exists() or proc.poll() is not None:
                raise RuntimeError('Stopped before expected browser state')
            if log.exists():
                session_checks['check_browser_faults'](log.read_bytes().splitlines())
            qmp('screendump', filename=str(work/'test.ppm'))
            frame = (work/'test.ppm').read_bytes().split(b'\n', 3)
            if (frame[:3] == [b'P6', b'800 600', b'255'] and len(frame[-1]) == 1440000
                    and predicate(frame[-1])):
                return
            time.sleep(.5)
        raise TimeoutError('Expected page was not visible')

    if 'QMP' not in receive():
        raise RuntimeError('QMP greeting missing')
    qmp('qmp_capabilities')
    white = b'\xff' * (320 * 3)
    wait_for(lambda frame: screen.is_socket() and b'CHROMIUM BROWSER CPL3 ' in log.read_bytes()
             and all(frame[(y*800+240)*3:(y*800+560)*3] == white for y in range(380,480)), 200)
    print('Chromium started', flush=True)
    # Keep distinct functions live together. The old IA32 reservation table
    # ran out before this point, even with ample space in the JavaScript heap.
    navigate("data:text/html,<body><script>a=[];for(i=0;i<40000;i++)"
             "a.push(Function('return%20'+i));if(a.length==40000&&a.every((f,i)=>f()==i))"
             "document.body.bgColor='teal'</script>")

    def solid(frame, rgb):
        return all(frame[(y*800+280)*3:(y*800+570)*3] == rgb * 290 for y in range(345,485))

    wait_for(lambda frame: solid(frame, b'\x00\x80\x80'), 90)
    (work/'test.ppm').rename(work/'dispatch.ppm')
    print('V8 dispatched 40000 functions', flush=True)
    # Keep all nine arrays alive, then read back one byte in each 4 KiB page.
    # A virtual reservation alone would not exercise the renderer resident limit.
    navigate("data:text/html,<body><script>a=[];n=33554432;for(i=0;i<9;i++)"
             "a.push(new%20Uint8Array(n));for(b%20of%20a)for(j=0;j<n;j+=4096)b[j]=37;"
             "s=0;for(b%20of%20a)for(j=0;j<n;j+=4096)s+=b[j];"
             "if(s==2727936)document.body.bgColor='navy'</script>")
    wait_for(lambda frame: solid(frame, b'\x00\x00\x80'), 120)
    (work/'test.ppm').rename(work/'resident.ppm')
    print('Renderer checked 73728 pages', flush=True)
    navigate('https://news.ycombinator.com/')

    def visible(frame):
        header = b''.join(frame[(y*800+226)*3:(y*800+647)*3] for y in range(294,425))
        return header.count(b'\xff\x66\x00') > 1800 and header.count(b'\xf6\xf6\xef') > 2500

    wait_for(visible, 110)
    print('Hacker News visible', flush=True)
    key('ctrl', 'w')
    for _ in range(300):
        lines = log.read_bytes().splitlines()
        if b'CHROMIUM BROWSER CLEANUP PASS' in lines:
            session_checks['verify_browser_exit'](lines, require_high=True, require_workers=True)
            print('GTOS WEB SMOKE PASS', flush=True)
            return
        time.sleep(.5)
    raise TimeoutError('No browser cleanup')


with (work/'qemu.log').open('xb') as output:
    pipe = subprocess.PIPE if mode == 'test' else subprocess.DEVNULL
    proc = subprocess.Popen(command, stdin=pipe, stdout=pipe, stderr=output)
    try:
        if mode == 'test':
            smoke(proc)
        else:
            watch = runpy.run_path(str(Path(__file__).with_name('web_session.py')))['watch_viewer']
            reason = watch(control, proc, log)
            print('GTOS viewer', reason, flush=True)
            (work/'session-end.txt').write_text(reason, encoding='ascii')
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=6)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
