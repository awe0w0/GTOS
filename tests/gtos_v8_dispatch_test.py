#!/usr/bin/env python3
"""Compare two V8 dispatch self-tests on a GTOS VM-tracing kernel.

Arguments are OLD_MEDIA OLD_SESSION NEW_MEDIA NEW_SESSION. The media directories
contain identity.json and chrome.debug.elf, sessions are from Self-Test.cmd.
"""
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'gtos_web_vm'))
from web_session import verify_browser_exit


def allocator(media):
    product = json.loads((media / 'identity.json').read_bytes())
    path = media / 'chrome.debug.elf'
    with path.open('rb') as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(2 ** 20), b''):
            digest.update(block)
    if (product['linked_elf']['sha256'] != digest.hexdigest() or
            product['scene'] != 'chromium-browser' or not product['pae']):
        raise ValueError('Unexpected browser or symbols')
    symbols = subprocess.check_output(['/usr/bin/nm', '-SC', '--defined-only', str(path)])
    (start, size), = re.findall(rb'^([0-9a-f]+) ([0-9a-f]+) [Tt] v8::base::OS::Allocate\(void\*, ',
                             symbols, re.M)
    table, = re.findall(rb'^\w+ ([0-9a-f]+) \w v8::base::\(anonymous namespace\)::regions$',
                        symbols, re.M)
    return range(int(start, 16), int(start, 16) + int(size, 16)), int(table, 16)


def count_segments(lines, addresses):
    """Count live 16 KiB mappings per process, excluding other allocators."""
    active = set()
    live, peak = Counter(), Counter()
    for line in lines:
        if line.startswith(b'GTOS VA '):
            _, _, pid, _, pc, _, size, _, alignment, _, handle, _, base, _, status = line.split()
            if int(pc, 16) not in addresses or size != b'00004000' or size != alignment:
                continue
            if int(status, 16) or int(base, 16) % 16384 or not int(handle, 16):
                raise ValueError(line)
            if (pid, handle) in active:
                raise ValueError('Duplicate live mapping')
            active.add((pid, handle))
            live[pid] += 1
            peak[pid] = max(peak[pid], live[pid])
        elif line.startswith(b'GTOS VM TRIM '):
            _, _, _, pid, _, handle, _, retained, _, status = line.split()
            if (pid, handle) in active and not int(status, 16) and int(retained, 16) != 16384:
                active.remove((pid, handle))
                live[pid] -= 1
    return peak, live


class DispatchTest(unittest.TestCase):
    def run_record(self, media, session, expected):
        records = (session / 'web-runs.jsonl').read_bytes().splitlines()
        record, = [row for row in map(json.loads, records) if row['kind'] == 'result']
        self.assertIs(record['ok'], expected)
        self.assertEqual(record['exit_code'], 0 if expected else 1)
        self.assertFalse(record['timed_out'] or record['refused'])
        self.assertTrue(record['verdict']['landlock_ok'])
        self.assertTrue(record['verdict']['group_empty_after_cleanup'])
        output = (session / 'web-child-output-web.raw').read_bytes()
        self.assertIn(b'Chromium started', output)
        lines = (session / 'debugcon.log').read_bytes().splitlines()
        addresses, table_bytes = allocator(media)
        self.assertEqual(table_bytes, 12 * (1024 if expected else 32))
        peak, live = count_segments(lines, addresses)
        self.assertTrue(peak)
        print(media.name, 'peak segments', peak.most_common(3), flush=True)
        return lines, output, peak, live

    def test_before(self):
        lines, output, peak, live = self.run_record(old, original, False)
        self.assertIn(b'V8 javascript OOM', output)
        fault, = [line for line in lines if line.startswith(b'NATIVE USER FAULT ')]
        pid = fault.split()[3].split(b'=')[1]
        self.assertEqual(peak[pid], 32)
        self.assertEqual(live[pid], 32)
        with self.assertRaisesRegex(RuntimeError, 'Browser fault'):
            verify_browser_exit(lines)

    def test_after(self):
        lines, output, peak, _ = self.run_record(new, fixed, True)
        self.assertGreater(max(peak.values()), 32)
        self.assertIn(b'V8 dispatched 40000 functions', output)
        self.assertIn(b'Hacker News visible', output)
        self.assertIn(b'GTOS WEB SMOKE PASS', output)
        self.assertIn(b'CONNECT_OPEN news.ycombinator.com', (fixed / 'connections.log').read_bytes())
        verify_browser_exit(lines)

    def test_released_or_cross_process_segments_do_not_inflate_peak(self):
        entry = b'GTOS VA 01 PC 0100 N 00004000 A 00004000 H 02 B 8000 R 00'
        trim = b'GTOS VM TRIM 01 H 02 N 00000000 R 00'
        pc = range(0x100, 0x110)
        with self.assertRaisesRegex(ValueError, 'Duplicate'):
            count_segments([entry, entry], pc)
        lines = [entry, trim, entry, entry.replace(b'VA 01', b'VA 03'),
                 entry.replace(b'0100', b'0110')]
        self.assertEqual(count_segments(lines, pc)[0], {b'01': 1, b'03': 1})


if __name__ == '__main__':
    old, original, new, fixed = map(Path, sys.argv[1:])
    unittest.main(argv=sys.argv[:1], verbosity=2)
