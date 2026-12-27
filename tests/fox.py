#!/usr/bin/env python3
# fox.py <directory>: draws the picture of fox.s and packs it for a CD-i
# player: 384 by 280 pixels, 7 bits each, run-length coded. Needs numpy and
# Pillow. Writes
#   fox.rl7   the lines, one behind the other
#   fox.pal   95 colors and the transparent one, as Load CLUT instructions
#   fox.top   where each of the first 41 lines starts in fox.rl7
#   fox.png   what it should look like, for a comparison
import math
import random
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H, S = 384, 280, 4  # drawn four times as large
HOLE = 127
KEY = (255, 0, 255)


def draw(stage, width=W):  # 0: the sky, 1: all of it
    w, h = W * S, H * S
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    top, mid, low = (np.array(c) for c in ((8, 10, 38), (44, 34, 104), (226, 120, 96)))
    a = np.clip(yy / h / 0.62, 0, 1)[..., None]
    b = np.clip((yy / h - 0.62) / 0.38, 0, 1)[..., None]
    sky = (top * (1 - a) + mid * a) * (1 - b) + low * b
    cx, cy, r = w * 0.60, h * 0.40, 96 * S
    d = np.hypot(xx - cx, yy - cy)
    glow = np.exp(-np.clip(d - r, 0, None) / (38 * S))[..., None] * 0.55
    img = Image.fromarray(np.clip(sky * (1 - glow) + np.array([190, 190, 230]) * glow, 0, 255).astype(np.uint8))
    if stage == 0:
        return img.resize((width, H), Image.LANCZOS)

    # The moon.
    light = np.clip(1 - ((xx - cx + r * 0.35) ** 2 + (yy - cy + r * 0.35) ** 2) / (3.4 * r * r), 0, 1)[..., None]
    moon = Image.fromarray((np.array([252, 244, 206]) * (0.55 + 0.45 * light)).astype(np.uint8))
    g = ImageDraw.Draw(moon)
    craters = ((-.5, -.45, .17), (.45, -.55, .12), (.62, .15, .2), (-.62, .28, .13), (.1, .72, .15), (-.1, -.75, .09))
    for x, y, q in craters:
        x, y, q = cx + x * r, cy + y * r, q * r
        g.ellipse([x - q, y - q, x + q, y + q], fill=(206, 196, 170))
        g.ellipse([x - q * .8, y - q * .75, x + q * .9, y + q * .9], fill=(222, 212, 182))
    moon = moon.filter(ImageFilter.GaussianBlur(1.5 * S))
    mask = Image.new('L', (w, h), 0)
    ImageDraw.Draw(mask).ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    img.paste(moon, (0, 0), mask)
    g = ImageDraw.Draw(img)

    # Hills.
    for k, (c, base, amp) in enumerate((((52, 40, 92), .80, .035), ((28, 26, 60), .88, .03))):
        line = [(x, h * (base + amp * math.sin(x / w * (7 + 4 * k) + k * 2) + amp * .4 * math.sin(x / w * 23 + k)))
                for x in range(0, w + 8, 8)]
        g.polygon([(0, h)] + line + [(w, h)], fill=c)

    # The fox.
    def at(x, y):
        return (w * .56 + x * S, h * .40 + y * S)

    def shape(points, fill, outline=None):  # a smooth closed curve through them
        n, out = len(points), []
        for i in range(n):
            p0, p1, p2, p3 = (points[(i + j - 1) % n] for j in range(4))
            for t in np.linspace(0, 1, 14, endpoint=False):
                out.append(at(*(.5 * (2 * p1[c] + (p2[c] - p0[c]) * t + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * t * t
                                      + (3 * p1[c] - p0[c] - 3 * p2[c] + p3[c]) * t ** 3) for c in (0, 1))))
        g.polygon(out, fill=fill)
        if outline:
            g.line(out + [out[0]], fill=outline, width=int(2.2 * S), joint='curve')

    def disc(x, y, a, b, fill):
        g.ellipse([*at(x - a, y - b), *at(x + a, y + b)], fill=fill)

    edge, coat, dark, light = (96, 44, 36), (226, 122, 58), (62, 38, 48), (250, 236, 214)
    # The tail goes around the right side, behind the rest.
    shape(((22, 104), (64, 110), (98, 90), (108, 50), (94, 14), (76, 2), (72, 26), (74, 54), (56, 74), (26, 78)), coat, edge)
    shape(((108, 48), (94, 14), (76, 2), (71, 26), (73, 44), (82, 36), (90, 46), (98, 38)), light, edge)
    shape(((0, 20), (26, 28), (40, 62), (42, 96), (30, 110), (0, 112), (-30, 110), (-42, 96), (-40, 62), (-26, 28)), coat, edge)
    shape(((0, 28), (16, 34), (20, 58), (12, 84), (0, 92), (-12, 84), (-20, 58), (-16, 34)), light)
    for s in (-1, 1):
        shape([(s * x, y) for x, y in ((4, 84), (16, 82), (19, 100), (18, 113), (4, 113), (2, 100))], dark, edge)
        # An ear, dark at its tip and light in it.
        shape([(s * x, y) for x, y in ((12, -28), (24, -58), (42, -84), (50, -58), (48, -14))], coat, edge)
        shape([(s * x, y) for x, y in ((31, -68), (42, -84), (48, -66), (42, -62))], dark)
        shape([(s * x, y) for x, y in ((22, -30), (30, -50), (39, -62), (42, -42), (40, -20))], (246, 196, 160))
    shape(((0, -38), (26, -34), (48, -14), (52, 6), (30, 20), (12, 38), (0, 42), (-12, 38), (-30, 20), (-52, 6), (-48, -14),
           (-26, -34)), coat, edge)
    for s in (-1, 1):
        shape([(s * x, y) for x, y in ((3, 14), (18, 6), (36, 4), (50, 6), (30, 19), (12, 36), (2, 39))], light)
        disc(s * 21, -3, 7, 8, (26, 20, 40))
        disc(s * 21, -3, 5, 6, (120, 220, 130))
        disc(s * 21, -3, 2.2, 5.4, (26, 20, 40))
        disc(s * 21 - 2, -6, 1.6, 1.8, (255, 255, 255))
    disc(0, 33, 6, 4.5, (26, 20, 40))
    disc(-1.6, 31.6, 1.5, 1, (170, 160, 180))
    return img.resize((width, H), Image.LANCZOS)


def pack(line, W=W):
    out, x = bytearray(), 0
    while True:
        n = x + 1
        while n < W and line[n] == line[x]:
            n += 1
        if n == W:
            assert n - x >= 2  # the book wants the last run to be one
            return out + bytes((line[x] | 0x80, 0))
        n = min(n, x + 255)
        out += bytes((line[x],)) if n == x + 1 else bytes((line[x] | 0x80, n - x))
        x = n


def main():
    image = draw(1)
    # Fewer than there could be: that makes the runs longer.
    small = image.quantize(95, Image.Quantize.MEDIANCUT, kmeans=3, dither=Image.Dither.NONE)
    pixels = np.array(small)
    colors = (small.getpalette() + [0] * 384)[:127 * 3] + list(KEY)

    # The stars are holes in the picture, so they get the color of the backdrop.
    free = np.abs(np.asarray(image).astype(int) - np.asarray(draw(0))).max(2) < 3
    rnd = random.Random(7)
    stars = 0
    while stars < 110:
        x, y, big = rnd.randrange(2, W - 3), rnd.randrange(2, int(H * .7)), rnd.random() < .2
        if not free[y - 2:y + 3, x - 2:x + 3].all():
            continue
        pixels[y, x] = HOLE
        if big:
            pixels[y, x - 1:x + 2] = pixels[y - 1:y + 2, x] = HOLE
        stars += 1
    pixels[:, W - 1] = pixels[:, W - 2]

    lines = [pack([int(v) for v in line]) for line in pixels]
    starts = [0]
    for line in lines:
        starts.append(starts[-1] + len(line))
    where = sys.argv[1] + '/fox.'
    open(where + 'rl7', 'wb').write(b''.join(lines))
    open(where + 'top', 'wb').write(struct.pack('>41I', *starts[:41]))
    with open(where + 'pal', 'wb') as f:
        for i in range(128):
            if i % 64 == 0:
                f.write(struct.pack('>I', 0xC3000000 | i // 64))
            # 0 to 255 becomes 16 to 235.
            r, g, b = (16 + (v * 219 + 127) // 255 for v in colors[i * 3:i * 3 + 3])
            f.write(struct.pack('>I', (0x80 | i % 64) << 24 | r << 16 | g << 8 | b))
    Image.fromarray(np.array(colors, np.uint8).reshape(128, 3)[pixels]).save(where + 'png')
    print(f'{starts[-1]} bytes for {W}x{H}, the longest line has {max(map(len, lines))}')


if __name__ == '__main__':
    main()
