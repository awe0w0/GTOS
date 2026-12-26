#!/usr/bin/env python3
"""Prepare the read-only Chinese fallback for the GTOS browser volume."""

import argparse
import hashlib
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont


SOURCE_SHA256 = '5dcd1c336cc9344cb77c03a0cd8982ca8a7dc97d620fd6c9c434e02dcb1ceeb3'
REQUIRED = '中文浏览器网页输入搜索百度哔哩视频标签游戏博客文件设置，。！？「」'
MAX_BYTES = 12 * 1024 * 1024


def build(source, output):
    if hashlib.sha256(source.read_bytes()).hexdigest() != SOURCE_SHA256:
        raise ValueError('Expected the pinned Noto Sans CJK Regular collection')
    if output.exists() or output.is_symlink():
        raise FileExistsError(output)
    with TTFont(source, fontNumber=2, recalcTimestamp=False) as font:
        names = font['name']
        if names.getDebugName(1) != 'Noto Sans CJK SC':
            raise ValueError('Incorrect CJK face')
        # Keep punctuation, kana, bopomofo, full-width forms and unified Han.
        # Latin stays in Roboto. Do not import the other faces from the TTC.
        points = {n for n in font.getBestCmap() if
                  0x2000 <= n <= 0x9fff or
                  0xf900 <= n <= 0xfaff or 0xfe00 <= n <= 0xffef}
        options = subset.Options()
        options.name_IDs = [0, 1, 2, 3, 4, 5, 6, 13, 14]
        options.layout_features = []
        options.hinting = False
        options.desubroutinize = True
        cut = subset.Subsetter(options)
        cut.populate(unicodes=points)
        cut.subset(font)
        for name_id, value in ((1, 'GTOS Han Web'), (2, 'Regular'),
                               (3, 'GTOS Han Web Regular'), (4, 'GTOS Han Web Regular'),
                               (6, 'GTOSHanWeb-Regular')):
            names.removeNames(nameID=name_id)
            names.setName(value, name_id, 3, 1, 0x409)
        cff = font['CFF '].cff
        cff.fontNames[0] = 'GTOSHanWeb-Regular'
        cff[0].FamilyName = 'GTOS Han Web'
        cff[0].FullName = 'GTOS Han Web Regular'
        with output.open('xb') as out:
            font.save(out)
    with TTFont(output) as result:
        cmap = result.getBestCmap()
        if (result['name'].getDebugName(1) != 'GTOS Han Web' or
                not set(map(ord, REQUIRED)).issubset(cmap) or
                65 in cmap or set(cmap) != points or output.stat().st_size > MAX_BYTES):
            raise ValueError('Han web font validation failed')
        print('GTOS Han Web', len(cmap), 'code points', output.stat().st_size,
              'bytes', hashlib.sha256(output.read_bytes()).hexdigest())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    build(args.source, args.output)
