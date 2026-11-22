#!/usr/bin/env python3
"""A REL module linked at the addresses the game gives it, written as a DOL for tools/ppcdis.py
(the same relocations OSLink applies, as src/recompiler/image.h addRel does).

  python tools/relimage.py <module.rel> <main.dol> <out.dol> [--addr 7F008000] [--bss 8054A180]

The output holds main.dol's sections and the module's: ppcdis then reads both, e.g.
  python tools/ppcdis.py orig/linked.dol 7F193D00 40
Module sections without file data (bss) are left out. Only the game's own module ids are linked:
imports from main.dol (module 0) take absolute addresses.
"""
import struct
import sys


def be32(b, o):
    return struct.unpack(">I", b[o:o + 4])[0]


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    rel = bytearray(open(argv[1], "rb").read())
    dol = open(argv[2], "rb").read()
    addr, bss = 0x7F008000, 0x8054A180
    if "--addr" in argv:
        addr = int(argv[argv.index("--addr") + 1], 16)
    if "--bss" in argv:
        bss = int(argv[argv.index("--bss") + 1], 16)
    mid, nsec, secinfo = be32(rel, 0), be32(rel, 0xC), be32(rel, 0x10)
    imp_off, imp_size = be32(rel, 0x28), be32(rel, 0x2C)
    secs = []  # (file offset, size, exec, address)
    for i in range(nsec):
        off, size = be32(rel, secinfo + i * 8), be32(rel, secinfo + i * 8 + 4)
        foff = off & ~1
        secs.append((foff, size, off & 1, addr + foff if foff else (bss if size else 0)))

    def put16(o, v):
        rel[o:o + 2] = struct.pack(">H", v & 0xFFFF)

    def put32(o, v):
        rel[o:o + 4] = struct.pack(">I", v & 0xFFFFFFFF)

    for i in range(0, imp_size, 8):
        imp_id, p = be32(rel, imp_off + i), be32(rel, imp_off + i + 4)
        sec = off = 0
        while True:
            delta, typ, ssec, addend = struct.unpack(">HBBI", rel[p:p + 8])
            p += 8
            off += delta
            if typ == 203:
                break
            if typ == 201:
                continue
            if typ == 202:
                sec, off = ssec, 0
                continue
            value = addend if imp_id == 0 else secs[ssec][3] + addend
            foff = secs[sec][0]
            if not foff:
                continue
            o, where = foff + off, secs[sec][3] + off
            if typ == 1:
                put32(o, value)
            elif typ == 2:
                put32(o, (be32(rel, o) & 0xFC000003) | (value & 0x03FFFFFC))
            elif typ in (3, 4):
                put16(o, value)
            elif typ == 5:
                put16(o, value >> 16)
            elif typ == 6:
                put16(o, (value >> 16) + (1 if value & 0x8000 else 0))
            elif typ == 10:
                put32(o, (be32(rel, o) & 0xFC000003) | ((value - where) & 0x03FFFFFC))
            elif typ == 11:
                put32(o, (be32(rel, o) & 0xFFFF0003) | ((value - where) & 0xFFFC))
            elif typ != 0:
                raise SystemExit(f"relocation type {typ} not handled")
    # the output DOL: main.dol's sections, then the module's (text slots 0-6, data 7-17)
    offs = list(struct.unpack(">18I", dol[0:0x48]))
    addrs = list(struct.unpack(">18I", dol[0x48:0x90]))
    sizes = list(struct.unpack(">18I", dol[0x90:0xD8]))
    body = bytearray(dol)
    for foff, size, ex, a in secs:
        if not foff or not size:
            continue
        slots = range(0, 7) if ex else range(7, 18)
        slot = next((s for s in slots if not sizes[s]), None)
        if slot is None:
            raise SystemExit("no free DOL section slot")
        offs[slot], addrs[slot], sizes[slot] = len(body), a, size
        body += rel[foff:foff + size]
    body[0:0xD8] = struct.pack(">18I", *offs) + struct.pack(">18I", *addrs) + struct.pack(">18I", *sizes)
    open(argv[3], "wb").write(body)
    print(f"module {mid} linked at {addr:08X} (bss {bss:08X}) into {argv[3]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
