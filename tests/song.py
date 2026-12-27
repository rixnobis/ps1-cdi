#!/usr/bin/env python3
# song.py <directory>: makes a short round of music, and packs it twice, as the levels
# of ADPCM sound that a CD-i disc has. Needs numpy. Writes
#   song0.xa to song3.xa    whole sectors' worth of sound groups, 2304 bytes each: level B in
#                           stereo (a music box over low strings), level C in mono (a flute),
#                           the first in level A, and the second with emphasis
#   song0.wav to song3.wav  what they should sound like
# song.py disc <directory> <name> [<rounds> [<loader.ps-exe>]]: puts them into a real-time file, on a
# disc for song.s.
import os
import struct
import sys
import wave

import numpy as np

SECONDS, BEAT = 6.4, 6.4 / 24  # four bars of 6/8
FILTERS = np.array([[0, 0], [60, 0], [115, -52], [98, -55]])
SECTORS = 480  # in a round, at 75 a second
A = {n: 12 * (o + 1) + k for o in range(1, 7) for n, k in
     ((f'{x}{o}', i) for i, x in enumerate(('C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'G#', 'A', 'Bb', 'B')))}
MELODY = (('A4', 0, 2), ('D5', 2, 1), ('F5', 3, 2), ('E5', 5, 1), ('D5', 6, 2), ('F5', 8, 1), ('A5', 9, 3), ('Bb5', 12, 2),
          ('A5', 14, 1), ('G5', 15, 2), ('F5', 17, 1), ('E5', 18, 2), ('C#5', 20, 1), ('A4', 21, 3))
CHORDS = (('D2', 'D3', 'A3', 'F4'), ('Bb1', 'Bb2', 'F3', 'D4'), ('G2', 'G3', 'Bb3', 'D4'), ('A1', 'A2', 'E3', 'C#4'))


def tone(rate, note, length, kind):
    f = 440 * 2 ** ((A[note] - 69) / 12)
    t = np.arange(int(rate * length)) / rate
    out = np.zeros(len(t))
    if kind == 'box':  # struck metal: partials that are not in tune with it, gone soon
        for ratio, level, decay in ((1, 1, .9), (2, .35, .5), (3.01, .22, .3), (5.42, .12, .12), (8.9, .05, .05)):
            if f * ratio < rate * .45:
                out += level * np.sin(2 * np.pi * f * ratio * t) * np.exp(-t / decay)
        return out * np.minimum(t / .002, 1)
    if kind == 'flute':
        vibrato = .004 * np.sin(2 * np.pi * 5.2 * t) * np.minimum(t / .3, 1)
        phase = 2 * np.pi * np.cumsum(f * (1 + vibrato)) / rate
        for n, level in ((1, 1), (2, .28), (3, .12), (4, .04)):
            out += level * np.sin(phase * n)
        breath = np.random.default_rng(3).normal(size=len(t)) * .02
        return (out + breath) * np.clip(np.minimum(t / .05, (length - t) / .08), 0, 1)
    for n in range(1, 7):  # strings, two of them a little apart
        if f * n < rate * .45:
            out += (np.sin(2 * np.pi * f * n * 1.0015 * t) + np.sin(2 * np.pi * f * n * .9985 * t + n)) / n ** 1.7 / 2
    return out * np.clip(np.minimum(t / .15, (length - t) / .4), 0, 1)


def mix(rate, parts):
    out = np.zeros((round(rate * SECONDS), 2))
    for note, at, length, kind, level, pan in parts:
        s = tone(rate, note, length, kind) * level
        i = (round(at * rate) + np.arange(len(s))) % len(out)  # a round: the end rings into the start
        np.add.at(out[:, 0], i, s * np.cos(pan * np.pi / 2))
        np.add.at(out[:, 1], i, s * np.sin(pan * np.pi / 2))
    return out


def song(rate, voice):
    parts = []
    for n, at, length in MELODY:
        if voice == 'box':
            parts.append((n, at * BEAT, 2.5, 'box', .5, .4))
            for echo, pan in ((1, .85), (2, .15)):
                parts.append((n, (at + echo * 1.5) * BEAT, 2, 'box', .5 * .3 ** echo, pan))
        else:
            parts.append((n, at * BEAT, length * BEAT + .06, 'flute', .5, .5))
    for bar, chord in enumerate(CHORDS):
        for i, n in enumerate(chord):
            parts.append((n, (bar * 6 - .3) * BEAT % SECONDS, 6 * BEAT + .3, 'strings', (.42, .22, .16, .14)[i], (.5, .5, .2, .8)[i]))
        if voice == 'box':
            for i, k in enumerate((1, 2, 3, 2, 3, 2)):
                parts.append((chord[k], (bar * 6 + i) * BEAT, 1.2, 'box', .16, .75))
    out = mix(rate, parts)
    return np.round(out / abs(out).max() * 30000)


# Packs one channel, 28 samples at a time. All filters and shifts are tried at once.
def pack(x, bits):
    top = 1 << bits - 1
    choice = [(f, s) for f in range(2 if bits == 8 else 4) for s in range(9 if bits == 8 else 13)]
    k, shift = FILTERS[[f for f, _ in choice]], np.array([s for _, s in choice])
    h0 = h1 = 0
    units, out = [], []
    for at in range(0, len(x), 28):
        a, b = np.full(len(choice), h0), np.full(len(choice), h1)
        error, codes, values = np.zeros(len(choice)), [], []
        for want in x[at:at + 28]:
            p = (a * k[:, 0] + b * k[:, 1] + 32) >> 6
            n = np.clip(np.round((want - p) * 2.0 ** (shift - 16 + bits)), -top, top - 1).astype(int)
            now = np.clip((n * (1 << 16 - bits) >> shift) + p, -32768, 32767)
            error += (now - want) ** 2
            a, b = now, a
            codes.append(n)
            values.append(now)
        i = int(error.argmin())
        units.append((choice[i][0] << 4 | choice[i][1], [int(c[i]) & 2 * top - 1 for c in codes]))
        out += [int(v[i]) for v in values]
        h0, h1 = int(a[i]), int(b[i])
    return units, out


# Sound groups: eight units that take turns between the channels, or four with 8 bits.
def groups(channels, bits):
    packed = [pack(c, bits)[0] for c in channels]
    units = [u for t in zip(*packed) for u in t]
    out = bytearray()
    for i in range(0, len(units), 32 // bits):
        g = units[i:i + 32 // bits]
        if bits == 8:
            out += bytes(p for p, _ in g) * 4 + bytes(g[u][1][n] for n in range(28) for u in range(4))
            continue
        head = bytes(p for p, _ in g)
        out += head[:4] + head[:4] + head[4:] + head[4:]
        for n in range(28):
            out += bytes(g[u][1][n] | g[u + 1][1][n] << 4 for u in range(0, 8, 2))
    return bytes(out)


# The high notes louder, by 50 and 15 microseconds. The music is a round, so this may be too.
def emphasis(x, rate):
    w = 2j * np.pi * np.fft.rfftfreq(len(x), 1 / rate)
    return np.fft.irfft(np.fft.rfft(x) * (1 + 50e-6 * w) / (1 + 15e-6 * w), len(x))


# Of each kind: its name in the subheader, every how many sectors it needs one, and which.
KINDS = ((0x01, 4, 1), (0x04, 16, 3), (0x11, 2, 0), (0x44, 16, 7))


def make(where):
    for i, (rate, voice) in enumerate(((37800, 'box'), (18900, 'flute'), (37800, 'box'), (18900, 'flute'))):
        s = song(rate, voice)
        channels = [s[:, 0], s[:, 1]] if voice == 'box' else [(s[:, 0] + s[:, 1]) / 2]
        packed = channels
        if i == 3:
            packed = [emphasis(channels[0], rate)]
            scale = min(1, 32000 / abs(packed[0]).max())
            packed, channels = [packed[0] * scale], [channels[0] * scale]
        data = groups([c.astype(int) for c in packed], 8 if i == 2 else 4)
        assert len(data) == 2304 * (SECTORS // KINDS[i][1])
        open(f'{where}/song{i}.xa', 'wb').write(data)
        with wave.open(f'{where}/song{i}.wav', 'wb') as f:
            f.setnchannels(len(channels))
            f.setsampwidth(2)
            f.setframerate(rate)
            f.writeframes(np.stack(channels, 1).astype('<i2').tobytes())


# One round. Where a beat starts there is a trigger.
def rounds(where, count):
    import mkdisc
    xa = [open(f'{where}/song{i}.xa', 'rb').read() for i in range(4)]
    out = []
    for r in range(count):
        for i in range(SECTORS):
            last = 0x81 if (r, i) == (count - 1, SECTORS - 1) else 0
            beat = 0x10 if i % 60 == 0 else 0
            kind, channel, coding, data = 0, 31, 0, b''
            for k, (name, every, which) in enumerate(KINDS):
                if i % every == which:
                    assert not kind
                    kind, channel, coding, data = 4, k, name, xa[k][i // every * 2304:][:2304]
            out.append(mkdisc.sector(data, 0x60 | kind | beat | last, 1, channel, coding))
    return out


def disc(where, name, count=1, exe=None):
    import mkdisc
    import play
    here = os.path.dirname(os.path.abspath(__file__))
    r = lambda n: open(os.path.join(here, n), 'rb').read()
    files = [('SONG', r('song.mod')), ('PICTURES/FOX.RL7', r('fox.rl7')), ('SONG.RTF', rounds(where, count))]
    track = play.finish(mkdisc.cdi_track(files, 'SONG', 'SONG', 0), b'SONG.RTF')
    if exe:
        exe = open(exe, 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'SONG')
    mkdisc.write(name, track)


if __name__ == '__main__':
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
    if sys.argv[1] == 'disc':
        disc(sys.argv[2], sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 1, sys.argv[5] if len(sys.argv) > 5 else None)
    else:
        make(sys.argv[1])
