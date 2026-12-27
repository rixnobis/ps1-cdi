#!/usr/bin/env python3
# play.py <name> [<loader.ps-exe>]: makes the disc for play.s, <name>.bin and
# <name>.cue. Without a loader it has the CD-i track only.
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'tools'))
import mkdisc  # noqa: E402

EOR, VIDEO, AUDIO, DATA, TRIGGER, FORM2, RT, EOF = (1 << i for i in range(8))
SIZE = {VIDEO | FORM2: 2324, AUDIO | FORM2: 2304, DATA: 2048}


# The words of a sector: its kind, its channel and number, and then they count.
def one(kind, channel, n, more=0, number=1):
    size = SIZE[kind]
    data = struct.pack('>BBH', kind, channel, n) + struct.pack('>%dH' % (size // 2 - 2), *range(2, size // 2))
    return mkdisc.sector(data, kind | RT | more, number, channel, 0x5a)


V, A, D = VIDEO | FORM2, AUDIO | FORM2, DATA
movie = []
# The first record: eight groups of video in channel 0 and 1, data in 2, audio in 3, and a sector of
# another file.
for i in range(8):
    movie += [one(V, 0, i), one(V, 1, i), one(D, 2, i, TRIGGER if i == 3 else 0), one(A, 3, i),
              one(V, 0, 99, TRIGGER, 2), one(V, 0, i + 100)]
movie[-1] = one(V, 0, 107, EOR)
# The second: a second and a half, with a trigger in its first sector and its last.
movie += [one(D, 0, 0, TRIGGER)] + [one(D, 5, i) for i in range(111)] + [one(D, 5, 0, TRIGGER), one(D, 0, 1, EOR)]
# The third ends with the file, in a channel that nobody takes.
movie += [one(D, 0, i) for i in range(4)] + [one(D, 9, 0, EOR | EOF)]

files = [('PLAY', open(os.path.join(here, 'play.mod'), 'rb').read()), ('MOVIE.RTF', movie), ('OTHER.TXT', b'Other\r')]


# The directory has to have the file number too.
def finish(track, name=b'MOVIE.RTF'):
    for i, s in enumerate(track):
        at = s.find(name) - 8
        if s[8] == 44 and at > 0:
            out = bytearray(s[8:8 + 2048])
            out[at - 33 + out[at - 33] - 2] = 1
            track[i] = mkdisc.sector(bytes(out), s[2])
            return track
    sys.exit('no directory with that file in it')


if __name__ == '__main__':
    track = finish(mkdisc.cdi_track(files, 'PLAY', 'PLAY', 10))
    if len(sys.argv) > 2:
        exe = open(sys.argv[2], 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'PLAY')
    mkdisc.write(sys.argv[1], track)
