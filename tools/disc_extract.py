#!/usr/bin/env python3
"""Extract main.dol and the game module (shared/mgso*.rel) of a plain or NKit GameCube ISO into a
folder, as tools/region_match.py and the build read them (orig/<ID>: main.dol + the module).
    python tools/disc_extract.py <disc image> orig/<ID>
"""
import os
import struct
import sys


def be32(b, o):
    return struct.unpack('>I', b[o:o + 4])[0]


path, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
f = open(path, 'rb')
h = f.read(0x440)
dol_off, fst_off, fst_size = be32(h, 0x420), be32(h, 0x424), be32(h, 0x428)
f.seek(dol_off)
dh = f.read(0x100)
offs = struct.unpack('>18I', dh[0:0x48])
sizes = struct.unpack('>18I', dh[0x90:0xD8])
dol_size = max(o + s for o, s in zip(offs, sizes) if s)
f.seek(dol_off)
open(os.path.join(out, 'main.dol'), 'wb').write(f.read(dol_size))
f.seek(fst_off)
fst = f.read(fst_size)
n = be32(fst, 8)
strtab = fst[n * 12:]
prefix, ends = [''], [n]
for i in range(1, n):
    while ends and i >= ends[-1]:
        ends.pop()
        prefix.pop()
    e = fst[i * 12:(i + 1) * 12]
    noff = (e[1] << 16) | (e[2] << 8) | e[3]
    nm = strtab[noff:strtab.index(b'\0', noff)].decode('ascii', 'replace')
    if e[0]:
        prefix.append(prefix[-1] + nm + '/')
        ends.append(be32(e, 8))
    elif nm.endswith('.rel'):
        f.seek(be32(e, 4))
        open(os.path.join(out, nm), 'wb').write(f.read(be32(e, 8)))
        print('module', prefix[-1] + nm, be32(e, 8))
print('main.dol', dol_size, 'id', h[:6].decode())
