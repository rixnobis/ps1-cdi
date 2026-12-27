#!/usr/bin/env python3
# ring.py <name> [<loader.ps-exe>]: makes the disc for ring.s, <name>.bin and <name>.cue. Without
# a loader it has the CD-i track only. With STALL=1 it is the one for stall.mod.
import os
import struct
import sys

import play
from play import mkdisc

PICTURES, SECTORS = 60, 5
movie = []
for i in range(PICTURES * SECTORS):
    last = play.EOR if i == PICTURES * SECTORS - 1 else 0
    movie.append(mkdisc.sector(struct.pack('>H', i // SECTORS) * 1024, play.DATA | play.RT | last, 1, 1, 0))
movie += [play.one(play.DATA, 2, i, play.EOR | play.EOF if i == 9 else 0) for i in range(10)]
files = [('RING', open(os.path.join(play.here, 'stall.mod' if os.getenv('STALL') else 'ring.mod'), 'rb').read()), ('MOVIE.RTF', movie)]

if __name__ == '__main__':
    track = play.finish(mkdisc.cdi_track(files, 'RING', 'RING', 10))
    if len(sys.argv) > 2:
        exe = open(sys.argv[2], 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'RING')
    mkdisc.write(sys.argv[1], track)
