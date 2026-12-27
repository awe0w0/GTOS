"""Check the W3C WebM samples from the 800x600 GTOS desktop with Pillow.

Run with the Windows kit Python. A change of the clock, buffering spinner,
pointer or player controls alone must never count as a new movie scene.
The frame times below belong to this workload, not a minimum frame rate.
"""
from pathlib import Path
import sys
import unittest

from PIL import Image, ImageChops


def picture(path):
    with Image.open(path) as frame:
        if frame.size != (800, 600):
            raise ValueError('Expected the 800x600 GTOS desktop')
        # Side strips within the decoded 448x194 image. The buffering panel,
        # time and playback controls occupy the centre and bottom.
        return tuple(frame.crop((x, 333, x + 56, 430)).convert('L') for x in (230, 600))


def scene_changed(before, after):
    for a, b in zip(before, after):
        changed = ImageChops.difference(a, b).histogram()
        if sum(changed[16:]) < a.width * a.height // 10:
            return False
    return True


def changes(frames):
    return sum(scene_changed(a, b) for a, b in zip(frames, frames[1:]))


class WebmReplay(unittest.TestCase):
    def test_buffering_counterexample(self):
        paths = [buffering / ('w3c-video-%d.png' % i) for i in range(30, 51, 5)]
        self.assertGreater(len({p.read_bytes() for p in paths}), 1)
        self.assertEqual(changes([picture(p) for p in paths]), 0)

    def test_before_switch(self):
        frames = [picture(played / ('webm-%d.png' % i)) for i in (35, 40, 45, 50, 60, 75, 90)]
        self.assertGreaterEqual(changes(frames), 3)
        self.assertEqual(changes([frames[0]] * len(frames)), 0)

    def test_after_switch(self):
        frames = [picture(played / ('webm-%s.png' % i)) for i in ('return', '95', '100', '105')]
        self.assertGreaterEqual(changes(frames), 1)

    def test_stopped_at_end(self):
        frames = [picture(played / ('webm-%d.png' % i)) for i in range(120, 181, 10)]
        self.assertEqual(changes(frames), 0)


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('Usage: gtos_web_media_replay.py PLAYED_DIR BUFFERING_DIR')
    played, buffering = map(Path, sys.argv[1:])
    unittest.main(argv=sys.argv[:1], verbosity=2)
