#!/usr/bin/env python3
# cio.py <name>: makes a disc for cio.s, <name>.bin and <name>.cue, with the CD-i track only.
import os
import sys

import files

with open(os.path.join(files.here, 'cio.mod'), 'rb') as f:
    program = ('CIO', f.read())
files.mkdisc.write(sys.argv[1], files.mkdisc.cdi_track([program] + files.files[1:3], 'CIO', 'CIO', 10))
