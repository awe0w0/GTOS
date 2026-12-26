#!/usr/bin/env python3
"""Replay a captured GTOS Chromium web session. Usage: RUN_DIR MEDIA_DIR CYCLES.

Checks the QMP input sequence against the frame observer's per-switch samples
and the guest's final counters. Website and movie screenshots require review.
"""

from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
import sys
import unittest


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def distribution(times):
    ordered = sorted(times)
    return dict(count=len(times), median_ms=round(statistics.median(times), 3),
                p95_ms=ordered[math.ceil(.95 * len(times)) - 1],
                max_ms=ordered[-1], over_1s=sum(ms > 1000 for ms in times))


def check_switches(rows, actions, cycles):
    expected = []
    keys = []

    def batch(label, tabs):
        expected.extend((label, tab) for tab in tabs)
        keys.extend(tabs)

    batch('before', '12' * 10)
    for index in range(cycles):
        batch('three-%d' % index, '1232' * 15)
        keys.append('3')  # select the news tab before closing it
        batch('pair-%d' % index, '12' * 20)
    batch('after', '12' * 10)
    if [(seq, tab) for seq, tab, _ in rows] != expected:
        raise ValueError('missing or out-of-order switch')
    actual = [k[1] for k in actions if len(k) == 2 and k[0] == 'ctrl' and k[1].isdigit()]
    if actual != keys:
        raise ValueError('QMP switch sequence differs')
    for _, _, ms in rows:
        if type(ms) not in (float, int) or not math.isfinite(ms) or ms <= 0:
            raise ValueError('invalid visible-frame latency')


class BrowserSoak(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.result = json.loads((root / 'result.json').read_text())
        cls.debug = (root / 'debugcon.log').read_text(errors='replace')
        cls.browse = cls.result['browsing']
        cls.actions = [a['key'] for a in cls.result['actions'] if 'key' in a]

    def test_image_and_machine(self):
        run = self.result
        self.assertIs(run['ok'], True)
        self.assertEqual(run['media']['target'], '//chrome:chrome')
        for field, name in [('identity', 'identity.json'), ('iso', 'GTOS-chromium-browser.iso'),
                            ('disk', 'assets.img'), ('packaged_elf', 'chrome.elf')]:
            self.assertEqual(digest(media / name), run['media'][field + '_sha256'])
        cmd = json.loads((root / 'actual-command.json').read_text())
        self.assertEqual(cmd[cmd.index('-smp') + 1], '8')
        self.assertEqual(run['response']['hardware']['vcpus'], 8)
        self.assertEqual(run['qemu_memory']['base-memory'], 8 << 30)
        self.assertEqual(run['storage_transport'], 'nvme')
        self.assertIn('snapshot=on', cmd[cmd.index('-drive') + 1])
        self.assertIn('restrict=on', cmd[cmd.index('-netdev') + 1])

    def test_history_game_and_news(self):
        for key in ('history_back', 'history_forward'):
            self.assertIs(self.result['public_blog'][key], True)
        captures = self.result['observations']

        def frame(label):
            value = digest(root / (label + '.png'))
            self.assertEqual(value, captures[label]['sha256'])
            return value

        self.assertNotEqual(frame('2048-key-before'), frame('2048-key-after'))
        counts = Counter(tuple(k) for k in self.actions)
        self.assertEqual(counts['ctrl', 'r'], (cycles + 1) // 2)
        self.assertEqual(counts['ctrl', 'home'], cycles)
        self.assertEqual(counts['ctrl', 'w'], counts['ctrl', 't'] + 1)
        for i in range(cycles):
            label = 'news-%d' % i
            self.assertNotEqual(frame(label), frame(label + '-scroll'))
            frame(label + '-top')
            frame(label + '-close')
            if i % 2 == 0:
                frame(label + '-restored')

    def test_all_switches(self):
        def records(name):
            return [json.loads(line) for line in (root / (name + '.jsonl')).read_text().splitlines()]

        self.assertEqual(self.browse['failures'], [])
        checkpoints = records('checkpoints')
        self.assertEqual(checkpoints, self.browse['checkpoints'])
        self.assertEqual(checkpoints[0]['label'], 'launched')
        self.assertEqual(checkpoints[-1]['label'], 'closed')
        self.assertTrue(all(c['nfail'] == 0 for c in checkpoints))
        self.assertTrue(all(a['at'] < b['at'] for a, b in zip(checkpoints, checkpoints[1:])))
        rows = records('switches')
        self.assertEqual(rows, self.browse['switches'])
        check_switches(rows, self.actions, cycles)
        times = [ms for _, _, ms in rows]
        print(json.dumps(dict(seconds=checkpoints[-1]['seconds'], total=distribution(times),
                              first=distribution(times[:100]), last=distribution(times[-100:]))))

    def test_latency_statistics(self):
        self.assertEqual(distribution(list(range(1000, 980, -1))),
                         dict(count=20, median_ms=990.5, p95_ms=999, max_ms=1000, over_1s=0))
        self.assertEqual(distribution([1001])['over_1s'], 1)

    def test_reject_partial_or_invalid_trace(self):
        rows = self.browse['switches']
        for bad in (rows[:-1], [rows[0]] + rows[:-1], rows[1::-1] + rows[2:]):
            with self.assertRaisesRegex(ValueError, 'switch'):
                check_switches(bad, self.actions, cycles)
        for ms in (0, -1, float('nan'), float('inf')):
            with self.assertRaisesRegex(ValueError, 'latency'):
                check_switches([rows[0][:2] + [ms]] + rows[1:], self.actions, cycles)
        with self.assertRaisesRegex(ValueError, 'QMP'):
            check_switches(rows, self.actions + [['ctrl', '3']], cycles)

    def test_guest_reaped(self):
        def counter(label):
            matches = re.findall('^' + label + r' ([0-9A-F]{8})$', self.debug, re.M)
            self.assertEqual(len(matches), 1, label)
            return int(matches[0], 16)

        self.assertNotRegex(self.debug, r'USER FAULT|:FATAL:|Check failed|Unable to compute QuotaSettings')
        self.assertIn('CHROMIUM BROWSER CLEANUP PASS', self.debug.splitlines())
        self.assertGreater(counter('CHROMIUM BROWSER CPL3'), 0)
        self.assertGreater(counter('CHROMIUM PROFILE SPACE QUERIES'), 0)
        self.assertGreater(counter('CONTENT TCP OPENED'), 0)
        for label in ('CHROMIUM BROWSER EXIT', 'CONTENT AP FAILURES', 'CONTENT TCP LIMIT HITS',
                      'CONTENT TCP HANDLES AFTER REAP', 'CONTENT SHELL SLOTS AFTER REAP',
                      'CONTENT EVENT OBJECTS AFTER REAP', 'CONTENT EVENT HANDLES AFTER REAP'):
            self.assertEqual(counter(label), 0, label)
        for start, end in [('TASKS CREATED', 'TASKS RETIRED'), ('FREE BASELINE', 'FREE AFTER REAP')]:
            value = counter('CONTENT SHELL ' + start)
            self.assertGreater(value, 0)
            self.assertEqual(value, counter('CONTENT SHELL ' + end))
            self.assertEqual(value, self.result['cleanup'][start.lower().replace(' ', '_')])


if __name__ == '__main__':
    root, media = map(Path, sys.argv[1:3])
    cycles = int(sys.argv[3])
    if cycles <= 0:
        raise SystemExit('Expected a positive number of news-tab cycles')
    unittest.main(argv=sys.argv[:1], verbosity=2)
