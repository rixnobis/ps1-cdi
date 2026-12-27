#!/usr/bin/env python3
# mkmodule.py <in> <out>: turns a flat binary that starts with a module header
# into an OS-9/68000 module, by filling in its size, parity and CRC.
import struct
import sys


def crc24(data):
    crc = 0xFFFFFF
    for c in data:
        crc ^= c << 16
        for _ in range(8):
            crc = (crc << 1) ^ (0x800063 if crc & 0x800000 else 0)
        crc &= 0xFFFFFF
    return crc


data = bytearray(open(sys.argv[1], 'rb').read())
assert data[:2] == b'\x4a\xfc', 'no module header'
data += b'\0' * (-(len(data) + 4) % 2 + 1)  # the CRC is the last three bytes
struct.pack_into('>I', data, 4, len(data) + 3)
data[0x2E:0x30] = b'\0\0'
parity = 0xFFFF
for (word,) in struct.iter_unpack('>H', data[:0x2E]):
    parity ^= word
struct.pack_into('>H', data, 0x2E, parity)
data += (crc24(data) ^ 0xFFFFFF).to_bytes(3, 'big')
assert crc24(data) == 0x800FE3
open(sys.argv[2], 'wb').write(data)
