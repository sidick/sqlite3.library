#!/usr/bin/env python3
"""toolchain-stamp.py TOOLCHAIN CC STAMP: identify the toolchain in STAMP, which is written only when that changes.

The identity is the path, the compiler make uses (CC) and a hash of every file's name, size and date: programs, headers and libraries alike.
Dates are compared with what they were, not with the outputs', so a toolchain unpacked with old dates counts too.
"""
import hashlib, os, sys

top, cc, stamp = sys.argv[1:]
if not os.path.exists(os.path.join(top, 'bin/m68k-amigaos-gcc')):
    sys.exit('no m68k-amigaos-gcc in %s/bin (set TOOLCHAIN)' % top)
files, seen = [], set()
for d, subdirs, names in os.walk(top, followlinks=True):
    real = os.path.realpath(d)
    if real in seen:            # the NDK's include/SDI is a link to its own directory
        subdirs[:] = []
        continue
    seen.add(real)
    subdirs.sort()
    for name in names:
        path = os.path.join(d, name)
        if not name.startswith('.') and os.path.exists(path):     # (.DS_Store)
            st = os.stat(path)
            files.append('%s %d %d' % (path, st.st_size, st.st_mtime_ns))
new = '%s\n%s\n%s\n' % (top, cc, hashlib.sha256(os.fsencode('\n'.join(sorted(files)))).hexdigest())
try:
    old = open(stamp).read()
except OSError:
    old = None
if new != old:
    tmp = '%s.%d' % (stamp, os.getpid())
    with open(tmp, 'w') as f:
        f.write(new)
    os.replace(tmp, stamp)
