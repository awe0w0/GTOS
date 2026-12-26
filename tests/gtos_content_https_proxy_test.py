import asyncio
import errno
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import gtos_content_https_proxy as proxy


class ConnectRequestTest(unittest.TestCase):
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

            async def connect_local(name, host_mapped, *, ipv4_only):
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
                    connect.assert_awaited_once_with('example.com', False, ipv4_only=False)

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

    async def test_saturated_listener_recovers_after_disconnect(self):
        relay = proxy.ConnectProxy({'example.com'})
        self.assertEqual(proxy.MAX_CLIENTS, 32)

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

            async def connect_local(name, host_mapped, *, ipv4_only):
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
