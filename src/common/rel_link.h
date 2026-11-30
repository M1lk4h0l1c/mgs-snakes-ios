// Linking a relocatable module (REL) the way the SDK's OSLink does: its relocations against
// itself and against main.dol (module 0: absolute addresses) applied to a copy of the file.
// The recompiler links the game's module ahead of time with it (image.h, layout.txt "rel"); the
// runtime links the disc's module again at the addresses the game gave it, to know the code the
// game loaded (code_patch.cpp: code mods and changed discs).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rel {

struct Section {
    uint32_t index = 0;    // the module's section number
    uint32_t addr = 0;     // where it is linked (module + file offset; the bss: bssAddr)
    uint32_t size = 0;
    uint32_t fileOff = 0;  // in the file (0: the bss, no data)
    bool exec = false;
};

struct Linked {
    uint32_t id = 0, bssSize = 0;
    std::vector<Section> sections;  // the ones with a size
    std::vector<uint32_t> entries;  // prolog, epilog, unresolved
};

// `file` is linked in place (only bytes of sections in the file change).
inline bool link(std::vector<uint8_t>& file, uint32_t moduleAddr, uint32_t bssAddr, Linked& out, std::string& err,
                 const std::string& name = "module") {
    auto rd = [&](size_t o) -> uint32_t {
        if (o + 4 > file.size()) return 0;
        return uint32_t(file[o]) << 24 | uint32_t(file[o + 1]) << 16 | uint32_t(file[o + 2]) << 8 | file[o + 3];
    };
    auto rd16 = [&](size_t o) -> uint32_t { return o + 2 > file.size() ? 0 : uint32_t(file[o]) << 8 | file[o + 1]; };
    if (file.size() < 0x40) {
        err = name + " is too short for a module";
        return false;
    }
    const uint32_t id = rd(0x00), numSections = rd(0x0C), secInfo = rd(0x10), version = rd(0x1C);
    const uint32_t impOff = rd(0x28), impSize = rd(0x2C);
    if (version < 1 || version > 3 || numSections == 0 || numSections > 64 || uint64_t(secInfo) + numSections * 8 > file.size()) {
        err = name + ": not a module this program knows (version " + std::to_string(version) + ")";
        return false;
    }
    // section addresses as linked: data in the file goes to module + offset, the bss section
    // (no file data) to bssAddr
    std::vector<uint32_t> secAddr(numSections, 0), secOff(numSections, 0), secSize(numSections, 0);
    std::vector<bool> secExec(numSections, false);
    for (uint32_t i = 0; i < numSections; i++) {
        const uint32_t off = rd(secInfo + i * 8), size = rd(secInfo + i * 8 + 4);
        secSize[i] = size;
        secExec[i] = off & 1;
        secOff[i] = off & ~1u;
        if (!size) continue;
        if (secOff[i]) {
            if (uint64_t(secOff[i]) + size > file.size()) {
                err = name + ": section " + std::to_string(i) + " runs past the end of the file";
                return false;
            }
            secAddr[i] = moduleAddr + secOff[i];
        } else {
            secAddr[i] = bssAddr;
        }
    }
    auto patch = [&](uint32_t sec, uint32_t offInSec, int type, uint32_t value, uint32_t where) -> bool {
        if (sec >= numSections || !secOff[sec]) return true;  // bss: nothing stored yet
        const size_t o = size_t(secOff[sec]) + offInSec;
        const uint32_t width = type >= 3 && type <= 6 ? 2 : 4;
        if (type != 0 && (uint64_t(offInSec) + width > secSize[sec] || o + width > file.size())) return false;
        auto w32 = [&](uint32_t v) {
            file[o] = uint8_t(v >> 24), file[o + 1] = uint8_t(v >> 16), file[o + 2] = uint8_t(v >> 8), file[o + 3] = uint8_t(v);
        };
        auto w16 = [&](uint32_t v) { file[o] = uint8_t(v >> 8), file[o + 1] = uint8_t(v); };
        switch (type) {
        case 0: break;                                                                   // R_PPC_NONE
        case 1: w32(value); break;                                                      // ADDR32
        case 2: w32((rd(o) & 0xFC000003u) | (value & 0x03FFFFFCu)); break;              // ADDR24
        case 3: case 4: w16(value & 0xFFFF); break;                                     // ADDR16, ADDR16_LO
        case 5: w16(value >> 16); break;                                                // ADDR16_HI
        case 6: w16(((value >> 16) + ((value & 0x8000) ? 1 : 0)) & 0xFFFF); break;      // ADDR16_HA
        case 10: w32((rd(o) & 0xFC000003u) | ((value - where) & 0x03FFFFFCu)); break;   // REL24
        case 11: w32((rd(o) & 0xFFFF0003u) | ((value - where) & 0x0000FFFCu)); break;   // REL14
        default: return false;
        }
        return true;
    };
    for (uint32_t i = 0; i + 8 <= impSize; i += 8) {
        const uint32_t impId = rd(impOff + i), relocs = rd(impOff + i + 4);
        uint32_t sec = 0, off = 0;
        for (size_t p = relocs; p + 8 <= file.size(); p += 8) {
            const uint32_t delta = rd16(p), type = file[p + 2], symSec = file[p + 3], addend = rd(p + 4);
            off += delta;
            if (type == 203) break;     // R_DOLPHIN_END
            if (type == 201) continue;  // R_DOLPHIN_NOP (a long skip)
            if (type == 202) {          // R_DOLPHIN_SECTION
                sec = symSec;
                off = 0;
                continue;
            }
            uint32_t value;
            if (impId == 0) value = addend;  // main.dol: absolute
            else if (impId == id && symSec < numSections) value = secAddr[symSec] + addend;
            else {
                err = name + ": relocation against module " + std::to_string(impId) + ", which is not linked here";
                return false;
            }
            if (sec >= numSections) {
                err = name + ": relocation in a section that does not exist";
                return false;
            }
            if (!patch(sec, off, int(type), value, secAddr[sec] + off)) {
                err = name + ": relocation type " + std::to_string(type) + " is not supported";
                return false;
            }
        }
    }
    out = {};
    out.id = id;
    out.bssSize = rd(0x20);
    for (uint32_t i = 0; i < numSections; i++) {
        if (!secSize[i]) continue;
        out.sections.push_back({i, secAddr[i], secSize[i], secOff[i], bool(secExec[i])});
    }
    // prolog, epilog, unresolved: section index (u8) + offset (u32) each
    for (int k = 0; k < 3; k++) {
        const uint32_t sec = file[0x30 + k], off = rd(0x34 + 4 * k);
        if (sec && sec < numSections && secOff[sec] && secExec[sec]) out.entries.push_back(secAddr[sec] + off);
    }
    return true;
}

}  // namespace rel
