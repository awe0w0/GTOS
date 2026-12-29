#!/usr/bin/env python3
"""Forward HTTPS from the GTOS PCnet test environment without handling TLS."""

import argparse
import asyncio
import errno
import ipaddress
import os
import re
import socket
import stat
import sys
from pathlib import Path


DOMAIN = r'[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+'
REQUEST = re.compile(rb'CONNECT (' + DOMAIN.encode('ascii') + rb'):443 HTTP/1\.[01]', re.I)
MAX_HEADER = 8192
# A guest socket can close before its tunnel has finished draining.
# Keep a bounded reserve above the guest's 96 simultaneous connections.
MAX_CLIENTS = 128
IDLE_TIMEOUT = 300
HOST_DNS_MAPPINGS = (ipaddress.ip_network('198.18.0.0/15'),
                     ipaddress.ip_network('2001:2::/48'))


class HostMappingRequired(PermissionError):
    """Only host mapping addresses were returned in ordinary DNS mode."""


def request_host(header):
    first_line = header.split(b'\r\n', 1)[0]
    match = REQUEST.fullmatch(first_line)
    if not match:
        return None
    name = match[1].decode('ascii').lower()
    return name if len(name) <= 253 else None


def is_allowed(name, domains):
    return any(name == domain or name.endswith('.' + domain) for domain in domains)


def allowed_host(header, allowed_domains):
    name = request_host(header)
    return name if name and is_allowed(name, allowed_domains) else None


def public_ip(address, host_mapped=False):
    ip = ipaddress.ip_address(address)
    if ip.version == 6 and ip.ipv4_mapped is not None:
        ip = ip.ipv4_mapped
    # Some host networking environments return benchmark-range DNS mappings for
    # public domains. The relay still connects only to the selected domain via
    # that host, and the browser must validate the server's TLS certificate.
    if any(ip in network for network in HOST_DNS_MAPPINGS):
        return host_mapped
    return ip.is_global and not ip.is_multicast and not ip.is_reserved


def proxy_endpoint(value):
    """Only a user-selected HTTP proxy, never a URL supplied by the guest."""
    match = re.fullmatch(r'http://([0-9.]+):([0-9]{1,5})/?', value, re.I)
    if not match or not 0 < int(match[2]) <= 65535:
        raise ValueError('Expected an HTTP proxy IPv4 address and port without credentials')
    address = ipaddress.IPv4Address(match[1])
    if address.is_unspecified or address.is_multicast or address.is_reserved:
        raise ValueError('Invalid HTTP proxy address')
    return str(address), int(match[2])


async def connect_via_proxy(name, endpoint):
    # The proxy handles remote DNS for this already approved public name.
    # Start a fresh CONNECT. Do not forward any headers from the browser.
    destination = name + ':443'
    reader, writer = await asyncio.open_connection(*endpoint, limit=MAX_HEADER)
    try:
        writer.write(f'CONNECT {destination} HTTP/1.1\r\nHost: {destination}\r\n\r\n'.encode('ascii'))
        await writer.drain()
        try:
            reply = await reader.readuntil(b'\r\n\r\n')
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError) as error:
            raise OSError(errno.EPROTO, 'Incomplete HTTP proxy response') from error
        status = reply.split(b'\r\n', 1)[0]
        if len(reply) > MAX_HEADER or not re.fullmatch(rb'HTTP/1\.[01] 200(?: [^\r\n]*)?', status):
            raise OSError(errno.EPROTO, 'HTTP proxy did not establish a tunnel')
        return reader, writer
    except BaseException:
        writer.close()
        raise


async def connect_public(name, host_mapped=False, *, ipv4_only=False, upstream=None):
    loop = asyncio.get_running_loop()
    # Some host mappers provide only IPv4 endpoints for this test network.
    # Select that family before DNS and keep it fixed across both attempts.
    family = socket.AF_INET if ipv4_only else socket.AF_UNSPEC
    # Retry transient failures only before acknowledging the tunnel. Once a
    # client has started TLS, never reconnect or replay its bytes.
    deadline = loop.time() + 30
    transient = (errno.ETIMEDOUT, errno.ENETUNREACH, errno.EHOSTUNREACH,
                 errno.ECONNRESET, errno.ECONNABORTED)

    def remaining(seconds):
        left = deadline - loop.time()
        if left <= 0:
            raise asyncio.TimeoutError()
        return min(left, seconds)

    for attempt in range(2):
        timeout = remaining(10)
        try:
            entries = await asyncio.wait_for(
                loop.getaddrinfo(name, 443, family=family,
                                 type=socket.SOCK_STREAM), timeout)
        except (socket.gaierror, asyncio.TimeoutError) as error:
            if attempt or (isinstance(error, socket.gaierror) and error.errno != socket.EAI_AGAIN):
                raise
        else:
            addresses = {entry[4][0] for entry in entries}
            if ipv4_only and any(ipaddress.ip_address(address).version != 4
                                 for address in addresses):
                raise OSError(errno.EACCES, 'Unexpected address family')
            if not addresses or any(not public_ip(address, host_mapped) for address in addresses):
                # Distinguish a fully mapped response from private, empty or
                # mixed answers. Never retry it with a different trust policy.
                if (addresses and not host_mapped and
                        all(not public_ip(a) and public_ip(a, True) for a in addresses)):
                    raise HostMappingRequired(errno.EACCES, 'Host DNS mapping is not enabled')
                raise OSError(errno.EACCES, 'Destination resolved outside the public network')
            # Even in proxy mode reject mixed/private local DNS answers.
            # Do not try direct connections if an explicit proxy fails.
            if upstream is not None:
                return await asyncio.wait_for(connect_via_proxy(name, upstream), remaining(12))
            # Recheck the entire answer on every lookup, and dial only numeric peers.
            peers = sorted(addresses, key=lambda item: (':' in item, item))[:4]
            for index, address in enumerate(peers):
                timeout = remaining(5)
                try:
                    return await asyncio.wait_for(asyncio.open_connection(address, 443), timeout)
                except (OSError, asyncio.TimeoutError) as error:
                    if index + 1 < len(peers):
                        continue
                    if attempt or (not isinstance(error, asyncio.TimeoutError)
                                   and error.errno not in transient):
                        raise
        await asyncio.sleep(remaining(.2))


async def send_reply(writer, status):
    writer.write(f'HTTP/1.1 {status}\r\n\r\n'.encode('ascii'))
    await asyncio.wait_for(writer.drain(), 5)


async def tunnel(source, destination, activity, totals, direction):
    while True:
        block = await source.read(65536)
        if not block:
            if destination.can_write_eof() and not destination.is_closing():
                try:
                    destination.write_eof()
                except OSError as error:
                    # A disconnected peer has already closed its write side.
                    # Do not cancel the other direction at this EOF.
                    if error.errno != errno.ENOTCONN:
                        raise
            return
        totals[direction] += len(block)
        activity.set()
        destination.write(block)
        await asyncio.wait_for(destination.drain(), IDLE_TIMEOUT)


async def wait_for_idle(activity):
    while True:
        activity.clear()
        await asyncio.wait_for(activity.wait(), IDLE_TIMEOUT)


class ConnectProxy:
    def __init__(self, allowed_domains, host_mapped=False, *, ipv4_only=False,
                 session_domains=None, upstream=None):
        self.allowed_domains = allowed_domains
        self.host_mapped = host_mapped
        self.ipv4_only = ipv4_only
        self.session_domains = session_domains
        self.upstream = upstream
        self.clients = set()

    async def handle(self, reader, writer):
        if len(self.clients) >= MAX_CLIENTS:
            print('CONNECT_LIMIT', flush=True)
            writer.close()
            return
        task = asyncio.current_task()
        self.clients.add(task)
        name = None
        remote_writer = None
        totals = [0, 0]
        try:
            header = await asyncio.wait_for(reader.readuntil(b'\r\n\r\n'), 10)
            name = allowed_host(header, self.allowed_domains) if len(header) <= MAX_HEADER else None
            requested = None
            if not name and self.session_domains and len(header) <= MAX_HEADER:
                requested = request_host(header)
            if requested:
                # UI grants are checked only for new tunnels. Never block the
                # asyncio thread on a shared filesystem while streaming media.
                try:
                    extra = await asyncio.wait_for(
                        asyncio.get_running_loop().run_in_executor(None, self.session_domains, requested), 3)
                    if is_allowed(requested, extra):
                        name = requested
                except (OSError, ValueError, asyncio.TimeoutError):
                    pass
            if name is None:
                await send_reply(writer, '403 Forbidden')
                if requested:
                    print('CONNECT_REFUSED', requested, flush=True)
                else:
                    print('CONNECT_REFUSED', flush=True)
                return
            try:
                remote_reader, remote_writer = await connect_public(
                    name, self.host_mapped, ipv4_only=self.ipv4_only, upstream=self.upstream)
            except (OSError, asyncio.TimeoutError) as error:
                await send_reply(writer, '502 Bad Gateway')
                print('CONNECT_UNREACHABLE', name, type(error).__name__,
                      getattr(error, 'errno', None), flush=True)
                return

            await send_reply(writer, '200 Connection Established')
            print('CONNECT_OPEN', name, flush=True)
            activity = asyncio.Event()
            outgoing = asyncio.create_task(tunnel(reader, remote_writer, activity, totals, 0))
            incoming = asyncio.create_task(tunnel(remote_reader, writer, activity, totals, 1))
            transfer = asyncio.gather(outgoing, incoming)
            idle = asyncio.create_task(wait_for_idle(activity))
            try:
                done, _ = await asyncio.wait((transfer, idle),
                                             return_when=asyncio.FIRST_COMPLETED)
                if transfer not in done:
                    idle.result()
                transfer.result()
                print('CONNECT_CLOSED', name, *totals, flush=True)
            finally:
                outgoing.cancel()
                incoming.cancel()
                idle.cancel()
                await asyncio.gather(transfer, outgoing, incoming, idle, return_exceptions=True)
        except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError,
                asyncio.LimitOverrunError) as error:
            if name:
                print('CONNECT_INTERRUPTED', name, type(error).__name__,
                      getattr(error, 'errno', None), *totals, flush=True)
        finally:
            self.clients.remove(task)
            if remote_writer:
                remote_writer.close()
            writer.close()


async def serve(path, seconds, allowed_domains, host_mapped=False, *, ipv4_only=False,
                parent_pipe=None, session_domains=None, upstream=None):
    proxy = ConnectProxy(allowed_domains, host_mapped, ipv4_only=ipv4_only,
                         session_domains=session_domains, upstream=upstream)
    old_mask = os.umask(0o177)
    try:
        server = await asyncio.start_unix_server(
            proxy.handle, path=str(path), limit=MAX_HEADER)
    finally:
        os.umask(old_mask)
    try:
        print('CONNECT_PROXY_READY', path, flush=True)
        if parent_pipe is None:
            await asyncio.sleep(seconds)
        else:
            # The VM launcher holds the only write end. Close all tunnels on
            # EOF even if the launcher itself was killed without cleanup.
            loop = asyncio.get_running_loop()
            stop = asyncio.Event()
            loop.add_reader(parent_pipe, stop.set)
            try:
                await asyncio.wait_for(stop.wait(), seconds)
            except asyncio.TimeoutError:
                pass
            finally:
                loop.remove_reader(parent_pipe)
    finally:
        server.close()
        await server.wait_closed()
        tasks = tuple(proxy.clients)
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        path.unlink(missing_ok=True)


def main(*, session_domains=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--socket', type=Path, required=True)
    parser.add_argument('--seconds', type=int, default=1800)
    parser.add_argument('--parent-pipe', action='store_true',
                        help='stop on launcher stdin EOF, required for extended VM sessions')
    parser.add_argument('--allow', action='append', required=True, metavar='DOMAIN')
    network = parser.add_mutually_exclusive_group()
    network.add_argument('--host-mapped-dns', action='store_true',
                         help='permit benchmark-range DNS mappings provided by the host network')
    network.add_argument('--upstream', type=proxy_endpoint, help='trusted HTTP proxy for CONNECT')
    parser.add_argument('--ipv4-only', action='store_true',
                        help='request and connect only to IPv4 destinations')
    args = parser.parse_args()
    parent_pipe = None
    if args.parent_pipe:
        parent_pipe = sys.stdin.fileno()
        if not stat.S_ISFIFO(os.fstat(parent_pipe).st_mode):
            parser.error('expected a launcher pipe on stdin')
    limit = 8 * 3600 + 120 if args.parent_pipe else 5400
    if not 1 <= args.seconds <= limit:
        parser.error(f'expected a relay lifetime from 1 to {limit} seconds')
    domains = set(domain.lower() for domain in args.allow)
    if any(not re.fullmatch(DOMAIN, domain) for domain in domains):
        parser.error('expected DNS names without schemes, ports or wildcards')
    if (not args.socket.is_absolute() or '..' in args.socket.parts or
            not args.socket.parent.is_dir() or os.path.lexists(args.socket) or
            len(os.fsencode(args.socket)) >= 108):
        parser.error('expected a new absolute Unix socket in an existing directory')
    asyncio.run(serve(args.socket, args.seconds, domains, args.host_mapped_dns,
                      ipv4_only=args.ipv4_only, parent_pipe=parent_pipe,
                      session_domains=session_domains, upstream=args.upstream))


if __name__ == '__main__':
    main()
