// The game's "how to leave" prompts as the MGS2 button layout works. The pause screen (the map)
// says "PRESS START + B BUTTON TO EXIT" and the codec "PRESS START + A BUTTON TO EXIT"; in the MGS2
// layout (input.cpp) Menu alone closes both - it sends the game's Start + B on the pause screen and
// Start + A in the codec - so they read "PRESS START BUTTON TO EXIT".
//
// Each prompt is one small palette texture the game loads with its fonts (C8 224x12 for the pause
// screen, C4 222x14 for the codec; found with R2_TEX_LOG / R2_TEX_DUMP and R2_2D_LOG). The new one
// is the game's own picture with the columns of "+ B " / "+ A " taken out and the rest closed up
// (right-aligned as the pause screen sets it, centered as the codec does), registered through
// Aurora's texture replacement registry above any pack. With a texture pack that has an HD redraw
// of the prompt (a .dds 4, 8, ... times the size, block-compressed), the same columns are moved in
// the pack's picture, block by block (4x4 blocks: no decoding), so the text stays sharp. Only while
// the layout is in use (MGS2 chosen and port 1 has a controller); otherwise the game's own text.
#include "../ctx.h"
#include "../runtime.h"
#include "../mods.h"
#include "tex_dump.h"

#include <xxhash.h>

#include <dolphin/gx/GXEnum.h>
#include <dolphin/gx/GXStruct.h>
#include <aurora/texture.hpp>

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rt::gfx {
namespace {

struct Prompt {
    u64 hash;          // XXH64 of the texture's pixels (its Dolphin name)
    u32 w, h, fmt;
    u32 cut0, cut1;    // texture columns taken out: from the space after START to the space before BUTTON
    bool right;        // keep the text's right end where it was (else its middle)
    const char* what;
};
constexpr Prompt kPrompts[] = {
    {0x4b8d940e97a841a0ull, 224, 12, 9, 89, 113, true, "pause screen"},
    {0x78302bed346c8a6aull, 222, 14, 8, 87, 112, false, "codec"},
};

// the original column shown at column x of the new text, or -1: blank (column 0, which is)
int sourceColumn(const Prompt& p, int x) {
    const int removed = int(p.cut1 - p.cut0), pad = p.right ? removed : removed / 2;
    if (x < pad) return -1;
    if (x - pad < int(p.cut0)) return x - pad;
    const int s = x - pad - int(p.cut0) + int(p.cut1);
    return s < int(p.w) ? s : -1;
}

// one palette of one prompt: the new pictures, kept for Aurora (it holds views of them)
struct Variant {
    const Prompt* prompt = nullptr;
    std::string name;  // tex1_<w>x<h>_<hash>_<palette hash>_<fmt>.dds
    std::vector<u8> rgba;  // the game's own picture, edited (w x h)
    std::vector<u8> dds;   // a pack's, edited (empty: none or not movable by blocks)
    aurora::texture::ReplacementRegistration reg;
};
std::map<std::string, std::unique_ptr<Variant>> s_variants;
bool s_want = false;

bool ddsRead(void* user, const char* path, std::vector<uint8_t>& out) {
    const auto* v = static_cast<const Variant*>(user);
    const char* slash = strrchr(path, '/');
    if (strcmp(slash ? slash + 1 : path, v->name.c_str()) != 0) return false;  // (mip sidecars: none)
    out.assign(v->dds.begin(), v->dds.end());
    return true;
}

void reg(Variant& v) {
    if (v.reg.id) return;
    if (!v.dds.empty()) {
        v.reg = aurora::texture::register_virtual_replacement("prompt_text/" + v.name,
                                                             {.read = ddsRead, .userData = &v}, {.priority = 1000});
    }
    if (!v.reg.id) {
        const auto key = aurora::texture::parse_replacement_filename(v.name);
        if (!key) return;
        aurora::texture::RawTextureReplacement r{.bytes = {v.rgba.data(), v.rgba.size()},
                                                 .width = v.prompt->w,
                                                 .height = v.prompt->h,
                                                 .mipCount = 1,
                                                 .gxFormat = GX_TF_RGBA8_PC,
                                                 .label = "MGS2 layout prompt"};
        v.reg = aurora::texture::register_replacement(*key, r, {.priority = 1000});
    }
}

void unreg(Variant& v) {
    if (v.reg.id) aurora::texture::unregister_replacement(v.reg);
    v.reg = {};
}

// A pack's .dds of the prompt with the columns moved block by block: level 0 of a block-compressed
// texture (BC1-BC7) an integer multiple of the original's size, 4 or more pixels per original column.
std::vector<u8> movePackBlocks(const Prompt& p, const std::string& path) {
    std::vector<u8> d;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        u8 buf[65536];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) d.insert(d.end(), buf, buf + n);
        fclose(f);
    }
    if (d.size() < 128 || memcmp(d.data(), "DDS ", 4) != 0) return {};
    auto le32 = [&](size_t o) { return u32(d[o]) | u32(d[o + 1]) << 8 | u32(d[o + 2]) << 16 | u32(d[o + 3]) << 24; };
    const u32 bh = le32(12), bw = le32(16);
    size_t data = 128;
    u32 block = 0;
    if (memcmp(&d[84], "DXT1", 4) == 0) {
        block = 8;
    } else if (memcmp(&d[84], "DXT3", 4) == 0 || memcmp(&d[84], "DXT5", 4) == 0) {
        block = 16;
    } else if (memcmp(&d[84], "DX10", 4) == 0 && d.size() >= 148) {
        data = 148;
        const u32 dxgi = le32(128);
        if (dxgi >= 70 && dxgi <= 72) block = 8;                                    // BC1
        else if (dxgi >= 73 && dxgi <= 78) block = 16;                              // BC2, BC3
        else if (dxgi >= 79 && dxgi <= 81) block = 8;                               // BC4
        else if ((dxgi >= 82 && dxgi <= 84) || (dxgi >= 94 && dxgi <= 99)) block = 16;  // BC5, BC6H, BC7
    }
    if (!block || bw % p.w || bh % p.h || (bw / p.w) % 4 || bh % 4) return {};
    const u32 per = bw / p.w / 4;  // block columns per original column
    const u32 cols = bw / 4, rows = bh / 4;
    const size_t level0 = size_t(cols) * rows * block;
    if (d.size() < data + level0) return {};
    std::vector<u8> out(d.begin(), d.begin() + ptrdiff_t(data + level0));
    out[28] = 1, out[29] = out[30] = out[31] = 0;  // one level
    for (u32 r = 0; r < rows; r++)
        for (u32 x = 0; x < p.w; x++) {
            const int s = sourceColumn(p, int(x));
            for (u32 b = 0; b < per; b++) {
                const size_t to = data + (size_t(r) * cols + x * per + b) * block;
                const size_t from = data + (size_t(r) * cols + u32(s < 0 ? 0 : s) * per + b) * block;
                memcpy(&out[to], &d[from], block);
            }
        }
    return out;
}

void prepare(Variant& v, u32 tlutFmt, const u8* data, const u8* tlut, u32 entries) {
    const Prompt& p = *v.prompt;
    std::vector<u8> own;
    if (!texdump::decodeRgba(p.fmt, p.w, p.h, data, tlutFmt, tlut, entries, own) || own.size() < size_t(p.w) * p.h * 4)
        return;
    v.rgba.assign(own.size(), 0);
    for (u32 y = 0; y < p.h; y++)
        for (u32 x = 0; x < p.w; x++) {
            const int s = sourceColumn(p, int(x));
            memcpy(&v.rgba[(size_t(y) * p.w + x) * 4], &own[(size_t(y) * p.w + u32(s < 0 ? 0 : s)) * 4], 4);
        }
    if (mods::loadedTextureCount()) {
        const std::string pack = mods::findPackFile(v.name);
        if (!pack.empty()) {
            v.dds = movePackBlocks(p, pack);
            logf("gfx", "MGS2 layout: the %s prompt from the texture pack%s", p.what,
                 v.dds.empty() ? " is not block-compressed at a multiple of the size: the game's own is used" : "");
        }
    }
}

}  // namespace

void promptTextNoteTexture(u32 fmt, u32 w, u32 h, const u8* data, u32 bytes, u32 tlutFmt, const u8* tlut,
                           u32 tlutEntries) {
    if (!data) return;
    for (const Prompt& p : kPrompts) {
        if (p.w != w || p.h != h || p.fmt != fmt || XXH64(data, bytes, 0) != p.hash) continue;
        std::string name = texdump::name(fmt, w, h, false, data, tlut, tlutEntries) + ".dds";
        if (s_variants.count(name) || s_variants.size() >= 16) return;  // (palettes: a few at most)
        auto& v = s_variants[name];
        v = std::make_unique<Variant>();
        v->prompt = &p;
        v->name = std::move(name);
        prepare(*v, tlutFmt, data, tlut, tlutEntries);
        if (v->rgba.empty()) return;
        logf("gfx", "MGS2 layout: %s prompt %s seen", p.what, v->name.c_str());
        if (s_want) reg(*v);
        return;
    }
}

void promptTextUpdate() {
    const bool want = input::mgs2LayoutInUse();
    if (want == s_want) return;
    s_want = want;
    for (auto& [name, v] : s_variants) {
        if (v->rgba.empty()) continue;
        want ? reg(*v) : unreg(*v);
    }
    logf("gfx", "MGS2 layout prompts: %s", want ? "PRESS START BUTTON TO EXIT" : "the game's own");
}

}  // namespace rt::gfx
