#!/usr/bin/env python3
# scenes.py <directory>: makes the scenes for scenes.s, one file for each, named 0, 1
# and so on. They use what a plane can do besides showing a picture: the kinds of pixels
# that are left, mattes, mixing, mosaics. Needs numpy and Pillow.
import math
import struct
import sys

import numpy as np
from PIL import Image

import aurora
import fox

W, H = 384, 240  # what is seen of the pictures
KEY = 0xEB10EB
CLUT4, CLUT7, DYUV = 11, 3, 5


def coding(a, b, mattes=1):
    return 0xC0000000 | (mattes - 1) << 19 | b << 8 | a


def transparency(a, b, mix=False):
    return 0xC1000000 | (not mix) << 23 | b << 8 | a


def parameters(runs=1, bits=0, repeat=0):
    return 0x78000000 | bits << 8 | repeat << 2 | runs


def colors(palette, bank):  # Load CLUT instructions, 0 to 255 becomes 16 to 235
    out = []
    for i, c in enumerate(palette):
        if i % 64 == 0:
            out.append(0xC3000000 | bank + i // 64)
        r, g, b = (16 + (int(v) * 219 + 127) // 255 for v in c)
        out.append((0x80 | i % 64) << 24 | r << 16 | g << 8 | b)
    return out


def matte(register, op, x, flag=0, factor=0):  # x in whole pixels
    return (0xD0 | register) << 24 | op << 20 | flag << 16 | factor << 10 | x * 2


def share(plane, factor):
    return (0xDC if plane else 0xDB) << 24 | factor


# `lines` has up to seven more instructions for every line; addresses are offsets into
# the pixels.
def scene(a, b, lines, pixels):
    out = struct.pack('>II', len(a), len(b)) + struct.pack('>%dI' % (len(a) + len(b)), *a, *b)
    for y in range(H):
        row = list(lines.get(y, ())) + ([0x60000000] if y == H - 1 else [])
        assert len(row) <= 8
        out += struct.pack('>8I', *row, *[0x10000000] * (8 - len(row)))
    return out + pixels


def few(image, n):
    small = image.quantize(n, Image.Quantize.MEDIANCUT, kmeans=3, dither=Image.Dither.FLOYDSTEINBERG if n > 8 else 0)
    return np.array(small), np.array((small.getpalette() + [0] * 768)[:n * 3]).reshape(n, 3)


def circle(y, middle, radius):
    d = radius * radius - (y - middle[1]) ** 2
    if d <= 0:
        return None
    half = int(math.sqrt(d))
    return max(0, middle[0] - half), min(W, middle[0] + half)


wide = fox.draw(1, 768).crop((0, 0, 768, H))
normal = fox.draw(1).crop((0, 0, W, H))
lights = aurora.pack(aurora.draw())[20:20 + H].tobytes()
night = [0xCA108080, 0xCB108080]  # where every DYUV line starts
scenes = []

# 16 colors, 768 pixels in a line.
p, c = few(wide, 16)
scenes.append(scene([coding(CLUT4, 0), transparency(8, 0), 0xC2000000, parameters(1, 1), share(0, 63), 0xD8000000, 0x40000000]
                    + colors(c, 0), [0x10000000], {}, (p[:, 0::2] << 4 | p[:, 1::2]).astype(np.uint8).tobytes()))

# Eight colors, run-length coded, in plane B.
p, c = few(wide, 8)
pairs = (p[:, 0::2] << 4 | p[:, 1::2]).astype(int)
pairs[:, -1] = pairs[:, -2]
packed = b''.join(bytes(fox.pack(list(map(int, line)))) for line in pairs)
print(f'{len(packed)} bytes for 768x{H} with 3 bits')
scenes.append(scene([coding(0, CLUT4), transparency(0, 8), 0xC2000001, 0xD8000000],
                    [parameters(2, 1), share(1, 63), 0x40000000] + colors(c, 2), {}, packed))

# The fox in a round window in the northern lights, which are darker around it. One
# matte flag, plane A with a hole where it is set.
p, c = few(normal, 127)
fox_pixels = p.astype(np.uint8).tobytes()
fox_colors = colors(c, 2)
lines = {}
for y in range(H):
    # The registers keep what is in them.
    inner, outer = circle(y, (196, 120), 96), circle(y, (196, 120), 150)
    r = []
    if outer:
        r.append((4, outer[0], 0, 34))
        if inner:
            r += [(9, inner[0], 0, 0), (8, inner[1], 0, 0)]
        r.append((4, outer[1], 0, 63))
    now = [matte(i, op, x, flag, f) for i, (op, x, flag, f) in enumerate(r)] + [matte(len(r), 0, 0)]
    lines[y] = now if y == 0 or now != before else []
    before = now
scenes.append(scene([coding(DYUV, CLUT7), transparency(3, 8), 0xC2000000, parameters(), share(0, 63), 0xD8000000,
                     0x40000000] + night[:1], [parameters(), share(1, 63), 0x40000000 + len(lights)] + fox_colors,
                    lines, lights + fox_pixels))

# Both at once, mixed, with two matte flags of which one takes plane A away and one plane
# B, and they overlap.
lines = {}
for y in range(H):
    one, two = circle(y, (130, 120), 80), circle(y, (254, 120), 80)
    now = [matte(0, 9, one[0]), matte(1, 8, one[1]), matte(2, 0, 0)] if one else [matte(0, 0, 0)]
    now += [matte(4, 9, two[0]), matte(5, 8, two[1]), matte(6, 0, 0)] if two else [matte(4, 0, 0)]
    lines[y] = now if y == 0 or now != before else []
    before = now
scenes.append(scene([coding(DYUV, CLUT7, 2), transparency(3, 4, True), 0xC2000000, parameters(), share(0, 63), 0xD8000000,
                     0x40000000] + night[:1], [parameters(), share(1, 40), 0x40000000 + len(lights)] + fox_colors,
                    lines, lights + fox_pixels))

# Four ways to be coarse: held DYUV pixels at the top, then held colors, and in the lower half
# pixels that are repeated two and four times. Lines are repeated by their addresses.
lines = {}
for y in range(H):
    r = []
    part = y // 60
    if y % 60 == 0:
        r = [[coding(DYUV, 0), parameters(), 0xD9800006], [coding(CLUT7, 0), 0xD9800005], [0xD9000001, parameters(3, 0, 0)],
             [parameters(3, 0, 1)]][part]
    size = (6, 5, 2, 4)[part]
    if y % size == 0 or y % 60 == 0:
        start = y // size * size
    source = start * W if part == 0 else len(lights) + start * W
    if part > 1:  # the head, magnified
        source = len(lights) + (64 + (y - 120 if part == 2 else (y - 180) // 2 + 20) // 2) * W + (150 if part == 2 else 172)
    lines[y] = r + [0x40000000 + source]
scenes.append(scene([transparency(8, 0), 0xC2000000, share(0, 63), 0xD8000000] + night[:1] + colors(c, 0), [0x10000000],
                    lines, lights + fox_pixels))

for i, s in enumerate(scenes):
    open(sys.argv[1] + '/%d' % i, 'wb').write(s)
print([len(s) for s in scenes])
