#!/usr/bin/env python3
# Finds functions of one GameCube executable in another by their code, with the parts that
# change between links masked out: call/jump targets, small-data offsets (r2/r13) and
# address halves (lis and the instructions using its register). Used to carry the names Red Two
# identified in Rogue Leader (SDK, MusyX, GSYS VM) over to Rebel Strike.
#
#   python tools/sigmatch.py <from main.dol> <functions.txt> <names: symbols.txt> <to main.dol>
#                            [--embedded-from <addr>] [--embedded-to <addr>] [--min 6] [--game]
#
# --embedded-from / --embedded-to: the address of a DOL image embedded in that executable
# (zlib-compressed, as Rebel Strike's; Rogue Leader's is stored plain: give its address with
# --plain-from); --game: also the names of game code (VM addresses), not only the SDK's.
#
# functions.txt is the recompiler's list (<addr> <instructions> [name]) of the first game, for
# function sizes; names come from its symbols.txt. Prints "<new addr> <name>  # <how>" lines.
import struct
import sys
import zlib


def dol_sections(d, base=0):
    off = struct.unpack(">18I", d[base:base + 72])
    addr = struct.unpack(">18I", d[base + 72:base + 144])
    size = struct.unpack(">18I", d[base + 144:base + 216])
    return [(base + off[i], addr[i], size[i], i < 7) for i in range(18) if size[i]]


class Image:
    def __init__(self, path, embedded=None, plain=None):
        self.d = bytearray(open(path, "rb").read())
        self.secs = dol_sections(self.d)
        if plain is not None:  # an uncompressed DOL image at that address (Rogue Leader)
            base = self.file_off(plain)
            self.secs += dol_sections(self.d, base)
        if embedded is not None:  # zlib-compressed DOL image at that address (Rebel Strike)
            fo = self.file_off(embedded)
            csz, usz = struct.unpack(">2I", self.d[fo:fo + 8])
            img = zlib.decompress(bytes(self.d[fo + 8:fo + 8 + csz]))
            base = len(self.d)
            self.d += img
            self.secs += dol_sections(self.d, base)

    def file_off(self, a):
        for o, s, n, _ in self.secs:
            if s <= a < s + n:
                return o + a - s
        return None

    def text_ranges(self):
        return [(o, s, n) for o, s, n, t in self.secs if t]

    def words(self, a, n):
        fo = self.file_off(a)
        if fo is None:
            return None
        return list(struct.unpack(">%dI" % n, self.d[fo:fo + 4 * n]))


DFORM = {14, 15, 24, 25, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55,
         56, 57, 60, 61}


def mask(words):
    out = []
    lis = set()
    for w in words:
        op = w >> 26
        rd = (w >> 21) & 31
        ra = (w >> 16) & 31
        m = w
        if op == 18:  # b / bl
            m = w & 0xFC000003
        elif op == 15 and ra == 0:  # lis: an address half
            m = w & 0xFFFF0000
            lis.add(rd)
        elif op in DFORM:
            if ra in (2, 13) or ra in lis:
                m = w & 0xFFFF0000
            if op in (14, 15, 24, 25, 32, 33, 34, 35, 40, 41, 42, 43, 46) and rd in lis and rd != ra:
                lis.discard(rd)  # overwritten
        out.append(m)
    return out


def main(argv):
    if len(argv) < 5:
        print(__doc__ if __doc__ else "usage: sigmatch.py <from dol> <functions.txt> <symbols.txt> <to dol>")
        return 2
    emb = None
    emb_from = None
    plain_from = None
    game = False
    mn = 6
    i = 5
    while i < len(argv):
        if argv[i] == "--embedded-to":
            emb = int(argv[i + 1], 16)
            i += 2
        elif argv[i] == "--embedded-from":
            emb_from = int(argv[i + 1], 16)
            i += 2
        elif argv[i] == "--plain-from":
            plain_from = int(argv[i + 1], 16)
            i += 2
        elif argv[i] == "--game":
            game = True
            i += 1
        elif argv[i] == "--min":
            mn = int(argv[i + 1])
            i += 2
        else:
            i += 1
    src = Image(argv[1], emb_from, plain_from)
    sizes = {}
    for ln in open(argv[2]):
        p = ln.split()
        if len(p) >= 2 and not ln.startswith("#"):
            sizes[int(p[0], 16)] = int(p[1])
    names = []
    for ln in open(argv[3]):
        p = ln.split("#")[0].split()
        if len(p) >= 2:
            names.append((int(p[0], 16), p[1]))
    dst = Image(argv[4], emb)
    # index the target's text by the masked first 4 words at every aligned address
    tw = []
    for o, s, n in dst.text_ranges():
        ws = list(struct.unpack(">%dI" % (n // 4), dst.d[o:o + n - n % 4]))
        tw.append((s, ws, mask(ws)))
    for a, name in names:
        n = sizes.get(a)
        if not n:
            print("%-8s %s  # no size in functions.txt" % ("?", name))
            continue
        if a & 0xFF000000 != 0x80000000 and not game:
            continue  # game code: not carried over
        sw = src.words(a, n)
        if sw is None:
            continue
        sm = mask(sw)
        k = min(n, max(mn, 4))
        best = []
        for s, ws, ms in tw:
            # full match first, then the longest prefix match
            first = sm[:k]
            for j in range(0, len(ms) - k + 1):
                if ms[j:j + k] == first:
                    L = k
                    while L < n and j + L < len(ms) and ms[j + L] == sm[L]:
                        L += 1
                    best.append((L, s + 4 * j))
        if not best:
            print("%-8s %s  # not found (first %d words)" % ("?", name, k))
            continue
        best.sort(reverse=True)
        top = [b for b in best if b[0] == best[0][0]]
        tag = "exact" if best[0][0] == n else "prefix %d/%d" % (best[0][0], n)
        many = "" if len(top) == 1 else " (%d places: %s)" % (len(top), " ".join("%08X" % t[1] for t in top[:4]))
        print("%08X %s  # %s, from %08X%s" % (top[0][1], name, tag, a, many))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
