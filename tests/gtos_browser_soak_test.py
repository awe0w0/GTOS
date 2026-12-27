#!/usr/bin/env python3
"""Replay a captured GTOS Chromium web session. Usage: RUN_DIR MEDIA_DIR CYCLES.

Checks the QMP input sequence against the frame observer's per-switch samples
and the guest's final counters. Website and movie screenshots require review.
"""

from collections import Counter
import hashlib
import itertools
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


def check_news(actions, cycles):
    """Each tab must show one scroll, a return to the top and one close."""
    events = []
    started = False
    for action in actions:
        if 'address_submitted' in action:
            if action['address_submitted'] == 'https://news.ycombinator.com/':
                events.append('submitted')
                started = True
            elif started:
                raise ValueError('unexpected URL during news test')
        key = '+'.join(action.get('key', []))
        if started and key in ('pgdn', 'ctrl+home', 'ctrl+w', 'ctrl+r', 'ctrl+t'):
            events.append(key)
    expected = []
    for index in range(cycles):
        if index:
            expected.append('ctrl+t')
        expected.extend(['submitted', 'pgdn', 'ctrl+home'])
        if index % 2 == 0:
            expected.append('ctrl+r')
        expected.append('ctrl+w')
    expected.extend(['ctrl+w', 'ctrl+w'])  # game, then the last tab
    if events != expected:
        raise ValueError('missing, repeated or out-of-order news operation')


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


def check_batches(rows, transcript):
    """Compare the observer's unrounded batch times with the recorded samples."""
    summaries = [line.split() for line in transcript if line.startswith('WARM ')]
    batches = itertools.groupby(rows, key=lambda row: row[0])
    for batch, summary in itertools.zip_longest(batches, summaries):
        if not batch or not summary or len(summary) != 6:
            raise ValueError('missing or malformed batch')
        label, samples = batch
        stats = distribution([ms for _, _, ms in samples])
        if summary[1] != label or int(summary[2]) != stats['count']:
            raise ValueError('wrong batch identity or size')
        # Each visible frame was recorded to 0.001 ms. The median of an
        # even-sized group is rounded a second time.
        for key, seconds in zip(('median_ms', 'p95_ms', 'max_ms'), summary[3:]):
            if not math.isclose(stats[key], float(seconds) * 1000, rel_tol=0, abs_tol=.001001):
                raise ValueError('inconsistent batch timing for ' + label)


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
        check_news(self.result['actions'], cycles)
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
        if 'film-closed' in [row['label'] for row in self.browse['checkpoints']]:
            self.assertEqual(counts['spc',], 1)
            self.assertEqual(counts['pgdn',], cycles + 3)
            for label in ('baidu', 'bilibili', 'w3'):
                for suffix in ('-70', '-scroll', '-return'):
                    frame(label + suffix)
            # Differing frames alone cannot establish successful video decode.
            videos = [frame('w3c-video-%d' % sec) for sec in range(30, 51, 5)]
            self.assertGreater(len(set(videos)), 1)
        for i in range(cycles):
            label = 'news-%d' % i
            self.assertNotEqual(frame(label), frame(label + '-scroll'))
            frame(label + '-top')
            frame(label + '-close')
            if i % 2 == 0:
                frame(label + '-restored')

    def test_reject_skipped_or_repeated_scroll(self):
        actions = self.result['actions']
        last = max(i for i, row in enumerate(actions) if row.get('key') == ['pgdn'])
        for replacement in ([], [actions[last]] * 2, [{'key': ['ctrl', 'home']}, actions[last]]):
            with self.assertRaisesRegex(ValueError, 'news operation'):
                check_news(actions[:last] + replacement + actions[last + 1:], cycles)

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

    def test_sampled_frames_and_raw_batches(self):
        logs = list((root / 'logs').glob('child-output-*.raw'))
        self.assertEqual(len(logs), 1)
        transcript = logs[0].read_text(errors='replace').splitlines()
        rows = self.browse['switches']
        check_switches(rows, self.actions, cycles)
        check_batches(rows, transcript)
        for label, group in itertools.groupby(rows, key=lambda row: row[0]):
            samples = list(group)
            width = 4 if label.startswith('three-') else 2
            for i in (*range(width), *range(len(samples) - width, len(samples))):
                frame = '%s-%02d-%s' % (label, i, samples[i][1])
                self.assertEqual(digest(root / (frame + '.png')),
                                 self.result['observations'][frame]['sha256'], frame)

    def test_bad_batch_cannot_hide_a_long_pause(self):
        rows = [('test', '1', 220.000), ('test', '2', 1820.000)]
        good = 'WARM test 2 1.020 1.820 1.820'
        check_batches(rows, [good])
        for bad in ([], [good, good], [good.replace('1.820', '0.220')],
                    [good.replace('1.020', 'nan')], [good.replace('test', 'other')],
                    ['WARM test 1 1.020 1.820 1.820']):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, 'batch'):
                check_batches(rows, bad)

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
        self.check_cleanup(self.debug)

    def test_reject_silent_fallback_to_boot_cpu(self):
        for label in ('CONTENT AP USER ENTRIES', 'CONTENT AP EXECUTED CPU MASK',
                      'CONTENT AP SCHEDULER WORKERS', 'WORKER VERIFIED CPUS'):
            with self.subTest(label=label), self.assertRaises(AssertionError):
                self.check_cleanup(re.sub('^' + label + ' [0-9A-F]{8}$', label + ' 00000000',
                                          self.debug, flags=re.M))

    def test_reject_renderer_fault_even_if_browser_exits_normally(self):
        for problem in ('V8 javascript OOM (CALL_AND_RETRY_LAST)', 'V8 process OOM (Zone)',
                        'GTOS Mojo frame exceeds the channel budget: 33554433',
                        'GTOS Mojo outgoing queue exhausted admitting 256 bytes',
                        'GTOS CONTENT HEAP FAIL',
                        'Native thread creation returned 11 for requested stack size 245760',
                        'NATIVE USER FAULT id=00000134 vector=0000000D'):
            with self.subTest(problem=problem), self.assertRaises(AssertionError):
                self.check_cleanup(problem + '\n' + self.debug)
        if 'CONTENT HIGH FREE BASELINE ' in self.debug:
            for counter in ('BASELINE', 'AFTER REAP'):
                with self.subTest(missing=counter), self.assertRaises(AssertionError):
                    self.check_cleanup(self.debug.replace('CONTENT HIGH FREE ' + counter, 'missing'))
            with self.assertRaises(AssertionError):
                self.check_cleanup(re.sub('CONTENT HIGH FREE AFTER REAP [0-9A-F]{8}',
                                          'CONTENT HIGH FREE AFTER REAP 00000000', self.debug))

    def test_reject_event_exhaustion_before_cleanup(self):
        if 'CHROMIUM EVENT OBJECT LIMIT ' in self.debug:
            for value in ('00000001', '', '00000000\nCONTENT EVENT LIMIT HITS 00000000'):
                with self.subTest(value=value), self.assertRaises(AssertionError):
                    self.check_cleanup(self.debug.replace('CONTENT EVENT LIMIT HITS 00000000',
                                                          'CONTENT EVENT LIMIT HITS ' + value))
        else:
            with self.assertRaises(AssertionError):
                self.check_cleanup('CONTENT EVENT LIMIT HITS 00000001\n' + self.debug)

    def check_cleanup(self, debug):
        def counter(label):
            matches = re.findall('^' + label + r' ([0-9A-F]{8})$', debug, re.M)
            self.assertEqual(len(matches), 1, label)
            return int(matches[0], 16)

        self.assertNotRegex(debug, r'USER FAULT|:FATAL:|Check failed|Unable to compute QuotaSettings'
                                   r'|CONTENT SHELL FAULT|GTOS CONTENT HEAP FAIL|V8 (javascript|process) OOM'
                                   r'|Native thread creation returned '
                                   r'|GTOS Mojo (frame exceeds the channel budget|outgoing queue exhausted)')
        self.assertEqual(debug.splitlines()[-1], 'CHROMIUM BROWSER CLEANUP PASS')
        self.assertGreater(counter('CHROMIUM BROWSER CPL3'), 0)
        self.assertGreater(counter('CHROMIUM PROFILE SPACE QUERIES'), 0)
        self.assertGreater(counter('CONTENT TCP OPENED'), 0)
        self.assertNotIn('CONTENT AP SCHEDULER UNAVAILABLE', debug)
        self.assertEqual(counter('WORKER VERIFIED CPUS'), 7)
        self.assertEqual(counter('CONTENT AP SCHEDULER WORKERS'), 7)
        self.assertEqual(counter('CONTENT AP EXECUTED CPU MASK'), 0xfe)
        entries = [counter('CONTENT AP SLOT %08X APIC %08X USER ENTRIES' % (i, i)) for i in range(1, 8)]
        self.assertGreater(min(entries), 0)
        self.assertEqual(sum(entries), counter('CONTENT AP USER ENTRIES'))
        if 'CHROMIUM TASK SLOT LIMIT ' in debug:
            self.assertGreater(counter('CONTENT TASK PEAK SLOTS'), 0)
            self.assertLessEqual(counter('CONTENT TASK PEAK SLOTS'), counter('CHROMIUM TASK SLOT LIMIT'))
            for name in ('CONTENT TASK SLOT LIMIT HITS', 'CONTENT PROCESS THREAD LIMIT HITS',
                         'CONTENT SCHEDULER REFUSALS'):
                self.assertEqual(counter(name), 0, name)
        if 'CHROMIUM EVENT ' in debug or 'CONTENT EVENT LIMIT HITS ' in debug:
            self.assertEqual(counter('CONTENT EVENT LIMIT HITS'), 0)
            for name in ('OBJECT', 'HANDLE'):
                peak = counter('CONTENT EVENT PEAK ' + name + 'S')
                self.assertGreater(peak, 0)
                self.assertLessEqual(peak, counter('CHROMIUM EVENT ' + name + ' LIMIT'))
        if 'CHROMIUM RENDERER RUNTIME PAGES ' in debug or 'CONTENT HIGH FREE ' in debug:
            high = counter('CONTENT HIGH FREE BASELINE')
            self.assertGreater(high, 0)
            self.assertEqual(high, counter('CONTENT HIGH FREE AFTER REAP'))
        for label in ('CHROMIUM BROWSER EXIT', 'CONTENT AP FAULTS', 'CONTENT AP FAILURES', 'CONTENT TCP LIMIT HITS',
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
