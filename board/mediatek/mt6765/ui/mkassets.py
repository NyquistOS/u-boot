#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Pack the pictures and glyphs of the boot screens into assets.bin.gz

usage: mkassets.py <splash.png> <frame.png> <font.ttf> <assets.bin.gz>

splash.png  the logo, as in the first frame of the boot animation
frame.png   a later frame of the boot animation, with the wave further up and
            the name of the product below
font.ttf    the font of the texts: Barlow Medium (SIL Open Font License 1.1)

All numbers are little endian, see struct ui_assets in ui.h.
"""

import gzip
import math
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 480, 854
MAGIC = 0x53415055  # "UPAS"
FONT_SIZES = (19, 24, 36)
FIRST, LAST = 0x20, 0x7e
WAVE_STEPS = 1024
WAVE_AMPLITUDE, WAVE_PERIOD = 30.4, 87.8


def load(path):
    im = Image.open(path).convert('RGBA')
    out = Image.new('RGBA', im.size, (0, 0, 0, 255))
    out.alpha_composite(im)
    out = np.array(out.convert('RGB'))
    assert out.shape == (H, W, 3), path
    return out


def picture(rgb):
    """palette (256 XRGB words) and one byte per pixel"""
    packed = (rgb[..., 0].astype(np.uint32) << 16 |
              rgb[..., 1].astype(np.uint32) << 8 | rgb[..., 2])
    colours, index = np.unique(packed, return_inverse=True)
    assert len(colours) <= 256, 'too many colours'
    palette = np.zeros(256, '<u4')
    palette[:len(colours)] = colours
    return palette.tobytes() + index.reshape(H, W).astype(np.uint8).tobytes()


def background(splash, frame):
    """The picture without the wave and the name, which are far brighter"""
    out = np.where(splash.sum(2, keepdims=True) <
                   frame.sum(2, keepdims=True), splash, frame)
    mask = out.sum(2) > 26
    ys, xs = np.where(mask)
    for y, x in zip(ys, xs):    # where both overlap, repeat the neighbour
        out[y, x] = out[y, x - 1]
    return out


def wordmark(frame):
    """Coverage of the name, white on the background, cropped"""
    area = frame[460:560].min(2).astype(int)
    ys, xs = np.where(area > 40)
    y0, y1, x0, x1 = ys.min() - 1, ys.max() + 2, xs.min() - 1, xs.max() + 2
    crop = np.clip((area[y0:y1, x0:x1] - 8) * 255 // (area.max() - 8), 0, 255)
    h, w = crop.shape
    data = crop.astype(np.uint8).tobytes()
    return struct.pack('<II', w, h) + data + bytes(-len(data) % 4)


def font(path, size):
    ttf = ImageFont.truetype(path, size)
    ascent, descent = ttf.getmetrics()
    glyphs, bitmaps = b'', b''
    for code in range(FIRST, LAST + 1):
        ch = chr(code)
        x0, y0, x1, y1 = ttf.getbbox(ch)
        w, h = max(x1 - x0, 0), max(y1 - y0, 0)
        im = Image.new('L', (max(w, 1), max(h, 1)))
        ImageDraw.Draw(im).text((-x0, -y0), ch, font=ttf, fill=255)
        glyphs += struct.pack('<IHBBbbH', len(bitmaps),
                              round(ttf.getlength(ch) * 64), w, h, x0, y0, 0)
        bitmaps += im.tobytes() if w and h else b''
    bitmaps += bytes(-len(bitmaps) % 4)
    return (struct.pack('<IIII', size, ascent, ascent + descent, len(bitmaps)) +
            glyphs + bitmaps)


def wave():
    """sine, Q14, and the distance to the curve per vertical distance, Q14"""
    out = b''
    slope = WAVE_AMPLITUDE * 2 * math.pi / WAVE_PERIOD
    for i in range(WAVE_STEPS):
        a = 2 * math.pi * i / WAVE_STEPS
        out += struct.pack('<hH', round(math.sin(a) * 16384),
                           round(16384 / math.hypot(1, slope * math.cos(a))))
    return out


def main():
    splash, frame = load(sys.argv[1]), load(sys.argv[2])
    parts = [picture(splash), picture(background(splash, frame)), wave(),
             wordmark(frame)]
    parts += [font(sys.argv[3], size) for size in FONT_SIZES]
    offset = 4 * (2 + len(parts))
    head = struct.pack('<II', MAGIC, len(parts))
    for part in parts:
        assert len(part) % 4 == 0
        head += struct.pack('<I', offset)
        offset += len(part)
    with open(sys.argv[4], 'wb') as f:
        f.write(gzip.compress(head + b''.join(parts), 9, mtime=0))


main()
