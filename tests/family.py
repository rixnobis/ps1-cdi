#!/usr/bin/env python3
# family.py <name> [<loader.ps-exe>]: makes the disc for the two foxes of fox.s, <name>.bin and
# <name>.cue. Without a loader it has the CD-i track only.
import colorsys
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'tools'))
import mkdisc  # noqa: E402


# The red of the fur turns white, and the night green.
def white(data):
    out = b''
    for v, in struct.iter_unpack('>I', data):
        if v >> 30 == 2:
            r, g, b = (((v >> s & 255) - 16) / 219 for s in (16, 8, 0))
            h, s, l = colorsys.rgb_to_hsv(*(min(max(c, 0), 1) for c in (r, g, b)))
            if .01 < h < .11 and s > .45 and l > .3:
                r, g, b = (min(1, .55 + .5 * l * c) for c in (.88, .95, 1.05))
            elif .55 < h < .8 and s > .2:
                r, g, b = b * .35, b * .95, b * .8
            if v & 0xffffff != 0xeb10eb:
                v = v & 0xff000000 | sum(round(16 + 219 * c) << s for c, s in ((r, 16), (g, 8), (b, 0)))
        out += struct.pack('>I', v)
    return out


r = lambda n: open(os.path.join(here, n), 'rb').read()
files = [('FAMILY', r('family.mod')), ('PAIR', r('pair.mod')), ('TWO', r('white.mod') + r('pairdata.mod')), ('SAME', r('pairsame.mod')), ('NEW', r('pairnew.mod')), ('WHITE', r('white.mod')), ('PICTURES/FOX.RL7', r('fox.rl7')),
         ('PICTURES/WHITE.PAL', white(r('fox.pal')))]

if __name__ == '__main__':
    track = mkdisc.cdi_track(files, 'FAMILY', 'FAMILY', 0)
    if len(sys.argv) > 2:
        exe = open(sys.argv[2], 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'FAMILY')
    mkdisc.write(sys.argv[1], track)
