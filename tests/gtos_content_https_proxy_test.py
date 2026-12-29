import asyncio
import contextlib
import errno
import io
import os
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import gtos_content_https_proxy as proxy


class ConnectRequestTest(unittest.TestCase):
    def test_proxy_is_an_explicit_numeric_http_endpoint(self):
        self.assertEqual(proxy.proxy_endpoint('http://192.168.1.2:8080/'), ('192.168.1.2', 8080))
        for value in ('http://user:pwd@192.168.1.2:80', 'https://192.168.1.2:80',
                      'http://0.0.0.0:80', 'http://proxy.example.com:80',
                      'http://127.0.0.1:0', 'http://127.0.0.1:65536',
                      'http://127.0.0.1:80?test', 'http://127.0.0.1:80\r\n'):
            with self.subTest(value=value), self.assertRaises(ValueError):
                proxy.proxy_endpoint(value)

    def test_web_assets_and_video_subdomains(self):
        sites = Path(proxy.__file__).with_name('gtos_web_vm') / 'sites.txt'
        domains = sites.read_text(encoding='ascii').split()
        self.assertEqual(len(domains), len(set(domains)))
        for name in ('youtube.com', 'www.youtube.com', 'rr2---sn-q4fl6nde.googlevideo.com',
                     'gips2.baidu.com', 'psstatic.cdn.bcebos.com', 'static.char123.com', 'static.jyshare.com'):
            header = f'CONNECT {name}:443 HTTP/1.1\r\n\r\n'.encode()
            self.assertEqual(proxy.allowed_host(header, domains), name)
        for name in ('otheryoutube.com', 'a.googlevideo.com.invalid.net', 'jyshare.com',
                     'unrelated.char123.com', 'other.baidu.com', 'other.cdn.bcebos.com', 'accounts.google.com'):
            header = f'CONNECT {name}:443 HTTP/1.1\r\n\r\n'.encode()
            self.assertIsNone(proxy.allowed_host(header, domains))
        self.assertIsNone(proxy.allowed_host(b'CONNECT youtube.com:80 HTTP/1.1', domains))

    def test_browser_redirects_and_static_hosts_keep_the_https_boundary(self):
        sites = Path(proxy.__file__).with_name('gtos_web_vm') / 'sites.txt'
        domains = set(sites.read_text(encoding='ascii').split())
        for name in ('www.bing.com', 'cn.bing.com', 'r.bing.com', 'th.bing.com',
                     's2.tc.bing.net', 'ts1.tc.mm.bing.net', 'www.wikipedia.org',
                     'zh.wikipedia.org', 'en.wikipedia.org', 'upload.wikimedia.org',
                     'fonts.gstatic.com', 'fonts.googleapis.com'):
            request = f'CONNECT {name}:443 HTTP/1.1\r\n\r\n'.encode()
            self.assertEqual(proxy.allowed_host(request, domains), name)
        for destination in ('cn.bing.com:80', 'cn.bing.com.invalid.org:443',
                            's2.tc.bing.net.example.org:443', 'unrelated.bing.net:443',
                            'other.bing.com:443', 'other.wikipedia.org:443'):
            request = f'CONNECT {destination} HTTP/1.1\r\n\r\n'.encode()
            self.assertIsNone(proxy.allowed_host(request, domains))

    def test_extended_duration_needs_a_launcher_pipe_and_has_a_limit(self):
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            cmd = ['proxy', '--socket', str(Path(directory) / 'sock'),
                   '--allow', 'example.com', '--seconds']
            read_fd, write_fd = os.pipe()
            with os.fdopen(read_fd) as pipe, os.fdopen(write_fd, 'w'), \
                    tempfile.TemporaryFile() as file, contextlib.redirect_stderr(io.StringIO()), \
                    mock.patch.object(proxy, 'serve', new_callable=mock.Mock) as serve, \
                    mock.patch.object(asyncio, 'run'):
                for stdin, extra in [(pipe, ['5401']), (file, ['5401', '--parent-pipe']),
                                     (pipe, ['28921', '--parent-pipe'])]:
                    with mock.patch.object(sys, 'stdin', stdin), \
                            mock.patch.object(sys, 'argv', cmd + extra), self.assertRaises(SystemExit):
                        proxy.main()
                serve.assert_not_called()
                with mock.patch.object(sys, 'stdin', pipe), \
                        mock.patch.object(sys, 'argv', cmd + ['28920', '--parent-pipe']):
                    proxy.main()
                self.assertEqual(serve.call_args.kwargs['parent_pipe'], read_fd)
                self.assertEqual(serve.call_args.args[1], 28920)

    def test_only_https_connect_to_listed_domains(self):
        domains = {'example.com'}
        for hostname in ('example.com', 'MEDIA.EXAMPLE.COM'):
            request = f'CONNECT {hostname}:443 HTTP/1.1\r\n\r\n'.encode()
            self.assertEqual(proxy.allowed_host(request, domains), hostname.lower())
        for invalid in [
                b'CONNECT example.com.invalid.test:443 HTTP/1.1',
                b'CONNECT unrelated-example.com:443 HTTP/1.1',
                b'CONNECT example.com:80 HTTP/1.1',
                b'CONNECT 127.0.0.1:443 HTTP/1.1',
                b'GET https://example.com/ HTTP/1.1']:
            with self.subTest(request=invalid):
                self.assertIsNone(proxy.allowed_host(invalid, domains))

    def test_host_mappings_are_explicit_and_do_not_allow_private_peers(self):
        for address in ('198.18.3.165', '2001:2::3a2'):
            self.assertFalse(proxy.public_ip(address))
            self.assertTrue(proxy.public_ip(address, host_mapped=True))
        for address in ('10.0.0.1', '127.0.0.1', '169.254.169.254',
                        '::ffff:127.0.0.1', '::1', 'ff02::1'):
            self.assertFalse(proxy.public_ip(address, host_mapped=True))


class ConnectProxyTest(unittest.IsolatedAsyncioTestCase):
    async def test_upstream_uses_fresh_connect_preserves_early_data_and_half_close(self):
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            origin_path = str(Path(directory) / 'o')
            relay_path = str(Path(directory) / 'r')
            captured = []

            async def respond(reader, writer):
                try:
                    captured.append(await reader.readuntil(b'\r\n\r\n'))
                    writer.write(b'HTTP/1.1 200 OK\r\n\r\nreply-')
                    await writer.drain()
                    writer.write(await reader.read())
                    await writer.drain()
                finally:
                    writer.close()

            relay = proxy.ConnectProxy({'example.org'}, upstream=('192.168.1.2', 8080))
            origin = await asyncio.start_unix_server(respond, origin_path)
            listener = await asyncio.start_unix_server(relay.handle, relay_path)
            loop = asyncio.get_running_loop()
            dns = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('1.1.1.1', 443))]
            async def local(*args, **kwargs):
                return await asyncio.open_unix_connection(origin_path)

            async with origin, listener:
                with mock.patch.object(loop, 'getaddrinfo', return_value=dns) as lookup, \
                        mock.patch('asyncio.open_connection', side_effect=local) as dial:
                    self.assertIn(b'403', await self.exchange(relay_path, 'other.org', b''))
                    lookup.assert_not_called()
                    dial.assert_not_called()
                    reader, writer = await asyncio.open_unix_connection(relay_path)
                    try:
                        writer.write(b'CONNECT example.org:443 HTTP/1.1\r\nX-Guest: private\r\n\r\npayload')
                        writer.write_eof()
                        self.assertEqual(await asyncio.wait_for(reader.read(), 3),
                                         b'HTTP/1.1 200 Connection Established\r\n\r\nreply-payload')
                    finally:
                        writer.close()
                        await writer.wait_closed()
                    self.assertEqual(captured, [b'CONNECT example.org:443 HTTP/1.1\r\nHost: example.org:443\r\n\r\n'])
                    dial.assert_awaited_once_with('192.168.1.2', 8080, limit=proxy.MAX_HEADER)
                    lookup.return_value = dns + [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('127.0.0.1', 443))]
                    self.assertIn(b'502', await self.exchange(relay_path, 'example.org', b''))
                    self.assertEqual(dial.await_count, 1)

    async def test_failed_proxy_closes_writer_and_never_falls_back_to_direct(self):
        dns = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('1.1.1.1', 443))]
        for reply in (b'HTTP/1.1 407 Proxy Authentication Required\r\n\r\n',
                      b'HTTP/1.1 2000 Bad\r\n\r\n', b'HTTP/1.1 200',
                      b'HTTP/1.1 200 OK\r\nX: ' + b'A' * proxy.MAX_HEADER + b'\r\n\r\n'):
            reader = asyncio.StreamReader(limit=proxy.MAX_HEADER)
            reader.feed_data(reply)
            reader.feed_eof()
            writer = mock.Mock(drain=mock.AsyncMock())
            with mock.patch.object(asyncio.get_running_loop(), 'getaddrinfo', return_value=dns), \
                    mock.patch('asyncio.open_connection', return_value=(reader, writer)) as dial:
                with self.assertRaises(OSError) as failure:
                    await proxy.connect_public('example.org', upstream=('192.168.1.2', 8080))
                self.assertEqual(failure.exception.errno, errno.EPROTO)
                dial.assert_awaited_once_with('192.168.1.2', 8080, limit=proxy.MAX_HEADER)
                writer.close.assert_called_once()

    async def test_cancelling_proxy_handshake_closes_connection(self):
        reader = asyncio.StreamReader()
        request = asyncio.Event()
        writer = mock.Mock(drain=mock.AsyncMock())
        writer.write.side_effect = lambda data: request.set()
        with mock.patch('asyncio.open_connection', return_value=(reader, writer)):
            task = asyncio.create_task(proxy.connect_via_proxy('example.org', ('192.168.1.2', 8080)))
            await asyncio.wait_for(request.wait(), 2)
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task
            writer.close.assert_called_once()

    async def test_session_domains_take_effect_on_new_tunnels_only(self):
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            path = str(Path(directory) / 'r')
            session = mock.Mock(return_value=[])
            relay = proxy.ConnectProxy({'fixed.org'}, session_domains=session)
            listener = await asyncio.start_unix_server(relay.handle, path)
            async with listener:
                # An admitted domain must still go through the existing DNS
                # and numeric peer checks. No external connection is made.
                dns = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('127.0.0.1', 443))]
                with mock.patch.object(asyncio.get_running_loop(), 'getaddrinfo', return_value=dns) as lookup, \
                        mock.patch('asyncio.open_connection') as dial:
                    async def expect(host, status):
                        response = await self.exchange(path, host, b'')
                        self.assertTrue(response.startswith(b'HTTP/1.1 ' + status), response)

                    await expect('fixed.org', b'502')
                    session.assert_not_called()
                    await expect('docs.example.org', b'403')
                    session.return_value = ['example.org']
                    await expect('docs.example.org', b'502')
                    await expect('example.org.bad.org', b'403')
                    await expect('badexample.org', b'403')
                    session.side_effect = ValueError('invalid domain')
                    await expect('docs.example.org', b'403')
                    session.side_effect = OSError('unavailable')
                    await expect('docs.example.org', b'403')
                    await expect('fixed.org', b'502')
                    self.assertEqual(lookup.await_count, 3)
                    dial.assert_not_called()

    async def test_public_mode_checks_all_peers_and_reverts_to_site_list(self):
        from gtos_web_vm.extra_sites import session_domains, set_public_mode
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            root = Path(directory)
            path = str(root / 'r')
            relay = proxy.ConnectProxy({'fixed.org'},
                session_domains=lambda name: session_domains(root, name))
            listener = await asyncio.start_unix_server(relay.handle, path)
            async with listener:
                public = (socket.AF_INET, socket.SOCK_STREAM, 6, '', ('1.1.1.1', 443))
                private = (socket.AF_INET, socket.SOCK_STREAM, 6, '', ('192.168.1.1', 443))
                with mock.patch.object(asyncio.get_running_loop(), 'getaddrinfo',
                                       return_value=[public, private]) as lookup, \
                        mock.patch('asyncio.open_connection') as dial:
                    async def expect(name, status):
                        response = await self.exchange(path, name, b'')
                        self.assertTrue(response.startswith(b'HTTP/1.1 ' + status), response)

                    await expect('docs.python.org', b'403')
                    set_public_mode(root, True)
                    await expect('127.0.0.1', b'403')
                    await expect('host.local', b'403')
                    await expect('docs.python.org', b'502')
                    lookup.assert_awaited_once()
                    dial.assert_not_called()
                    lookup.return_value = [public]
                    dial.side_effect = OSError(errno.EACCES, 'test stops before connect')
                    await expect('docs.python.org', b'502')
                    dial.assert_awaited_once_with('1.1.1.1', 443)
                    set_public_mode(root, False)
                    await expect('docs.python.org', b'403')
                    self.assertEqual(lookup.await_count, 2)
                    set_public_mode(root, True)
                    # The test sandbox disallows creating symlinks. Keep the
                    # real marker bytes but report just that path as a link.
                    with mock.patch.object(Path, 'is_symlink',
                                           lambda p: p.name == 'public-https.enabled'):
                        await expect('docs.python.org', b'403')
                    self.assertEqual(lookup.await_count, 2)

    async def test_launcher_exit_closes_relay_and_pending_clients(self):
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            path = Path(directory) / 'sock'
            read_fd, write_fd = os.pipe()
            with os.fdopen(read_fd) as pipe, os.fdopen(write_fd, 'w') as owner:
                server = asyncio.create_task(proxy.serve(path, 28920, {'example.com'},
                                                        parent_pipe=pipe.fileno()))
                try:
                    for _ in range(200):
                        if path.is_socket() or server.done():
                            break
                        await asyncio.sleep(.01)
                    self.assertFalse(server.done())
                    reader, writer = await asyncio.open_unix_connection(str(path))
                    try:
                        writer.write(b'CONNECT example.com:443 ')
                        await writer.drain()
                        await asyncio.sleep(.05)
                        self.assertFalse(reader.at_eof())
                        owner.close()
                        await asyncio.wait_for(server, 2)
                        self.assertEqual(await asyncio.wait_for(reader.read(), 2), b'')
                        self.assertFalse(path.exists())
                    finally:
                        writer.close()
                        await writer.wait_closed()
                finally:
                    server.cancel()
                    await asyncio.gather(server, return_exceptions=True)

    async def test_explicit_ipv4_mapping_keeps_the_family_across_retries(self):
        loop = asyncio.get_running_loop()
        record = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('198.18.3.165', 443))]
        with mock.patch.object(loop, 'getaddrinfo', return_value=record) as dns, \
                mock.patch('asyncio.open_connection',
                           side_effect=[asyncio.TimeoutError(), ('reader', 'writer')]) as dial:
            connection = await proxy.connect_public('example.com', True, ipv4_only=True)
            self.assertEqual(connection, ('reader', 'writer'))
            self.assertEqual(dns.await_args_list, [mock.call(
                'example.com', 443, family=socket.AF_INET, type=socket.SOCK_STREAM)] * 2)
            self.assertEqual(dial.await_args_list, [mock.call('198.18.3.165', 443)] * 2)

    async def test_ipv4_mode_rejects_unexpected_answers_before_dial(self):
        loop = asyncio.get_running_loop()
        ipv4 = (socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.34', 443))
        private = (socket.AF_INET, socket.SOCK_STREAM, 6, '', ('10.0.0.1', 443))
        ipv6 = (socket.AF_INET6, socket.SOCK_STREAM, 6, '', ('2001:2::1', 443, 0, 0))
        for records in ([], [ipv4, private], [ipv4, ipv6], [ipv6]):
            with mock.patch.object(loop, 'getaddrinfo', return_value=records) as dns, \
                    mock.patch('asyncio.open_connection') as dial:
                with self.assertRaises(PermissionError):
                    await proxy.connect_public('example.com', True, ipv4_only=True)
                dns.assert_awaited_once()
                dial.assert_not_called()

    async def test_temporary_lookup_and_connect_failures_recover(self):
        loop = asyncio.get_running_loop()
        first = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.34', 443))]
        second = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.35', 443))]
        for lookup, attempts in [
                (socket.gaierror(socket.EAI_AGAIN, 'temporary'), [('93.184.216.35', 443)]),
                (first, [('93.184.216.34', 443), ('93.184.216.35', 443)])]:
            values = [asyncio.TimeoutError(), ('reader', 'writer')][-len(attempts):]
            with mock.patch.object(loop, 'getaddrinfo', side_effect=[lookup, second]), \
                    mock.patch('asyncio.open_connection', side_effect=values) as dial:
                self.assertEqual(await proxy.connect_public('example.com'), ('reader', 'writer'))
                self.assertEqual(dial.await_args_list, [mock.call(*args) for args in attempts])

    async def test_retry_rejects_a_new_private_answer(self):
        loop = asyncio.get_running_loop()
        first = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.34', 443))]
        second = first + [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('127.0.0.1', 443))]
        with mock.patch.object(loop, 'getaddrinfo', side_effect=[first, second]), \
                mock.patch('asyncio.open_connection', side_effect=asyncio.TimeoutError) as dial:
            with self.assertRaises(OSError) as failure:
                await proxy.connect_public('example.com')
            self.assertEqual(failure.exception.errno, errno.EACCES)
            dial.assert_awaited_once_with('93.184.216.34', 443)

    async def test_dial_retry_is_bounded_and_preserves_error(self):
        loop = asyncio.get_running_loop()
        records = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.34', 443))]
        for code, count in ((errno.EMFILE, 1), (errno.ECONNREFUSED, 1), (errno.ETIMEDOUT, 2)):
            with mock.patch.object(loop, 'getaddrinfo', return_value=records) as dns, \
                    mock.patch('asyncio.open_connection', side_effect=OSError(code, 'failed')) as dial:
                with self.assertRaises(OSError) as failure:
                    await proxy.connect_public('example.com')
                self.assertEqual(failure.exception.errno, code)
                self.assertEqual(dial.await_count, count)
                self.assertEqual(dns.await_count, count)

    async def test_half_close_after_disconnection_keeps_transferred_data(self):
        for code in (errno.ENOTCONN, errno.EIO):
            with self.subTest(errno=code):
                source = asyncio.StreamReader()
                source.feed_data(b'data')
                source.feed_eof()
                destination = mock.create_autospec(asyncio.StreamWriter, instance=True)
                destination.can_write_eof.return_value = True
                destination.is_closing.return_value = False
                destination.write_eof.side_effect = OSError(code, 'shutdown')
                totals = [0, 0]
                transfer = proxy.tunnel(source, destination, asyncio.Event(), totals, 1)
                if code == errno.ENOTCONN:
                    await transfer
                else:
                    with self.assertRaises(OSError) as failure:
                        await transfer
                    self.assertEqual(failure.exception.errno, code)
                destination.write.assert_called_once_with(b'data')
                destination.drain.assert_awaited_once()
                self.assertEqual(totals, [0, 4])

    async def test_private_dns_answer_never_connects(self):
        loop = asyncio.get_running_loop()
        addresses = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('127.0.0.1', 443)),
                     (socket.AF_INET, socket.SOCK_STREAM, 6, '', ('93.184.216.34', 443))]
        with mock.patch.object(loop, 'getaddrinfo', return_value=addresses), \
                mock.patch('asyncio.open_connection') as connect:
            with self.assertRaises(OSError):
                await proxy.connect_public('example.com')
            connect.assert_not_called()

    async def test_proxy_relays_both_directions_and_refuses_other_destinations(self):
        relay = proxy.ConnectProxy({'example.com'})

        async def respond(reader, writer):
            try:
                request = await reader.readexactly(4)
                writer.write(request[::-1])
                await writer.drain()
            finally:
                writer.close()

        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            origin_path = str(Path(directory) / 'o')
            relay_path = str(Path(directory) / 'r')
            origin = await asyncio.start_unix_server(respond, origin_path)
            listener = await asyncio.start_unix_server(relay.handle, relay_path)

            async def connect_local(name, host_mapped, *, ipv4_only, upstream=None):
                self.assertFalse(ipv4_only)
                return await asyncio.open_unix_connection(origin_path)

            async with origin, listener:
                with mock.patch.object(proxy, 'connect_public',
                                       side_effect=connect_local) as connect:
                    reply = await self.exchange(relay_path, 'outside.example', b'')
                    self.assertEqual(reply, b'HTTP/1.1 403 Forbidden\r\n\r\n')
                    connect.assert_not_called()
                    reply = await self.exchange(relay_path, 'example.com', b'\x01abc')
                    self.assertEqual(reply, b'HTTP/1.1 200 Connection Established\r\n\r\ncba\x01')
                    connect.assert_awaited_once_with('example.com', False, ipv4_only=False, upstream=None)

    async def exchange(self, path, name, payload):
        reader, writer = await asyncio.open_unix_connection(path)
        try:
            writer.write(f'CONNECT {name}:443 HTTP/1.1\r\n\r\n'.encode() + payload)
            await writer.drain()
            writer.write_eof()
            return await asyncio.wait_for(reader.read(), 4)
        finally:
            writer.close()
            await writer.wait_closed()

    async def test_only_fully_mapped_answers_suggest_host_dns(self):
        relay = proxy.ConnectProxy({'example.com'})
        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            path = str(Path(directory) / 'r')
            async with await asyncio.start_unix_server(relay.handle, path):
                mapped = '198.18.0.2'
                for ips, hint in [([mapped], True), ([mapped, '198.19.0.3'], True),
                                  ([mapped, '10.0.0.1'], False), ([mapped, '1.1.1.1'], False),
                                  (['127.0.0.1'], False), ([], False)]:
                    answers = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', (ip, 443)) for ip in ips]
                    with self.subTest(ips=ips), contextlib.redirect_stdout(io.StringIO()) as output, \
                            mock.patch.object(asyncio.get_running_loop(), 'getaddrinfo',
                                              return_value=answers), \
                            mock.patch('asyncio.open_connection') as dial:
                        self.assertEqual(await self.exchange(path, 'example.com', b''),
                                         b'HTTP/1.1 502 Bad Gateway\r\n\r\n')
                        dial.assert_not_called()
                        self.assertEqual('CONNECT_UNREACHABLE example.com HostMappingRequired 13'
                                         in output.getvalue().splitlines(), hint)

    async def test_saturated_listener_recovers_after_disconnect(self):
        relay = proxy.ConnectProxy({'example.com'})
        self.assertEqual(proxy.MAX_CLIENTS, 128)

        async def wait_count(count):
            for _ in range(200):
                if len(relay.clients) == count:
                    return
                await asyncio.sleep(.01)
            self.fail(f'{len(relay.clients)} clients, expected {count}')

        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            path = str(Path(directory) / 'r')
            listener = await asyncio.start_unix_server(relay.handle, path)
            peers = []
            async with listener:
                try:
                    for _ in range(proxy.MAX_CLIENTS):
                        peers.append(await asyncio.open_unix_connection(path))
                    await wait_count(proxy.MAX_CLIENTS)
                    reader, writer = await asyncio.open_unix_connection(path)
                    peers.append((reader, writer))
                    self.assertEqual(await asyncio.wait_for(reader.read(1), 2), b'')
                    await wait_count(proxy.MAX_CLIENTS)
                    peers[0][1].close()
                    await peers[0][1].wait_closed()
                    await wait_count(proxy.MAX_CLIENTS - 1)
                    # This request must reach the normal host policy again.
                    reply = await self.exchange(path, 'outside.example', b'')
                    self.assertEqual(reply, b'HTTP/1.1 403 Forbidden\r\n\r\n')
                finally:
                    for _, writer in peers:
                        writer.close()
                        await writer.wait_closed()
                await wait_count(0)

    async def test_continuous_download_survives_an_idle_upload(self):
        relay = proxy.ConnectProxy({'example.com'}, ipv4_only=True)

        async def stream_video(reader, writer):
            try:
                await reader.readexactly(3)
                for _ in range(12):
                    writer.write(b'frame')
                    await writer.drain()
                    await asyncio.sleep(.08)
            finally:
                writer.close()

        with tempfile.TemporaryDirectory(prefix='cx') as directory:
            origin_path = str(Path(directory) / 'o')
            relay_path = str(Path(directory) / 'r')
            origin = await asyncio.start_unix_server(stream_video, origin_path)
            listener = await asyncio.start_unix_server(relay.handle, relay_path)

            async def connect_local(name, host_mapped, *, ipv4_only, upstream=None):
                self.assertTrue(ipv4_only)
                return await asyncio.open_unix_connection(origin_path)

            async with origin, listener:
                with mock.patch.object(proxy, 'connect_public', side_effect=connect_local), \
                        mock.patch.object(proxy, 'IDLE_TIMEOUT', .4):
                    reader, writer = await asyncio.open_unix_connection(relay_path)
                    try:
                        writer.write(b'CONNECT example.com:443 HTTP/1.1\r\n\r\nGET')
                        await writer.drain()
                        self.assertEqual(await reader.readuntil(b'\r\n\r\n'),
                                         b'HTTP/1.1 200 Connection Established\r\n\r\n')
                        data = await asyncio.wait_for(reader.readexactly(60), 4)
                        self.assertEqual(data, b'frame' * 12)
                    finally:
                        writer.close()
                        await writer.wait_closed()


if __name__ == '__main__':
    unittest.main()
