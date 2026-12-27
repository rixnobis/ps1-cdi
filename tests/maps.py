#!/usr/bin/env python3
# maps.py <name> [<loader.ps-exe>]: makes the disc for maps.s, <name>.bin and <name>.cue, with some
# sound effects that are made here. Without a loader it has the CD-i track only. Needs numpy.
import os
import sys

import numpy as np

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'tools'))
import mkdisc  # noqa: E402
import song  # noqa: E402

RATE = {'A': 37800, 'B': 37800, 'C': 18900}


def noise(n, low, high, rate, seed):
    s = np.fft.rfft(np.random.default_rng(seed).normal(size=n))
    f = np.fft.rfftfreq(n, 1 / rate)
    out = np.fft.irfft(s * np.exp(-((np.log(np.maximum(f, 1) / np.sqrt(low * high)) / np.log(high / low)) ** 2) * 4), n)
    return out / abs(out).max()


def chime(t, rate):  # a star blinks
    out = 0
    for i, (f, at) in enumerate(((1318.5, 0), (1975.5, .12), (2637, .24))):
        u = t - at
        out = out + np.where(u > 0, np.sin(2 * np.pi * f * u) + .3 * np.sin(2 * np.pi * f * 2.76 * u) * np.exp(-u / .06), 0) * \
            np.exp(-np.maximum(u, 0) / .22) * np.minimum(np.maximum(u, 0) / .002, 1)
    return out * np.minimum((t[-1] - t) / .05, 1)


def click(t, rate):  # the moon sticks
    out = np.sin(2 * np.pi * 95 * t) * np.exp(-t / .03) * 1.2 + noise(len(t), 1500, 9000, rate, 5) * np.exp(-t / .004) * 2
    u = np.maximum(t - .045, 0)
    return out + (t > .045) * noise(len(t), 1200, 6000, rate, 6) * np.exp(-u / .006)


def blow(t, rate):  # the fox blows the dust away
    return noise(len(t), 350, 1800, rate, 7) * np.sin(np.pi * np.minimum(t / t[-1], 1) ** .6) ** 1.5


def hum(t, rate):  # the moon turns: a round of it fits into the time
    n = lambda f: 2 * np.pi * round(f * len(t) / rate) * rate / len(t) * t
    return (np.sin(n(82)) + .5 * np.sin(n(164)) + .25 * np.sin(n(247))) * (1 + .3 * np.sin(n(3)))


# Name, level, sectors, sound.
EFFECTS = (('CHIME', 'C', 4, chime), ('CLICK', 'A', 3, click), ('BLOW', 'B', 8, blow), ('HUM', 'B', 4, hum))


def effects():
    files = [('MAPS', open(os.path.join(here, 'maps.mod'), 'rb').read())]
    for name, level, sectors, make in EFFECTS:
        bits = 8 if level == 'A' else 4
        count = sectors * 18 * (32 // bits) * 28
        x = make(np.arange(count) / RATE[level], RATE[level])
        files.append((name, song.groups([np.round(x / abs(x).max() * 30000).astype(int)], bits)))
    return files


if __name__ == '__main__':
    files = effects()
    # The disc's own sound, from song.py. The program stops it before this much is over.
    where = os.environ.get('SONG')
    if where:
        files.append(('SONG.RTF', song.rounds(where, 1)[:380]))
    track = mkdisc.cdi_track(files, 'MAPS', 'MAPS', 0)
    if where:
        import play
        track = play.finish(track, b'SONG.RTF')
    if len(sys.argv) > 2:
        exe = open(sys.argv[2], 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'MAPS')
    mkdisc.write(sys.argv[1], track)
