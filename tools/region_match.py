#!/usr/bin/env python3
"""Match the USA release of Metal Gear Solid: The Twin Snakes (GGSEA4) against another (Europe
GGSPA4, Japan GGSJA4) and write that release's config/<ID>/symbols.txt: every symbol of
config/GGSEA4/symbols.txt at the same function / code / data in the other release.

    python tools/region_match.py symbols <ID> <mgsrecomp>
        orig/GGSEA4 and orig/<ID> hold each release's main.dol and game module (tools/disc_extract.py);
        config/<ID>/layout.txt names the module and its bss. Lines marked '# manual' in the old
        symbols.txt are kept as they are (hand-checked addresses win).
    python tools/region_match.py <usa linked.dol> <usa functions.txt> <other linked.dol>
                                 <other functions.txt> <out map.txt> [--addrs <file>]

The images are main.dol with the module linked in (tools/relimage.py), both at the same placeholder
bss (MODULE_BSS) so offsets in it line up; a translated bss address then moves to the release's own
bss (its layout.txt). functions.txt comes from mgsrecomp (<gen dir>/functions.txt). Functions are
matched by their instructions with addresses masked out (branch targets, lis/addi pairs, r2 / r13
offsets), first by unique fingerprints, then through the call graph and by order between matched
neighbours. Matched pairs vote for data addresses (the full address each instruction pair builds,
on both sides). (From Red Two's tools/region_match.py.)
"""
import bisect
import collections
import difflib
import hashlib
import struct
import sys


# The game module's bss as tools/relimage.py links it (the same placeholder in every release's
# linked image, so offsets in it line up): 0x68110 bytes at the USA heap address
MODULE_BSS = (0x8054A180, 0x68110)


# --- images -------------------------------------------------------------------------------
class Image:
    def __init__(self, path, embedded=0):
        self.b = open(path, "rb").read()
        self.secs = []  # (addr, size, fileoff, text)
        self._load(0, True)
        cont = self.find(embedded)
        if cont:
            a, s, o, t = cont
            base = o + embedded - a
            self.secs.remove(cont)
            self.secs.append((a, s, o, False))  # the container is data now
            self._load(base, False)
        self.secs.sort()
        if not hasattr(self, "vbss"):
            self.vbss = MODULE_BSS  # the game module's bss (tools/relimage.py --bss)
        self.r2 = self.r13 = None
        self._find_sda()

    def _load(self, base, top):
        h = self.b[base:base + 0xE4]
        offs = struct.unpack(">18I", h[0:0x48])
        addrs = struct.unpack(">18I", h[0x48:0x90])
        sizes = struct.unpack(">18I", h[0x90:0xD8])
        for i in range(18):
            if sizes[i]:
                self.secs.append((addrs[i], sizes[i], base + offs[i], i < 7))
        if top:
            self.bss = struct.unpack(">II", h[0xD8:0xE0])
        else:
            self.vbss = struct.unpack(">II", h[0xD8:0xE0])

    def find(self, addr):
        for s in self.secs:
            if s[0] <= addr < s[0] + s[1]:
                return s
        return None

    def word(self, addr):
        s = self.find(addr)
        if not s:
            return None
        o = s[2] + addr - s[0]
        return struct.unpack(">I", self.b[o:o + 4])[0]

    def _find_sda(self):
        # __init_registers: lis r2,hi / ori r2,r2,lo / lis r13,hi / ori r13,r13,lo
        for a, s, o, t in self.secs:
            if not t or a >= 0x80100000 or a < 0x80000000:
                continue
            for x in range(a, a + s - 4, 4):
                w = self.word(x)
                w2 = self.word(x + 4)
                for reg in (2, 13):
                    if w >> 16 == (15 << 10 | reg << 5) and w2 >> 16 == (24 << 10 | reg << 5 | reg):
                        v = (w & 0xFFFF) << 16 | (w2 & 0xFFFF)
                        if reg == 2 and self.r2 is None:
                            self.r2 = v
                        if reg == 13 and self.r13 is None:
                            self.r13 = v


def load_funcs(path):
    out = []
    for line in open(path):
        if line.startswith("#") or not line.strip():
            continue
        p = line.split()
        out.append((int(p[0], 16), int(p[1])))
    out.sort()
    return out


# --- instruction masking ------------------------------------------------------------------
DFORM_IMM = set(range(32, 56)) | {14, 15, 24, 25, 26, 27, 28, 29, 12, 13, 8, 10, 11, 7, 3}
PSQ = {56, 57, 60, 61}
LOADSTORE = set(range(32, 56)) | PSQ


def sext16(v):
    return v - 0x10000 if v & 0x8000 else v


class Func:
    """A function's instructions, their masked form and the addresses they build."""

    def __init__(self, img, addr, n):
        self.addr = addr
        self.words = []
        for i in range(n):
            w = img.word(addr + 4 * i)
            if w is None:
                break
            self.words.append(w)
        self.masked = []
        self.refs = []  # (index, kind, target): kind 'call' / 'branch' / 'data'
        lis = {}  # reg -> (index, hi)
        for i, w in enumerate(self.words):
            op = w >> 26
            rd = (w >> 21) & 31
            ra = (w >> 16) & 31
            m = w
            if op == 18:
                li = w & 0x03FFFFFC
                if li & 0x02000000:
                    li -= 0x04000000
                tgt = (li if w & 2 else addr + 4 * i + li) & 0xFFFFFFFF
                self.refs.append((i, "call" if w & 1 else "branch", tgt))
                m = w & 0xFC000003
            elif op == 16:
                bd = w & 0xFFFC
                if bd & 0x8000:
                    bd -= 0x10000
                tgt = (bd if w & 2 else addr + 4 * i + bd) & 0xFFFFFFFF
                self.refs.append((i, "branch", tgt))
                m = w & 0xFFFF0003
            elif op == 15 and ra == 0:  # lis
                lis[rd] = (i, w & 0xFFFF)
                m = w & 0xFFFF0000
            elif op in (14, 24) or op in LOADSTORE:
                psq = op in PSQ
                imm = w & (0xFFF if psq else 0xFFFF)
                simm = (imm - 0x1000 if imm & 0x800 else imm) if psq else sext16(imm)
                src = rd if op == 24 else ra  # ori rA,rS,imm reads rS
                base = None
                if op != 24 and src in (2, 13):
                    base = "r%d" % src
                elif src in lis and i - lis[src][0] <= 12 and not (op == 14 and src == 0):
                    base = "lis"
                if base == "lis":
                    v = ((lis[src][1] << 16) + (imm if op == 24 else simm)) & 0xFFFFFFFF
                    self.refs.append((i, "data", v))
                    m = w & (0xFFFFF000 if psq else 0xFFFF0000)
                elif base:
                    self.refs.append((i, base, simm))
                    m = w & (0xFFFFF000 if psq else 0xFFFF0000)
                # registers this instruction writes lose their lis value
                if op == 24:
                    lis.pop(ra, None)
                elif op == 14 or op in (32, 33, 34, 35, 40, 41, 42, 43, 46):
                    lis.pop(rd, None)
                if op in (33, 35, 37, 39, 41, 43, 45, 49, 51, 53, 55, 57, 61):  # update forms
                    lis.pop(ra, None)
            else:
                lis.pop(rd, None)
                if op in (20, 21, 23, 25, 26, 27, 28, 29, 31):  # these write rA
                    lis.pop(ra, None)
            self.masked.append(m)
        self.key = hashlib.sha1(struct.pack(">%dI" % len(self.masked), *self.masked)).hexdigest()
        self.fields = self._field_refs()

    def _field_refs(self):
        """Accesses through a register holding a known address (lis/addi, r2/r13 + offset, copied
        with mr) plus the instruction's offset: (index, kind, value), kind 'data' (absolute) or
        'r2' / 'r13' (offset from it). Linear, ignoring branches: votes, not proof."""
        known = {}  # reg -> (kind, value): 'hi' (lis), 'data', 'r2', 'r13'
        out = []
        for i, w in enumerate(self.words):
            op = w >> 26
            rd = (w >> 21) & 31
            ra = (w >> 16) & 31
            if op == 15 and ra == 0:
                known[rd] = ("hi", (w & 0xFFFF) << 16)
                continue
            if op in (14, 24) or op in LOADSTORE:
                psq = op in PSQ
                imm = w & (0xFFF if psq else 0xFFFF)
                simm = (imm - 0x1000 if imm & 0x800 else imm) if psq else sext16(imm)
                src = rd if op == 24 else ra
                base = None
                if op != 24 and src in (2, 13):
                    base = ("r%d" % src, 0)
                elif src in known and not (op == 14 and src == 0):
                    base = known[src]
                val = None
                if base:
                    kind, b = base
                    if kind == "hi":
                        kind = "data"
                    val = (kind, ((b + (imm if op == 24 else simm)) & 0xFFFFFFFF) if kind == "data" else b + simm)
                    if base[0] != "hi" or True:
                        out.append((i, val[0], val[1]))
                if op == 14:
                    if val:
                        known[rd] = val
                    else:
                        known.pop(rd, None)
                elif op == 24:
                    if val and base[0] == "hi":
                        known[ra] = val
                    else:
                        known.pop(ra, None)
                elif op in (32, 33, 34, 35, 40, 41, 42, 43, 46):
                    known.pop(rd, None)
                if op in (33, 35, 37, 39, 41, 43, 45, 49, 51, 53, 55, 57, 61):
                    known.pop(ra, None)
                continue
            if op == 31 and ((w >> 1) & 0x3FF) == 444 and rd == ((w >> 11) & 31):  # mr rA, rS
                if rd in known:
                    known[ra] = known[rd]
                else:
                    known.pop(ra, None)
                continue
            known.pop(rd, None)
            if op in (20, 21, 23, 25, 26, 27, 28, 29, 31):
                known.pop(ra, None)
        return out


# --- matching -----------------------------------------------------------------------------
class Matcher:
    def __init__(self, a_img, a_funcs, b_img, b_funcs):
        self.A, self.B = a_img, b_img
        self.af = {addr: Func(a_img, addr, n) for addr, n in a_funcs}
        self.bf = {addr: Func(b_img, addr, n) for addr, n in b_funcs}
        self.a_sorted = sorted(self.af)
        self.b_sorted = sorted(self.bf)
        self.fmap = {}  # a -> (b, how)
        self.rmap = {}

    def pair(self, a, b, how):
        if a in self.fmap or b in self.rmap:
            return False
        if len(self.af[a].words) != len(self.bf[b].words) and how != "order-diff":
            return False
        self.fmap[a] = (b, how)
        self.rmap[b] = a
        return True

    def unique(self):
        ak = collections.defaultdict(list)
        bk = collections.defaultdict(list)
        for a, f in self.af.items():
            ak[f.key].append(a)
        for b, f in self.bf.items():
            bk[f.key].append(b)
        for k, al in ak.items():
            bl = bk.get(k)
            if bl and len(al) == 1 and len(bl) == 1:
                self.pair(al[0], bl[0], "unique")

    def callgraph(self):
        changed = True
        while changed:
            changed = False
            for a, (b, how) in list(self.fmap.items()):
                fa, fb = self.af[a], self.bf[b]
                if fa.masked != fb.masked:
                    continue
                ra = [r for r in fa.refs if r[1] == "call"]
                rb = [r for r in fb.refs if r[1] == "call"]
                for x, y in zip(ra, rb):
                    if x[0] != y[0]:
                        continue
                    ta, tb = x[2], y[2]
                    if ta in self.af and tb in self.bf and ta not in self.fmap and tb not in self.rmap:
                        if self.af[ta].key == self.bf[tb].key and self.pair(ta, tb, "call"):
                            changed = True

    def order(self):
        """Between two matched neighbours, functions in the same order with the same length
        (or the same fingerprint) are the same functions."""
        anchors = sorted((a, b) for a, (b, _) in self.fmap.items())
        for (a0, b0), (a1, b1) in zip(anchors, anchors[1:]):
            if b1 <= b0:
                continue
            ia0 = bisect.bisect_right(self.a_sorted, a0)
            ia1 = bisect.bisect_left(self.a_sorted, a1)
            ib0 = bisect.bisect_right(self.b_sorted, b0)
            ib1 = bisect.bisect_left(self.b_sorted, b1)
            al = self.a_sorted[ia0:ia1]
            bl = self.b_sorted[ib0:ib1]
            if not al or not bl:
                continue
            if len(al) == len(bl):
                for a, b in zip(al, bl):
                    if self.af[a].key == self.bf[b].key:
                        self.pair(a, b, "order")
                    elif abs(len(self.af[a].words) - len(self.bf[b].words)) <= max(8, len(self.af[a].words) // 4):
                        self.pair(a, b, "order-diff")
            else:
                # different counts: align by fingerprint
                sm = difflib.SequenceMatcher(None, [self.af[a].key for a in al], [self.bf[b].key for b in bl], autojunk=False)
                for blk in sm.get_matching_blocks():
                    for k in range(blk.size):
                        self.pair(al[blk.a + k], bl[blk.b + k], "order")

    def run(self):
        self.unique()
        for _ in range(4):
            self.callgraph()
            self.order()

    # --- address translation ------------------------------------------------------------
    def insn_map(self, a):
        """Instruction index map of a matched function (equal or aligned)."""
        b, how = self.fmap[a]
        fa, fb = self.af[a], self.bf[b]
        if fa.masked == fb.masked:
            return {i: i for i in range(len(fa.masked))}, b, "same"
        sm = difflib.SequenceMatcher(None, fa.masked, fb.masked, autojunk=False)
        m = {}
        for tag, i1, i2, j1, j2 in sm.get_opcodes():
            if tag == "equal":
                for k in range(i2 - i1):
                    m[i1 + k] = j1 + k
            elif tag == "replace" and i2 - i1 == j2 - j1:
                # same length, same kinds of instructions: a changed offset or constant
                for k in range(i2 - i1):
                    if fa.words[i1 + k] >> 26 == fb.words[j1 + k] >> 26:
                        m[i1 + k] = j1 + k
        return m, b, "aligned %.2f" % sm.ratio()

    def data_votes(self):
        votes = collections.defaultdict(collections.Counter)
        for a in self.fmap:
            m, b, kind = self.insn_map(a)
            fa, fb = self.af[a], self.bf[b]
            rb = {(r[0]): r for r in fb.refs + fb.fields}
            for r in fa.refs + fa.fields:
                if r[0] not in m:
                    continue
                s = rb.get(m[r[0]])
                if not s:
                    continue
                if r[1] == "data" and s[1] == "data":
                    votes[r[2]][s[2]] += 1
                elif r[1] in ("r2", "r13") and s[1] == r[1]:
                    va = ((self.A.r2 if r[1] == "r2" else self.A.r13) + r[2]) & 0xFFFFFFFF
                    vb = ((self.B.r2 if r[1] == "r2" else self.B.r13) + s[2]) & 0xFFFFFFFF
                    votes[va][vb] += 1
                elif r[1] == "call" and s[1] == "call":
                    pass
        self.dvotes = {a: c.most_common(1)[0] + (sum(c.values()),) for a, c in votes.items()}
        self.dsorted = sorted(self.dvotes)

    def func_of(self, addr):
        i = bisect.bisect_right(self.a_sorted, addr) - 1
        while i >= 0:
            f = self.a_sorted[i]
            if f <= addr < f + 4 * len(self.af[f].words):
                return f
            if addr - f > 0x40000:
                break
            i -= 1
        return None

    def translate(self, addr):
        """(address in B, how) or (None, why)"""
        sec = self.A.find(addr)
        f = self.func_of(addr)
        if f is not None:
            if f not in self.fmap:
                return None, "function %08X not matched" % f
            m, b, kind = self.insn_map(f)
            i = (addr - f) // 4
            if i not in m:
                return None, "instruction %d of %08X has no counterpart (%s)" % (i, f, kind)
            return b + 4 * m[i] + (addr & 3), "code %s+%X -> %08X+%X (%s, %s)" % (
                "%08X" % f, addr - f, b, 4 * m[i], self.fmap[f][1], kind)
        # data: exact vote, else nearest voted address below in the same section
        if addr in self.dvotes:
            v, n, tot = self.dvotes[addr]
            return v, "data exact (%d of %d votes)" % (n, tot)
        i = bisect.bisect_right(self.dsorted, addr) - 1
        if i >= 0:
            base = self.dsorted[i]
            v, n, tot = self.dvotes[base]
            same = sec is not None and sec == self.A.find(base)
            inbss = self.in_bss(addr) and self.in_bss(base) and (self.in_bss(addr) == self.in_bss(base))
            if (same or inbss) and addr - base < 0x2000:
                return v + addr - base, "data near %08X+%X (%d of %d votes)" % (base, addr - base, n, tot)
            return v + addr - base, "data FAR %08X+%X (%d of %d votes)" % (base, addr - base, n, tot)
        return None, "no data votes below"

    def in_bss(self, addr):
        for name, (a, s) in (("bss", self.A.bss), ("vbss", self.A.vbss)):
            if a <= addr < a + s:
                return name
        return None


def read_layout(path):
    """(module disc path, module address, bss address) from a layout.txt rel line"""
    for line in open(path, encoding="utf-8"):
        p = line.split("#")[0].split()
        if len(p) >= 4 and p[0] == "rel":
            return p[1], int(p[2], 16), int(p[3], 16)
    raise SystemExit("%s: no rel line" % path)


def release_image(root, rid, recomp, tmp):
    """(linked DOL path, functions.txt path, bss) of orig/<rid>: mgsrecomp for the function list (no
    symbols or hooks), tools/relimage.py for the image, both with the module at MODULE_BSS"""
    import os
    import subprocess
    mod, maddr, bss = read_layout(os.path.join(root, "config", rid, "layout.txt"))
    src = os.path.join(root, "orig", rid)
    dol = os.path.join(src, "main.dol")
    rel = os.path.join(src, mod.split("/")[-1])
    cfg = os.path.join(tmp, "cfg_" + rid)
    os.makedirs(cfg, exist_ok=True)
    with open(os.path.join(cfg, "layout.txt"), "w") as f:
        f.write("rel %s %08X %08X\n" % (mod, maddr, MODULE_BSS[0]))
    for n in ("symbols.txt", "hooks.txt"):
        open(os.path.join(cfg, n), "w").close()
    out = os.path.join(tmp, "gen_" + rid)
    subprocess.run([recomp, dol, cfg, out, "--files", "1"], check=True, stdout=subprocess.DEVNULL)
    linked = os.path.join(tmp, rid + ".dol")
    subprocess.run([sys.executable, "-I", os.path.join(root, "tools", "relimage.py"), rel, dol, linked,
                    "--addr", "%08X" % maddr, "--bss", "%08X" % MODULE_BSS[0]], check=True, stdout=subprocess.DEVNULL)
    return linked, os.path.join(out, "functions.txt"), bss


def symbols(argv):
    """region_match.py symbols <ID> <mgsrecomp>: (re)writes config/<ID>/symbols.txt"""
    import os
    import re
    import tempfile
    rid, recomp = argv[2], argv[3]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tmp = tempfile.mkdtemp(prefix="region_match_")
    a_dol, a_funcs, _ = release_image(root, "GGSEA4", recomp, tmp)
    b_dol, b_funcs, b_bss = release_image(root, rid, recomp, tmp)
    m = Matcher(Image(a_dol), load_funcs(a_funcs), Image(b_dol), load_funcs(b_funcs))
    m.run()
    m.data_votes()
    print("%s: matched %d of %d functions" % (rid, len(m.fmap), len(m.af)))
    path = os.path.join(root, "config", rid, "symbols.txt")
    manual = {}
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            p = line.split()
            if "# manual" in line and len(p) >= 2 and not line.startswith("#"):
                manual[p[1]] = line.rstrip("\n")
    out = ["# The symbols of config/GGSEA4/symbols.txt in %s (%s), written by tools/region_match.py symbols;" % (rid, REGION_NAMES.get(rid, rid)),
           "# '# manual' lines were checked by hand and are kept. Each comment: the USA address, how it was found.",
           "# Module bss addresses are at this release's bss (layout.txt)."]
    bad = 0
    for line in open(os.path.join(root, "config", "GGSEA4", "symbols.txt"), encoding="utf-8"):
        line = line.rstrip("\n")
        mm = re.match(r"([0-9A-Fa-f]{8})\s+(\S+)\s*(#.*)?$", line)
        if not mm:
            if line.startswith("#") or not line.strip():
                out.append(line)
            continue
        usa, name = int(mm.group(1), 16), mm.group(2)
        if name in manual:
            out.append(manual[name])
            continue
        v, how = m.translate(usa)
        if v is not None and MODULE_BSS[0] <= v < MODULE_BSS[0] + MODULE_BSS[1]:
            v += b_bss - MODULE_BSS[0]  # this release's own bss
        if v is None:
            bad += 1
            out.append("# %-8s %-23s # USA %08X: not found (%s)" % ("????????", name, usa, how))
        else:
            out.append("%08X %-23s # USA %08X: %s" % (v, name, usa, how))
    with open(path, "w", encoding="utf-8", newline="\n") as o:
        o.write("\n".join(out) + "\n")
    print("%s: %d not found, %d kept by hand -> %s" % (rid, bad, len(manual), path))
    return 0


REGION_NAMES = {"GGSEA4": "USA", "GGSPA4": "Europe", "GGSJA4": "Japan"}


def dol_bytes_path(path, tmp, name):
    """A main.dol path for Image: a disc image's DOL is taken out with tools/rvz.py's reader."""
    import os
    with open(path, "rb") as f:
        head = f.read(0x20)
    if head[0x1C:0x20] != b"\xC2\x33\x9F\x3D" and head[:4] not in (b"RVZ\x01", b"WIA\x01"):
        return path  # a main.dol
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import rvz  # noqa: E402
    if head[:4] in (b"RVZ\x01", b"WIA\x01"):
        disc = rvz.Disc(path)
    else:
        class Iso:
            def __init__(self, p):
                self.f = open(p, "rb")

            def read(self, off, n):
                self.f.seek(off)
                return self.f.read(n)
        disc = Iso(path)
    o, s = rvz.sys_files(disc)["main.dol"]
    out = os.path.join(tmp, name)
    with open(out, "wb") as f:
        f.write(disc.read(o, s))
    return out


def main(argv):
    if len(argv) >= 4 and argv[1] == "symbols":
        return symbols(argv)
    if len(argv) < 6:
        print(__doc__)
        return 2
    A = Image(argv[1])
    B = Image(argv[3])
    m = Matcher(A, load_funcs(argv[2]), B, load_funcs(argv[4]))
    m.run()
    m.data_votes()
    hows = collections.Counter(h for _, h in m.fmap.values())
    same = sum(1 for a in m.fmap if m.af[a].masked == m.bf[m.fmap[a][0]].masked)
    print("r2 %08X -> %08X, r13 %08X -> %08X" % (A.r2, B.r2, A.r13, B.r13))
    print("matched %d of %d functions (%s); %d identical after masking" % (len(m.fmap), len(m.af), dict(hows), same))
    print("data addresses with votes: %d" % len(m.dvotes))
    out = open(argv[5], "w")
    addrs = None
    if "--addrs" in argv:
        addrs = []
        for line in open(argv[argv.index("--addrs") + 1]):
            line = line.split("#")[0].strip()
            if line:
                addrs.append(int(line.split()[0], 16))
    if addrs is None:
        for a in sorted(m.fmap):
            b, how = m.fmap[a]
            out.write("%08X %08X # %s\n" % (a, b, how))
    else:
        bad = 0
        for a in addrs:
            v, how = m.translate(a)
            if v is None:
                bad += 1
                out.write("%08X ???????? # %s\n" % (a, how))
            else:
                out.write("%08X %08X # %s\n" % (a, v, how))
        print("%d of %d addresses not translated" % (bad, len(addrs)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
