// DOL executable image.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../common/disc_image.h"

struct Section {
    std::string name;
    uint32_t addr = 0, size = 0, fileOff = 0;
    bool text = false;
    uint32_t end() const { return addr + size; }
};

// FNV-1a, 64 bits: the build's record of the files it was made from (gen/table.cpp), which the
// runtime compares with the disc it runs (its session log says whether they match).
inline uint64_t fnv1a64(const uint8_t* p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

struct Image {
    std::vector<uint8_t> file;
    std::vector<Section> sections;
    uint32_t entry = 0, bssAddr = 0, bssSize = 0;

    bool load(const std::string& path) {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        file.resize(size_t(ftell(f)));
        fseek(f, 0, SEEK_SET);
        if (fread(file.data(), 1, file.size(), f) != file.size()) {
            fclose(f);
            return false;
        }
        fclose(f);
        // A disc image (ISO/GCM with the GameCube magic, or RVZ/WIA): take its main.dol.
        const bool rvz = file.size() >= 4 && (!memcmp(file.data(), "RVZ\x01", 4) || !memcmp(file.data(), "WIA\x01", 4));
        const bool iso = file.size() > 0x440 && file[0x1C] == 0xC2 && file[0x1D] == 0x33 && file[0x1E] == 0x9F && file[0x1F] == 0x3D;
        sourcePath = path;
        if (rvz || iso) {
            std::string err, dol;
            file.clear();
            auto disc = disc::open(path, err);
            if (!disc || !disc::readDol(*disc, dol, err)) {
                fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str());
                return false;
            }
            file.assign(dol.begin(), dol.end());
            fromDisc = true;
            fprintf(stderr, "main.dol from the %s image (%zu bytes)\n", disc->kind(), file.size());
        }
        if (file.size() < 0x100) return false;
        dolHash = fnv1a64(file.data(), file.size());
        auto be = [&](size_t o) {
            return uint32_t(file[o]) << 24 | uint32_t(file[o + 1]) << 16 | uint32_t(file[o + 2]) << 8 | file[o + 3];
        };
        for (int i = 0; i < 18; i++) {
            Section s;
            s.fileOff = be(i * 4);
            s.addr = be(0x48 + i * 4);
            s.size = be(0x90 + i * 4);
            s.text = i < 7;
            s.name = (i < 7 ? "T" : "D") + std::to_string(i < 7 ? i : i - 7);
            if (s.size) sections.push_back(s);
        }
        bssAddr = be(0xD8);
        bssSize = be(0xDC);
        entry = be(0xE0);
        return true;
    }
    // Factor 5's Rogue Leader (the Red Two port this runtime comes from) embeds a second DOL-format image (its main code and data) inside one of
    // the DOL's sections and maps it to virtual addresses (0x7FC00000+) with its own MMU
    // page tables. Add that image's sections at their virtual addresses; the container
    // section stops being code.
    bool addEmbedded(uint32_t at) {
        const Section* c = find(at);
        if (!c) return false;
        const uint32_t base = c->fileOff + (at - c->addr);
        auto be = [&](size_t o) {
            o += base;
            return uint32_t(file[o]) << 24 | uint32_t(file[o + 1]) << 16 | uint32_t(file[o + 2]) << 8 | file[o + 3];
        };
        std::vector<Section> add;
        for (int i = 0; i < 18; i++) {
            Section s;
            s.fileOff = base + be(i * 4);
            s.addr = be(0x48 + i * 4);
            s.size = be(0x90 + i * 4);
            s.text = i < 7;
            s.name = std::string("V") + (i < 7 ? "T" : "D") + std::to_string(i < 7 ? i : i - 7);
            if (!s.size) continue;
            if (s.fileOff + s.size > c->fileOff + c->size) return false;
            add.push_back(s);
        }
        for (auto& s : sections)
            if (s.addr == c->addr) s.text = false;
        sections.insert(sections.end(), add.begin(), add.end());
        embeddedBss.push_back({be(0xD8), be(0xDC)});
        return true;
    }
    std::vector<std::pair<uint32_t, uint32_t>> embeddedBss;

    // A relocatable module (REL) the game links at run time, here linked ahead of time at the
    // addresses it gets (layout.txt "rel <disc path> <module addr> <bss addr>"). The Twin Snakes'
    // own code is shared/mgso.rel: main.dol only holds the SDK and a loader that copies the
    // module to 0x7F008000 (virtual memory), allocates its bss on the heap and calls OSLink.
    // Its relocations are applied here exactly as OSLink applies them at run time (main.dol is
    // module 0: its symbols are absolute addresses), so the code and data the analysis reads
    // are what the game runs. The module's prolog, epilog and unresolved entries become
    // function entries (the loader calls them through pointers).
    std::string sourcePath;  // the disc image or main.dol given on the command line
    bool fromDisc = false;
    std::vector<uint32_t> moreEntries;
    uint64_t dolHash = 0;
    std::vector<uint64_t> relHashes;  // per addRel, of the file as read

    bool readModule(const std::string& name, std::vector<uint8_t>& out, std::string& err) const {
        std::string data;
        if (fromDisc) {
            auto disc = disc::open(sourcePath, err);
            if (!disc || !disc::readFile(*disc, name, data, err)) return false;
        } else {
            // a main.dol on its own: the module next to it (its file name only)
            std::string dir = sourcePath;
            const size_t slash = dir.find_last_of("/\\");
            dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
            const size_t ns = name.find_last_of('/');
            const std::string p = dir + (ns == std::string::npos ? name : name.substr(ns + 1));
            FILE* f = fopen(p.c_str(), "rb");
            if (!f) {
                err = "cannot open " + p;
                return false;
            }
            fseek(f, 0, SEEK_END);
            data.resize(size_t(ftell(f)));
            fseek(f, 0, SEEK_SET);
            const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
            fclose(f);
            if (!ok) {
                err = "cannot read " + p;
                return false;
            }
        }
        out.assign(data.begin(), data.end());
        return true;
    }

    bool addRel(const std::string& name, uint32_t moduleAddr, uint32_t bssAddr, std::string& err) {
        std::vector<uint8_t> rel;
        if (!readModule(name, rel, err)) return false;
        relHashes.push_back(fnv1a64(rel.data(), rel.size()));
        auto rd = [&](size_t o) -> uint32_t {
            if (o + 4 > rel.size()) return 0;
            return uint32_t(rel[o]) << 24 | uint32_t(rel[o + 1]) << 16 | uint32_t(rel[o + 2]) << 8 | rel[o + 3];
        };
        auto rd16 = [&](size_t o) -> uint32_t { return o + 2 > rel.size() ? 0 : uint32_t(rel[o]) << 8 | rel[o + 1]; };
        if (rel.size() < 0x40) {
            err = name + " is too short for a module";
            return false;
        }
        const uint32_t id = rd(0x00), numSections = rd(0x0C), secInfo = rd(0x10), version = rd(0x1C);
        const uint32_t impOff = rd(0x28), impSize = rd(0x2C);
        if (version < 1 || version > 3 || numSections == 0 || numSections > 64 || secInfo + numSections * 8 > rel.size()) {
            err = name + ": not a module this recompiler knows (version " + std::to_string(version) + ")";
            return false;
        }
        // section addresses as linked: data in the file goes to module + offset, the bss
        // section (no file data) to bssAddr
        std::vector<uint32_t> secAddr(numSections, 0), secOff(numSections, 0), secSize(numSections, 0);
        std::vector<bool> secExec(numSections, false);
        for (uint32_t i = 0; i < numSections; i++) {
            const uint32_t off = rd(secInfo + i * 8), size = rd(secInfo + i * 8 + 4);
            secSize[i] = size;
            secExec[i] = off & 1;
            secOff[i] = off & ~1u;
            if (!size) continue;
            if (secOff[i]) {
                if (uint64_t(secOff[i]) + size > rel.size()) {
                    err = name + ": section " + std::to_string(i) + " runs past the end of the file";
                    return false;
                }
                secAddr[i] = moduleAddr + secOff[i];
            } else {
                secAddr[i] = bssAddr;
            }
        }
        // apply the relocations to our copy (only bytes of sections that are in the file)
        auto patch = [&](uint32_t sec, uint32_t offInSec, int type, uint32_t value, uint32_t where) -> bool {
            if (sec >= numSections || !secOff[sec]) return true;  // bss: nothing stored yet
            const size_t o = size_t(secOff[sec]) + offInSec;
            const uint32_t width = type >= 3 && type <= 6 ? 2 : 4;
            if (type != 0 && (uint64_t(offInSec) + width > secSize[sec] || o + width > rel.size())) return false;
            auto w32 = [&](uint32_t v) {
                rel[o] = uint8_t(v >> 24), rel[o + 1] = uint8_t(v >> 16), rel[o + 2] = uint8_t(v >> 8), rel[o + 3] = uint8_t(v);
            };
            auto w16 = [&](uint32_t v) { rel[o] = uint8_t(v >> 8), rel[o + 1] = uint8_t(v); };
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
            for (size_t p = relocs; p + 8 <= rel.size(); p += 8) {
                const uint32_t delta = rd16(p), type = rel[p + 2], symSec = rel[p + 3], addend = rd(p + 4);
                off += delta;
                if (type == 203) break;                       // R_DOLPHIN_END
                if (type == 201) continue;                    // R_DOLPHIN_NOP (a long skip)
                if (type == 202) {                            // R_DOLPHIN_SECTION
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
        // the module's sections join the image (its bytes appended to the file)
        const uint32_t base = uint32_t(file.size());
        file.insert(file.end(), rel.begin(), rel.end());
        for (uint32_t i = 0; i < numSections; i++) {
            if (!secSize[i] || !secOff[i]) continue;
            Section s;
            s.fileOff = base + secOff[i];
            s.addr = secAddr[i];
            s.size = secSize[i];
            s.text = secExec[i];
            s.name = std::string("R") + std::to_string(i);
            sections.push_back(s);
        }
        // prolog, epilog, unresolved: section index (u8) + offset (u32) each
        for (int k = 0; k < 3; k++) {
            const uint32_t sec = rel[0x30 + k], off = rd(0x34 + 4 * k);
            if (sec && sec < numSections && secOff[sec] && secExec[sec]) moreEntries.push_back(secAddr[sec] + off);
        }
        fprintf(stderr, "module %s (id %u): %u sections linked at %08X, bss at %08X (%u bytes)\n", name.c_str(), id,
                numSections, moduleAddr, bssAddr, rd(0x20));
        return true;
    }

    const Section* find(uint32_t a) const {
        for (auto& s : sections)
            if (a >= s.addr && a < s.end()) return &s;
        return nullptr;
    }
    bool isText(uint32_t a) const {
        auto* s = find(a);
        return s && s->text;
    }
    uint32_t word(uint32_t a) const {
        auto* s = find(a);
        if (!s || a + 4 > s->end()) return 0;
        const uint8_t* p = &file[s->fileOff + (a - s->addr)];
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
};
