// OS-level hooks: the game's debug output and halts.
#include <cstdio>
#include <cstring>
#include <string>

#include "runtime.h"

namespace rt {

namespace {
// printf-style formatting of a guest call: integers from r4 (or r3 with fmtReg=3) onward,
// then the stack's parameter area; doubles from f1 onward (PowerPC EABI varargs).
std::string guestFormat(Ctx& c, u32 fmtAddr, u32 firstReg) {
    std::string out;
    u32 gpr = firstReg, fpr = 1, stackArg = c.r[1] + 8;
    auto nextInt = [&]() -> u32 {
        if (gpr <= 10) return c.r[gpr++];
        const u32 v = rd32(stackArg);
        stackArg += 4;
        return v;
    };
    auto nextDouble = [&]() -> double {
        if (fpr <= 8) return c.f[fpr++];
        stackArg = (stackArg + 7) & ~7u;
        const double v = bdbl(rd64(stackArg));
        stackArg += 8;
        return v;
    };
    for (u32 p = fmtAddr; out.size() < 4096; p++) {
        const char ch = char(rd8(p));
        if (!ch) break;
        if (ch != '%') {
            out += ch;
            continue;
        }
        std::string spec = "%";
        char t;
        for (;;) {
            t = char(rd8(++p));
            if (!t) return out;
            if (t == '*') {
                spec += std::to_string(s32(nextInt()));
                continue;
            }
            if (strchr("-+ #0123456789.", t)) {
                spec += t;
                continue;
            }
            if (t == 'h' || t == 'l' || t == 'L' || t == 'z' || t == 'j' || t == 't') continue;  // ints are 32-bit
            break;
        }
        char buf[512];
        switch (t) {
        case '%': out += '%'; continue;
        case 'd': case 'i': spec += 'd'; snprintf(buf, sizeof buf, spec.c_str(), s32(nextInt())); break;
        case 'u': case 'x': case 'X': case 'o': spec += t; snprintf(buf, sizeof buf, spec.c_str(), nextInt()); break;
        case 'c': spec += 'c'; snprintf(buf, sizeof buf, spec.c_str(), int(nextInt() & 0xFF)); break;
        case 'p': snprintf(buf, sizeof buf, "0x%08X", nextInt()); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            spec += t;
            snprintf(buf, sizeof buf, spec.c_str(), nextDouble());
            break;
        case 's': {
            const u32 s = nextInt();
            std::string str;
            if (!s) str = "(null)";
            else
                for (u32 q = s; str.size() < 1024; q++) {
                    const char k = char(rd8(q));
                    if (!k) break;
                    str += k;
                }
            spec += 's';
            snprintf(buf, sizeof buf, spec.c_str(), str.c_str());
            break;
        }
        default: snprintf(buf, sizeof buf, "%%%c", t); break;
        }
        out += buf;
    }
    return out;
}

void report(const std::string& text) {
    std::string t = text;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    if (!t.empty()) logf("game", "%s", t.c_str());
}
}  // namespace

void hle_OSReport(Ctx& c) { report(guestFormat(c, c.r[3], 4)); }

void hle_OSPanic(Ctx& c) {
    // OSPanic(file, line, fmt, ...)
    std::string file;
    for (u32 q = c.r[3]; q && file.size() < 256; q++) {
        const char k = char(rd8(q));
        if (!k) break;
        file += k;
    }
    fatal("the game panicked at %s:%u: %s", file.c_str(), c.r[4], guestFormat(c, c.r[5], 6).c_str());
}

void hle_PPCHalt(Ctx& c) { fatal("the game halted (PPCHalt, called from %08X)", c.lr); }

// RealMode(addr) (2003 SDK, __OSInitMemoryProtection): turns translation off with an rfi into
// the physical address of a BAT setup routine (Config24MB / Config48MB by the simulated memory
// size), which writes the BATs for that much memory and returns to RealMode's caller with
// another rfi, translation on. The runtime maps memory itself (memory.cpp: MEM1 at 0x80000000
// and 0xC0000000, the rest of the BAT window committed on touch) and never reads the BATs, so
// the setup is left out: back to the caller. (Red Three)
// The SDK VM library's SDR1 setter (msr r3 = the MSR with translation off, SDR1 r4): rfi to its
// own physical address, mtsdr1 r4 between syncs, rfi back with translation on. The runtime has
// no real mode: set SDR1 (vm.cpp walks the page table it names) and return.
void hle_VMSetSdr1(Ctx& c) {
    mtspr(c, 25, c.r[4]);
    logf("vm", "SDR1 = %08X (the VM library's page table)", c.r[4]);
}

void hle_RealMode(Ctx& c) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        logf("os", "BAT setup %08X in real mode (from %08X) left out", c.r[3], c.lr);
    }
}

}  // namespace rt
