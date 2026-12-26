"""Windows start and verification for the GTOS browser VM."""
from pathlib import Path
import os
import sys
import re
import json
import hashlib
import time
import subprocess
import traceback

TOOLS = Path(__file__).resolve().parent
BASE = TOOLS.parent
sys.path.insert(0, str(TOOLS))
WSL = str(Path(os.environ.get('SystemRoot', r'C:\Windows'))/'System32/wsl.exe')

def check():
    files = json.loads((BASE/'checksums.json').read_text(encoding='utf-8'))
    for name, expected in files.items():
        p = BASE/name
        if not p.is_file() or p.is_symlink() or p.stat().st_size != expected['bytes']:
            raise ValueError('文件缺失或大小异常：'+name)
        h = hashlib.sha256()
        with p.open('rb') as f:
            for part in iter(lambda:f.read(1048576),b''):
                h.update(part)
        if h.hexdigest()!=expected['sha256']:
            raise ValueError('文件校验失败：'+name)
    print('GTOS package integrity OK:',len(files),'files',flush=True)

def distro():
    data = subprocess.run([WSL,'--list','--quiet'],capture_output=True,
                          creationflags=subprocess.CREATE_NO_WINDOW,timeout=30,check=True).stdout
    names = [n.strip().lstrip('\ufeff') for n in data.decode('utf-16-le' if b'\0' in data else 'utf-8').splitlines()]
    choose=os.environ.get('GTOS_DISTRO')
    for n in ([choose] if choose else ['Ubuntu-20.04','Ubuntu','Ubuntu-22.04','Ubuntu-24.04','Debian']+names):
        if n and n in names and re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]+',n) and not n.lower().startswith(('docker','podman')):
            return n
    raise RuntimeError('需要 WSL2 Ubuntu 或 Debian，含 /usr/bin/python3 和 unshare。')

def launch(mode):
    dist=distro()
    if not re.fullmatch('[a-zA-Z]:',BASE.drive) or ',' in str(BASE):
        raise ValueError('请解压到本地磁盘，路径不要包含英文逗号。')
    linux='/mnt/'+BASE.drive[0].lower()+BASE.as_posix()[2:]
    tag='d'+str(time.time_ns())
    directory=BASE/'sessions'/tag
    directory.mkdir(parents=True)
    command=[WSL,'-d',dist,'--exec','/usr/bin/python3','-I','-B',linux+'/tools/runner.py',tag,mode]
    if os.environ.get('GTOS_HOST_MAPPED_DNS') == '1':
        command.append('mapped')
    with (directory/'launch.log').open('xb') as out:
        vm=subprocess.Popen(command,cwd=BASE,stdout=out,stderr=subprocess.STDOUT,
                            stdin=subprocess.DEVNULL,creationflags=subprocess.CREATE_NO_WINDOW)
    for _ in range(1200):
        if vm.poll() is not None:
            raise RuntimeError('虚拟机启动失败，请检查 WSL2 与日志。\n'+str(directory/'launch.log'))
        try:
            stage=(directory/'stage.txt').read_text(encoding='utf-8')
            if re.fullmatch(r'/(?:tmp|run/user/[0-9]+)/gtos-[a-z0-9_]+/run',stage):
                break
        except FileNotFoundError:
            pass
        time.sleep(.15)
    else:
        (directory/'close').touch()
        raise TimeoutError('虚拟机准备超时：'+str(directory))
    return vm,directory,stage,dist

def main():
    mode = sys.argv[1] if len(sys.argv)>1 else 'show'
    if mode not in ('show', 'check', 'test'):
        raise ValueError('Expected show, check or test')
    check()
    from extra_sites import read_extra
    print('GTOS extra domains:',len(read_extra(BASE/'my-sites.txt')),flush=True)
    if mode=='check':
        return
    import runpy
    vm,directory,stage,dist=launch(mode)
    try:
        if mode=='test':
            code=vm.wait()
            print((directory/'launch.log').read_text(encoding='utf-8',errors='replace')[-2600:])
            print('Test logs', directory)
            raise SystemExit(code)
        runpy.run_path(str(TOOLS/'viewer.py'),init_globals=dict(
            vm=vm,directory=directory,control=directory,stage=stage,dist=dist,wsl=WSL))
    finally:
        if vm.poll() is None:
            (directory/'close').touch()
            vm.wait(timeout=70)

if __name__=='__main__':
    try:
        main()
    except Exception as exc:
        (BASE/'start-error.log').write_text(traceback.format_exc(),encoding='utf-8')
        if sys.executable.lower().endswith('pythonw.exe'):
            import ctypes
            ctypes.windll.user32.MessageBoxW(None,str(exc),'GTOS',16)
        else:
            traceback.print_exc()
        raise SystemExit(1)
