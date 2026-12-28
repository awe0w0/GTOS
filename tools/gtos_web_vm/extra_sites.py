"""Optional site list for the GTOS Chromium VM. Never grant private addresses."""
import re
from tempfile import NamedTemporaryFile
from pathlib import Path

DOMAIN = re.compile(r'(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,63}')
PUBLIC_MODE = b'public-https-443\n'


def public_name(value):
    name = value.strip().lower()
    if (len(name) > 253 or not DOMAIN.fullmatch(name) or name == 'home.arpa'
            or name.endswith(('.local', '.localhost', '.internal', '.lan', '.arpa',
                              '.home', '.corp', '.test', '.example', '.invalid', '.onion'))):
        raise ValueError('请输入公网域名，例如 docs.python.org。请勿填写路径、端口或 IP。')
    return name


def read_extra(path):
    if path.is_symlink():
        raise ValueError('my-sites.txt 不允许使用链接')
    if not path.exists():
        return []
    if not path.is_file() or path.stat().st_size > 8192:
        raise ValueError('my-sites.txt 应为不超过 8 KiB 的文本文件')
    names = []
    for line, raw in enumerate(path.read_text(encoding='utf-8-sig').splitlines(), 1):
        name = raw.strip().lower()
        if not name or name.startswith('#'):
            continue
        try:
            name = public_name(name)
        except ValueError as error:
            raise ValueError(f'{path.name} 第 {line} 行有误。{error}') from error
        if name not in names:
            if len(names) == 64:
                raise ValueError('my-sites.txt 最多支持 64 个额外域名')
            names.append(name)
    return names


def set_public_mode(directory, enabled):
    """Only the local viewer can opt this session into public browsing."""
    path = directory / 'public-https.enabled'
    if enabled:
        with path.open('xb') as marker:
            marker.write(PUBLIC_MODE)
    else:
        path.unlink(missing_ok=True)


def session_domains(directory, requested):
    """Grant only the parsed hostname. DNS and peer checks still apply."""
    name = public_name(requested)
    marker = directory / 'public-https.enabled'
    if not marker.is_symlink() and marker.is_file():
        with marker.open('rb') as stream:
            if stream.read(len(PUBLIC_MODE) + 1) == PUBLIC_MODE:
                return [name]
    return read_extra(directory / 'allowed-sites.txt')


def allow_for_session(directory, domain):
    """Publish only complete lists. The guest has no write access here."""
    path = directory / 'allowed-sites.txt'
    names = read_extra(path)
    name = public_name(domain)
    if any(name == site or name.endswith('.' + site) for site in names):
        return
    contents = ('\n'.join(names + [name]) + '\n').encode('ascii')
    if len(contents) > 8192 or len(names) >= 64:
        raise ValueError('本次临时域名列表已满，最多 64 个且不超过 8 KiB。')
    with NamedTemporaryFile(dir=directory, delete=False) as out:
        temp = Path(out.name)
        out.write(contents)
    try:
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def recent_connections(directory):
    """Read only complete records in the last 64 KiB of this session."""
    path = directory / 'connections.log'
    if path.is_symlink():
        raise ValueError('连接记录不允许使用链接')
    try:
        with path.open('rb') as log:
            end = log.seek(0, 2)
            start = max(0, end - 65536)
            log.seek(start)
            lines = log.read(end - start).split(b'\n')
    except FileNotFoundError:
        return []
    return reversed(lines[int(start > 0):-1])


def needs_host_dns(directory):
    for line in recent_connections(directory):
        fields = line.split()
        if (len(fields) == 4 and fields[0] == b'CONNECT_UNREACHABLE' and
                fields[2:] == [b'HostMappingRequired', b'13']):
            try:
                public_name(fields[1].decode('ascii'))
            except ValueError:
                continue
            return True
    return False


def recent_refusals(directory):
    """Read a bounded tail of the current relay log, newest denied names first."""
    allowed = read_extra(directory / 'allowed-sites.txt')
    counts = {}
    # Ignore incomplete lines at both edges. Unnamed rejections can also be
    # malformed requests and must never become a proposed grant.
    for line in recent_connections(directory):
        fields = line.split()
        if len(fields) != 2 or fields[0] != b'CONNECT_REFUSED':
            continue
        try:
            name = public_name(fields[1].decode('ascii'))
        except ValueError:
            continue
        if any(name == site or name.endswith('.' + site) for site in allowed):
            continue
        if len(counts) < 32 or name in counts:
            counts[name] = counts.get(name, 0) + 1
    return list(counts.items())
