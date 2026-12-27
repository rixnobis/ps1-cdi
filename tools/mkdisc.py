#!/usr/bin/env python3
# Makes a disc image that starts on a PlayStation and has a CD-i track in it.
#
#   mkdisc.py -exe ps1/cdi.ps-exe -app FOX -o fox FOX=tests/fox.mod DATA/A.TXT=a.txt
#
# writes fox.bin and fox.cue. The CD-i track is one file on the PlayStation's
# disc, CDI.IMG, with a disc label, a path table and directories of its own
# (chapter III of the Green Book), and its sectors are counted from the start
# of that file. With -track it is taken from an image of whole sectors instead
# of being made. -label only makes the CD-i track, to be used that way.
#
# A console that wants to see license data gets it with -license, a file with
# the first 16 sectors, of 2048, 2336 or 2352 bytes. There is none in here.
import argparse
import struct

SECTOR = 2352
SYNC = b'\0' + b'\xff' * 10 + b'\0'
DATA, EOR, EOF, FORM2 = 0x08, 0x01, 0x80, 0x20
DATE = (126, 12, 27, 0, 0, 0)

EDC = []
for i in range(256):
    for _ in range(8):
        i = (i >> 1) ^ (0xD8018001 if i & 1 else 0)
    EDC.append(i)
# In the field that the ECC works in: times two, and divided by three.
TWO = [(i << 1) ^ (0x11D if i & 0x80 else 0) for i in range(256)]
THIRD = [0] * 256
for i in range(256):
    THIRD[i ^ TWO[i]] = i


def edc(data):
    v = 0
    for b in data:
        v = (v >> 8) ^ EDC[(v ^ b) & 255]
    return struct.pack('<I', v)


def parity(data, majors, minors, major_step, minor_step):
    size, out = majors * minors, bytearray(majors * 2)
    for major in range(majors):
        at = (major >> 1) * major_step + (major & 1)
        a = b = 0
        for _ in range(minors):
            v = data[at]
            at += minor_step
            if at >= size:
                at -= size
            a = TWO[a ^ v]
            b ^= v
        a = THIRD[TWO[a] ^ b]
        out[major], out[major + majors] = a, a ^ b
    return out


def header(block):
    second, frame = divmod(block + 150, 75)
    return bytes(int(str(v), 16) for v in (second // 60, second % 60, frame)) + b'\2'


# A sector without its place on the disc: subheader, data, and the checks. In
# mode 2 the header does not take part in them, so they stay right wherever it goes.
def sector(data, submode=DATA, number=0, channel=0, coding=0):
    sub = bytes((number, channel, submode, coding)) * 2
    if submode & FORM2:
        body = sub + data.ljust(2324, b'\0')
        return body + edc(body)
    body = sub + data.ljust(2048, b'\0')
    body += edc(body)
    code = b'\0' * 4 + body
    code += parity(code, 86, 24, 2, 86)
    return code[4:] + parity(code, 52, 43, 86, 88)


# The last sector of a file has the bits for its end. A list is one of sectors that are made already.
def sectors(data, number=0):
    if isinstance(data, list):
        return data
    count = max(1, (len(data) + 2047) // 2048)
    return [sector(data[i * 2048:i * 2048 + 2048], DATA | (EOR | EOF if i + 1 == count else 0), number)
            for i in range(count)]


def text(value, size):
    assert len(value) <= size, value
    return value.encode('ascii').ljust(size)


# The CD-i track: a label at 16, 2250 message sectors behind it if there are
# to be any, the path table, the directories, the files.
def cdi_track(files, app, volume, messages):
    tree = {(): {}}
    for name, data in files:
        parts = tuple(name.upper().strip('/').split('/'))
        assert all(parts), name
        for i in range(1, len(parts)):
            tree.setdefault(parts[:i], {})
            assert tree[parts[:i - 1]].setdefault(parts[i - 1], None) is None, name + ' is in a file'
        assert parts[-1] not in tree[parts[:-1]], name + ' is there twice'
        tree[parts[:-1]][parts[-1]] = data

    # Breadth first, by the number of the parent, then by name.
    order = [()]
    for d in order:
        order += [d + (n,) for n in sorted(tree[d]) if tree[d][n] is None]
    number = {d: i + 1 for i, d in enumerate(order)}

    def record(name, start, size, attributes):
        name += b'\0' * (1 - len(name) % 2)
        r = struct.pack('>BBIIII6BBBHHHB', 0, 0, 0, start, 0, size, *DATE, 0, 0, 0, 0, 0, len(name.rstrip(b'\0')) or 1)
        r += name + struct.pack('>IHHBB', 0, attributes, 0, 0, 0)
        return bytes((len(r),)) + r[1:]

    def directory(d, start):
        out, at = bytearray(), 0
        parent = d[:-1]
        entries = [(b'\0', d), (b'\1', parent)]
        entries += [(n.encode('ascii'), d + (n,)) for n in sorted(tree[d])]
        for name, what in entries:
            attributes = 0x8555 if what in tree else 0x0555
            r = record(name, start.get(what, 0), size.get(what, 0), attributes)
            if len(out) % 2048 + len(r) > 2048:
                out += b'\0' * (-len(out) % 2048)
            out += r
        return bytes(out + b'\0' * (-len(out) % 2048))

    def paths(start):
        out = b''
        for d in order:
            name = d[-1].encode('ascii') if d else b'\0'
            out += struct.pack('>BBIH', len(name), 0, start.get(d, 0), number[d[:-1]]) + name + b'\0' * (len(name) % 2)
        return out

    size = {}
    size.update({d: len(directory(d, {})) for d in order})
    start, at = {}, 18 + messages
    table = at
    at += (len(paths({})) + 2047) // 2048
    contents = []
    for d in order:
        start[d] = at
        at += size[d] // 2048
    for d in order:
        for n in sorted(tree[d]):
            if tree[d][n] is None:
                continue
            start[d + (n,)] = at
            size[d + (n,)] = 2048 * len(tree[d][n]) if isinstance(tree[d][n], list) else len(tree[d][n])
            contents.append(tree[d][n])
            at += len(sectors(tree[d][n]))
    total = at

    path_table = paths(start)
    label = bytearray(2048)

    def put(position, value):  # positions as in the book, from one
        label[position - 1:position - 1 + len(value)] = value

    put(1, b'\1CD-I \1\0')
    put(9, text('CD-RTOS', 32))
    put(41, text(volume, 32))
    put(85, struct.pack('>I', total))
    put(123, struct.pack('>HHH', 1, 0, 1))
    put(131, struct.pack('>H', 2048))
    put(137, struct.pack('>I', len(path_table)))
    put(149, struct.pack('>I', table))
    for position, length in ((191, 128), (319, 128), (447, 128), (703, 32), (740, 32), (777, 32)):
        put(position, b' ' * length)
    put(575, text(app, 128))
    put(814, b'%04d%02d%02d%02d%02d%02d00' % ((1900 + DATE[0],) + DATE[1:]))
    for position in (831, 848, 865):
        put(position, b'0' * 16)
    put(882, b'\1')

    empty = sector(b'', FORM2)
    out = [empty] * 16
    out += [sector(bytes(label), DATA | EOR), sector(b'\xffCD-I \1', DATA | EOR | EOF)]
    out += [empty] * messages
    out += sectors(path_table)
    for d in order:
        out += sectors(directory(d, start))
    for data in contents:
        out += sectors(data)
    assert len(out) == total
    return out


# The PlayStation's side, ISO 9660: SYSTEM.CNF, the loader, and the track.
def ps1_disc(exe, track, license_sectors, volume, pad=9000):
    both = lambda f, v: struct.pack('<' + f, v) + struct.pack('>' + f, v)
    cnf = b'BOOT=cdrom:\\CDI.EXE;1\r\nTCB=4\r\nEVENT=10\r\nSTACK=801FFFF0\r\n'
    files = [('SYSTEM.CNF;1', sectors(cnf), len(cnf)), ('CDI.EXE;1', sectors(exe), len(exe)),
             ('CDI.IMG;1', track, len(track) * 2048)]
    root, at, place = 22, 23, {}
    for name, body, _ in files:
        place[name] = at
        at += len(body)
    # Empty sectors behind it all: a drive that jumps close to the end of the disc can
    # go too far and not find back.
    total = at + pad

    def record(name, start, size, form):
        name += b'\0' * (1 - len(name) % 2)
        directory = len(name) == 1 and name[0] < 2
        r = both('I', start) + both('I', size) + bytes(DATE) + b'\0' + bytes((2 if directory else 0, 0, 0)) + both('H', 1)
        r += bytes((len(name.rstrip(b'\0')) or 1,)) + name
        r += struct.pack('>IH2sB5x', 0, form, b'XA', 0)
        return bytes((len(r) + 2, 0)) + r

    here = record(b'\0', root, 2048, 0x8D55)
    listing = here + record(b'\1', root, 2048, 0x8D55)
    for name, body, size in sorted(files):
        listing += record(name.encode('ascii'), place[name], size, 0x2555 if name == 'CDI.IMG;1' else 0x0D55)

    pvd = bytearray(2048)

    def put(position, value):
        pvd[position:position + len(value)] = value

    put(0, b'\1CD001\1')
    put(8, text('PLAYSTATION', 32) + text(volume, 32))
    put(80, both('I', total))
    put(120, both('H', 1) + both('H', 1) + both('H', 2048) + both('I', 10))
    put(140, struct.pack('<II', 18, 19) + struct.pack('>II', 20, 21))
    put(156, struct.pack('BB', 34, 0) + both('I', root) + both('I', 2048) + bytes(DATE) +
        b'\0\2\0\0' + both('H', 1) + b'\1\0')
    put(190, b' ' * 128 * 3 + text('PLAYSTATION', 128) + b' ' * 37 * 3)
    put(813, (b'%04d%02d%02d%02d%02d%02d00\0' % ((1900 + DATE[0],) + DATE[1:])) + (b'0' * 16 + b'\0') * 3 + b'\1')
    put(1024, b'CD-XA001')

    out = license_sectors
    out += [sector(bytes(pvd), DATA | EOR), sector(b'\xffCD001\1', DATA | EOR | EOF)]
    out += sectors(struct.pack('<BBIHBB', 1, 0, root, 1, 0, 0)) * 2
    out += sectors(struct.pack('>BBIHBB', 1, 0, root, 1, 0, 0)) * 2
    out += sectors(listing)
    for _, body, _ in files:
        out += body
    out += [sector(b'', FORM2)] * pad
    assert len(out) == total
    return out


def license_data(name):
    if not name:
        return [sector(b'', FORM2)] * 16
    data = open(name, 'rb').read()
    for size in (2352, 2336, 2048):
        if len(data) >= size * 16 and (size == 2352) == data.startswith(SYNC):
            break
    out = []
    for i in range(16):
        s = data[i * size:i * size + size]
        out.append(sector(s) if size == 2048 else s[size - 2336:])
    return out


def write(name, sectors):
    with open(name + '.bin', 'wb') as f:
        for i, s in enumerate(sectors):
            assert len(s) == SECTOR - 16
            f.write(SYNC + header(i) + s)
    with open(name + '.cue', 'w') as f:
        name = name.rsplit('/', 1)[-1]
        f.write(f'FILE "{name}.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')


def main():
    p = argparse.ArgumentParser()
    p.add_argument('-exe', help='the loader, a .ps-exe')
    p.add_argument('-o', required=True, help='name of the .bin and the .cue, without that')
    p.add_argument('-app', default='FOX', help='path of the program to start, on the CD-i track')
    p.add_argument('-volume', default='PS1-CDI')
    p.add_argument('-track', help='take this CD-i track, whole sectors of 2352 bytes')
    p.add_argument('-messages', type=int, default=0, help='message sectors; a disc for a player has 2250')
    p.add_argument('-label', action='store_true', help='only make the CD-i track')
    p.add_argument('-pad', type=int, default=9000, help='empty sectors at the end')
    p.add_argument('-license', help='what comes in front on a PlayStation disc')
    p.add_argument('files', nargs='*', help='NAME=file, or DIRECTORY/NAME=file')
    a = p.parse_args()

    if a.track:
        data = open(a.track, 'rb').read()
        assert len(data) % SECTOR == 0 and data.startswith(SYNC), 'not an image of whole sectors'
        track = [data[i + 16:i + SECTOR] for i in range(0, len(data), SECTOR)]
    else:
        track = cdi_track([(n, open(f, 'rb').read()) for n, f in (v.split('=', 1) for v in a.files)], a.app, a.volume,
                          a.messages)
    out = track
    if not a.label:
        exe = open(a.exe, 'rb').read()
        assert exe.startswith(b'PS-X EXE'), 'not a .ps-exe'
        exe += b'\0' * (-len(exe) % 2048)
        out = ps1_disc(exe, track, license_data(a.license), a.volume, a.pad)
    write(a.o, out)
    print(f'{len(out)} sectors, {len(track)} of them the CD-i track')


if __name__ == '__main__':
    main()
