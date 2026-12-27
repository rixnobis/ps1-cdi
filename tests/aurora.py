#!/usr/bin/env python3
# aurora.py <directory>: draws the picture of aurora.s, northern lights over a
# lake, 384 by 280 pixels, and packs it as DYUV. Needs numpy and Pillow. Writes
#   aurora.dyu  the lines, 384 bytes each
#   aurora.png  what it should look like
import math
import random
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H, S = 384, 280, 3
STEPS = np.array([0, 1, 4, 9, 16, 27, 44, 79, 128, 177, 212, 229, 240, 247, 252, 255])
START = (16, 128, 128)  # Y, U and V at the start of every line, as in aurora.s


def draw():
    w, h, shore = W * S, H * S, 0.70
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    x, y = xx / w, yy / h
    top, low = np.array([6, 9, 34.]), np.array([24, 52, 84.])
    k = np.clip(y / shore, 0, 1)[..., None]
    sky = top * (1 - k ** 1.6) + low * k ** 1.6
    # Three curtains: sharp at the lower edge, fading upwards, brighter in some folds.
    for base, amp, freq, phase, reach, color, strong in (
            (.50, .070, 5.2, 0.4, .34, (70, 255, 150), .95), (.40, .055, 7.1, 2.2, .30, (60, 230, 200), .60),
            (.56, .040, 8.7, 4.0, .40, (190, 90, 230), .45)):
        edge = base + amp * np.sin(x * freq + phase) + amp * .4 * np.sin(x * freq * 2.7 + phase * 2)
        up = edge - y
        fold = .55 + .45 * np.sin(x * freq * 6 + 3 * np.sin(x * freq + phase)) * np.sin(x * 9 + phase)
        rays = .85 + .15 * np.sin(x * 160 + 5 * np.sin(x * 23))
        light = np.where(up > 0, np.exp(-up / (reach * .38)), np.exp(up / .012)) * fold * rays * strong
        tint = np.array(color, float) * (1 - np.clip(up / reach, 0, 1)[..., None] * .45)
        tint = tint + np.clip(up / reach, 0, 1)[..., None] * np.array([70, -10, 60.])
        sky = 255 - (255 - sky) * (1 - np.clip(light[..., None] * tint / 255, 0, .97))
    img = Image.fromarray(np.clip(sky, 0, 255).astype(np.uint8))
    g = ImageDraw.Draw(img)
    rnd = random.Random(11)
    for _ in range(130):
        a, b, r = rnd.random() * w, rnd.random() * h * .5, rnd.choice((.5, .6, .9)) * S
        v = rnd.randrange(130, 235)
        g.ellipse([a - r, b - r, a + r, b + r], fill=(v, v, min(255, v + 15)))
    # Mountains, further away is lighter, with some snow light on the slopes.
    for color, base, amp, seed in (((34, 58, 88), .60, .085, 3), ((17, 32, 56), .655, .065, 8)):
        rnd = random.Random(seed)
        waves = [(rnd.uniform(3, 9) * 2 ** i, rnd.uniform(0, 7), .55 ** i) for i in range(5)]
        line = [(a, h * (base - amp * abs(sum(q * math.sin(a / w * f + p) for f, p, q in waves))))
                for a in range(0, w + 2, 2)]
        g.polygon([(0, h * shore)] + line + [(w, h * shore)], fill=color)
    # The lake: the picture above, upside down, darker, with ripples.
    a = np.asarray(img.filter(ImageFilter.GaussianBlur(S * .6))).astype(np.float64)
    line = int(h * shore)
    below = np.arange(h - line)
    out = a.copy()
    for n in below:
        d = n / (h - line)
        source = int(line - 1 - n * 2.1)
        shift = np.round(S * (1 + 5 * d) * np.sin(n / S * (1.9 - d) + 1.3 * np.sin(np.arange(w) / w * 11 + n / S * .13)))
        columns = np.clip(np.arange(w) + shift, 0, w - 1).astype(int)
        out[line + n] = a[max(source, 0), columns] * (.74 - .30 * d) + np.array([3, 8, 16])
    out[line - S:line + S] = out[line - S:line + S] * .55
    return Image.fromarray(np.clip(out, 0, 255).astype(np.uint8)).resize((W, H), Image.LANCZOS)


def pack(rgb):
    p = 16 + np.asarray(rgb).astype(float) * 219 / 255
    y = .299 * p[..., 0] + .587 * p[..., 1] + .114 * p[..., 2]
    u, v = 128 + (p[..., 2] - y) / 1.733, 128 + (p[..., 0] - y) / 1.371

    def half(c):  # at the even pixels
        left = np.concatenate([c[:, :1], c[:, 1:-1:2]], 1)
        return (left + 2 * c[:, ::2] + c[:, 1::2]) / 4

    # The step that comes closest and stays within 0 to 255, for all lines at once.
    def code(want, start):
        out, now = np.zeros(want.shape, np.uint8), np.full(want.shape[0], start)
        signed = np.concatenate([np.where(STEPS < 128, STEPS, STEPS - 256), [128]])
        for i in range(want.shape[1]):
            after = now[:, None] + signed
            error = np.where((after < 0) | (after > 255), 1e9, abs(after - want[:, i, None]))
            best = error.argmin(1)
            now = after[np.arange(len(now)), best]
            out[:, i] = np.where(best == 16, 8, best)
        return out

    y, u, v = code(y, START[0]), code(half(u), START[1]), code(half(v), START[2])
    out = np.zeros((H, W), np.uint8)
    out[:, 0::2] = u << 4 | y[:, 0::2]
    out[:, 1::2] = v << 4 | y[:, 1::2]
    return out


if __name__ == '__main__':
    picture = draw()
    picture.save(sys.argv[1] + '/aurora.png')
    pack(picture).tofile(sys.argv[1] + '/aurora.dyu')
