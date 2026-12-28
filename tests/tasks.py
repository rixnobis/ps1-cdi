#!/usr/bin/env python3
# tasks.py <name> [<loader.ps-exe>]: makes the disc for tasks.s, <name>.bin and <name>.cue. Without a loader
# it has the CD-i track only.
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'tools'))
import mkdisc  # noqa: E402

files = [('TASKS', open(os.path.join(here, 'tasks.mod'), 'rb').read()),
         ('NUMBERS.BIN', struct.pack('>65536H', *range(65536)))]
track = mkdisc.cdi_track(files, 'TASKS', 'TASKS', 10)
if len(sys.argv) > 2:
    exe = open(sys.argv[2], 'rb').read()
    track = mkdisc.ps1_disc(exe + b'\0' * (-len(exe) % 2048), track, mkdisc.license_data(None), 'TASKS')
mkdisc.write(sys.argv[1], track)
