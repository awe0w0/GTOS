"""Verify the saved mixed browsing run and summarise pauses without restarting a VM.

Run in the unpacked kit with its Python and Pillow. The session file must
still point to the same kit and its original logs.
"""
import csv
import json
import math
from pathlib import Path
import runpy
import statistics
import sys

from PIL import Image


live = runpy.run_path(str(Path(__file__).with_name('gtos_web_tabs_live.py')))
SITES = tuple(live['PAGES'])
ROUNDS = live['SOAK_ROUNDS']
INTERVAL = 50
BLOCK = INTERVAL * len(SITES)


def distribution(samples):
    ordered = sorted(samples)
    n = len(ordered)
    return (statistics.median(ordered), ordered[math.ceil(n * .95) - 1],
            ordered[math.ceil(n * .99) - 1], ordered[-1], sum(t > 1000 for t in ordered))


def parse_reloads(lines):
    rows = []
    for i, line in enumerate(lines, 1):
        index, *times = line.split()
        seconds = [float(t) for t in times]
        if (int(index) != i * INTERVAL or len(seconds) != 3
                or not all(0 < t <= 46 for t in seconds)):
            raise ValueError('Invalid reload record: ' + line)
        rows.append(tuple(round(1000 * t) for t in seconds))
    if len(rows) * INTERVAL != ROUNDS:
        raise ValueError('Missing or extra reload records')
    return rows


def image_at(output, name):
    with Image.open(output / (name + '.png')) as image:
        if image.size != (800, 600):
            raise ValueError('Unexpected desktop size: ' + name)
        return image.convert('RGB')


def check_capture(image, interval):
    def site(name, expected):
        if live['visible'](image(name)) != expected:
            raise ValueError('Unexpected tab: ' + name)

    for name in SITES:
        for frame in ('first-', 'steady-'):
            site(frame + name, name)
        for index in range(0, interval, INTERVAL):
            site('switch-%d-%s' % (index, name), name)
    for index in range(INTERVAL, interval + 1, INTERVAL):
        if not live['new_tab_surface'](image('new-%d' % index)):
            raise ValueError('New tab not visible at %d' % index)
        for state, rgb in [('loaded', (0, 128, 128)), ('changed', (0, 255, 0)),
                           ('reloaded', (0, 128, 128))]:
            name = '%s-%d' % (state, index)
            sample = image(name).crop((410, 350, 585, 440))
            if sample.getextrema() != tuple((v, v) for v in rgb):
                raise ValueError('Unexpected click or reload state: ' + name)
        site('closed-%d' % index, SITES[-1])
    for name in SITES:
        site('switch-%d-%s' % (interval - 1, name), name)
    for i in range(len(SITES) - 1, 0, -1):
        site('closed-' + SITES[i], SITES[i - 1])


def replay(output):
    session = Path((output / 'session.txt').read_text(encoding='utf-8').strip()).resolve()
    if session.parent != Path.cwd() / 'sessions':
        raise ValueError('Run from the kit that recorded the session')
    samples = live['check_session'](session, output, ROUNDS)
    debug = (session / 'debugcon.log').read_bytes().splitlines()
    relay = (session / 'connections.log').read_bytes().splitlines()
    live['check_connections'](debug, relay)
    argv = json.loads((session / 'argv.json').read_bytes())
    if (argv[argv.index('-m') + 1] != '8192M' or argv[argv.index('-smp') + 1] != '8'
            or not any('nvme,drive=content-assets' in arg for arg in argv)):
        raise ValueError('Unexpected VM configuration')
    rows = parse_reloads((output / 'reload.tsv').read_text(encoding='ascii').splitlines())
    check_capture(lambda name: image_at(output, name), ROUNDS)
    half = len(samples) // 2
    print('group n median_ms p95_ms p99_ms max_ms over_1000_ms', file=sys.stderr)
    for label, values in [('all', samples), ('first half', samples[:half]),
                          ('second half', samples[half:])]:
        print(label, len(values), *distribution(values), file=sys.stderr)
    table = csv.writer(sys.stdout, lineterminator='\n')
    table.writerow(['first_switch', 'last_switch', 'median_ms', 'p95_ms', 'p99_ms',
                    'max_ms', 'over_1000_ms', 'new_tab_ms', 'reload_ms', 'close_ms'])
    for i, times in enumerate(rows):
        start = i * BLOCK
        end = start + BLOCK
        table.writerow([start + 1, end, *distribution(samples[start:end]), *times])


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('Usage: gtos_web_soak_replay.py MIXED_OUTPUT')
    replay(Path(sys.argv[1]))
