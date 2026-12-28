#!/usr/bin/env python3
# files.py <name> [<loader.ps-exe>]: makes the disc for files.s, <name>.bin and
# <name>.cue. Without a loader it has the CD-i track only.
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'tools'))
import mkdisc  # noqa: E402

hello = open(os.path.join(here, 'hello.mod'), 'rb').read()


# The header of a module with a size that no player has memory for.
def large(size):
    h = bytearray(hello[:0x2e])
    h[4:8] = struct.pack('>I', size)
    parity = 0xffff
    for i in range(0, 0x2e, 2):
        parity ^= h[i] << 8 | h[i + 1]
    return (h + struct.pack('>H', parity)).ljust(size, b'\0')


files = [('FILES', open(os.path.join(here, 'files.mod'), 'rb').read()),
         ('TEXT/HELLO.TXT', b'This is the first line of a text on the disc.\rAnd this is the last one.\r'),
         ('DATA/NUMBERS.BIN', struct.pack('>65536H', *range(65536))),
         ('MIXED/MIX', b'x' * 2048 * 9),
         ('LOAD/BEHIND', hello + b'behind' * 350000),
         ('LOAD/FORM2', mkdisc.sectors(hello) + [mkdisc.sector(b'', 0x64)] * 3),
         ('LOAD/LARGE', large(1500000))]
files += [('MANY/FILE.%03d' % i, b'%d\r' % i) for i in range(100)]


# Three files in one place, a sector of each in turn, and only their file numbers tell
# them apart. The directory gets them instead of MIXED/MIX, which was there to make room.
def finish(track):
    mix = next(i for i, s in enumerate(track) if s[8:2056] == b'x' * 2048)
    for i in range(9):
        number, n = i % 3 + 1, i // 3
        submode = mkdisc.DATA | (mkdisc.EOR | mkdisc.EOF if n == 2 else 0)
        if number == 3:
            submode = 0x64 | (mkdisc.EOR | mkdisc.EOF if n == 2 else 0)
        track[mix + i] = mkdisc.sector(struct.pack('>HH', number * 0x1111, n), submode, number, n)
    for i, s in enumerate(track):
        at = s.find(b'MIX\0', 8 + 88)
        if s[8] == 44 and at > 0:
            out = s[8:at - 33]
            # ONE and REALTIME leave the others to their numbers, TWO has it in its record too.
            for name, number, keep in ((b'ONE', 1, 0), (b'REALTIME', 3, 0), (b'TWO', 2, 0x0102)):
                padded = name + b'\0' * (1 - len(name) % 2)
                r = struct.pack('>BIIII6BBBHHHB', 0, 0, mix + number - 1, 0, 3 * 2048, *mkdisc.DATE, 0, 0, keep, 0, 0, len(name))
                r += padded + struct.pack('>IHHBB', 0, 0x0555, 0, number, 0)
                out += bytes((len(r) + 1,)) + r
            track[i] = mkdisc.sector(out, s[2])
            break
    else:
        sys.exit('no directory with MIX in it')
    return track


if __name__ == '__main__':
    track = finish(mkdisc.cdi_track(files, 'FILES', 'FILES', 10))
    if len(sys.argv) > 2:
        exe = open(sys.argv[2], 'rb').read()
        track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'FILES')
    mkdisc.write(sys.argv[1], track)
