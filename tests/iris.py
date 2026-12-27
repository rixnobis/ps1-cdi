#!/usr/bin/env python3
# iris.py <directory>: makes the picture file of iris.s from the ones of fox.py in that
# directory:
#       240 longs: where each line starts, counted from the first one
#       128 colors as Load CLUT instructions, with the two banks
#       the lines, run-length coded with 7 bits
# The stars, holes in the picture of fox.s, are white here.
import struct
import sys

where = sys.argv[1] + '/'
lines, starts, at = open(where + 'fox.rl7', 'rb').read(), [], 0
while at < len(lines):
    starts.append(at)
    while True:
        code = lines[at]
        at += 2 if code & 0x80 else 1
        if code & 0x80 and lines[at - 1] == 0:
            break
starts = starts[:241]
colors = bytearray(open(where + 'fox.pal', 'rb').read())
colors[-3:] = b'\xeb\xeb\xeb'
with open(where + 'iris.pic', 'wb') as f:
    f.write(struct.pack('>240I', *starts[:240]) + colors + lines[:starts[240]])
