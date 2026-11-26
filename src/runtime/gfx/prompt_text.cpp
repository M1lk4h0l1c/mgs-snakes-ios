// The game's button prompts as the MGS2 button layout works (input.cpp):
// - the pause screen (the map) says "PRESS START + B BUTTON TO EXIT" and the codec "PRESS START + A
//   BUTTON TO EXIT"; Menu alone closes both (it sends the game's Start + B on the pause screen and
//   Start + A in the codec), so they read "PRESS START BUTTON TO EXIT";
// - an incoming call says "PUSH START + A BUTTON"; View answers it (the codec), so it reads
//   "PUSH [View] BUTTON" with the View button drawn in the font's style: Xbox's View (two
//   overlapping windows) or PlayStation's Create (three rays), as the button prompts setting and
//   port 1's controller pick (button_icons.cpp); the game's own text with GameCube prompts.
//
// Each prompt is one small texture the game loads with its fonts (C8 224x12 for the pause screen,
// C4 222x14 for the codec, CMPR 330x14 for the call; found with R2_2D_LOG, R2_TEX_LOG, R2_TEX_DUMP).
// The new one is the game's own picture with its columns rearranged - "+ B " / "+ A " / "START + A"
// taken out, the rest closed up, the icon put in - registered through Aurora's texture replacement
// registry above any pack. With a texture pack that has an HD redraw of the prompt (a .dds 4, 8, ...
// times the size, block-compressed), the same columns are moved in the pack's picture block by block
// (4x4 blocks: no decoding), and the icon's blocks are encoded (BC7 packs), so the text stays sharp.
// Only while the layout is in use (MGS2 chosen and port 1 has a controller).
#include "../ctx.h"
#include "../runtime.h"
#include "../mods.h"
#include "tex_dump.h"

#include <xxhash.h>

#include <dolphin/gx/GXEnum.h>
#include <dolphin/gx/GXStruct.h>
#include <aurora/texture.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rt::gfx {
namespace {

// a run of the prompt's own texture columns [from, to), or the icon (from = kIcon, `to` columns)
struct Seg {
    int from, to;
};
constexpr int kIcon = -1;

struct Prompt {
    u64 hash;  // XXH64 of the texture's pixels (its Dolphin name)
    u32 w, h, fmt;
    Seg segs[3];
    int segCount;
    bool right;  // the text's right end stays where it was (else its middle)
    const char* what;
};
constexpr Prompt kPrompts[] = {
    // "PRESS START + B BUTTON TO EXIT": "+ B " out; right-aligned under the frame's corner
    {0x4b8d940e97a841a0ull, 224, 12, 9, {{0, 89}, {113, 224}}, 2, true, "pause screen"},
    // "PRESS START + A BUTTON TO EXIT": "+ A " out; centered
    {0x78302bed346c8a6aull, 222, 14, 8, {{0, 87}, {112, 222}}, 2, false, "codec"},
    // "PUSH START + A BUTTON": "START + A" out, the icon in; centered (letters 15 columns wide, 3
    // apart, words 9 apart; the icon 18 wide)
    {0x2503b2a6989bb963ull, 330, 14, 14, {{0, 80}, {kIcon, 18}, {212, 330}}, 3, false, "incoming call"},
};

bool hasIcon(const Prompt& p) {
    for (int i = 0; i < p.segCount; i++)
        if (p.segs[i].from == kIcon) return true;
    return false;
}

// what column x of the new picture shows: kind 0 blank (the original's column 0, which is), 1 the
// original's column `at`, 2 the icon's column `at`
struct Col {
    int kind, at;
};
Col column(const Prompt& p, int x) {
    auto width = [](const Seg& s) { return s.from == kIcon ? s.to : s.to - s.from; };
    int total = 0;
    for (int i = 0; i < p.segCount; i++) total += width(p.segs[i]);
    const int spare = int(p.w) - total;
    x -= p.right ? spare : spare / 2;
    if (x < 0) return {0, 0};
    for (int i = 0; i < p.segCount; i++) {
        const Seg& s = p.segs[i];
        if (x < width(s)) return s.from == kIcon ? Col{2, x} : Col{1, s.from + x};
        x -= width(s);
    }
    return {0, 0};
}

float segDist(float px, float py, float x0, float y0, float x1, float y1) {
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const float t = len2 > 0.f ? std::clamp(((px - x0) * dx + (py - y0) * dy) / len2, 0.f, 1.f) : 0.f;
    const float ex = x0 + t * dx - px, ey = y0 + t * dy - py;
    return std::sqrt(ex * ex + ey * ey);
}

// The View button in the font's style: strokes two texture pixels wide, glyphs on rows 2-11 of 14.
// White with the coverage as alpha (the game tints the prompt like its text), s pixels per texture
// pixel. Xbox: View, two overlapping windows; PlayStation: Create, three rays.
std::vector<u8> drawIcon(int style, u32 w, u32 h, u32 s) {
    auto inside = [style](float x, float y) {
        auto in = [&](float x0, float y0, float x1, float y1) { return x >= x0 && x < x1 && y >= y0 && y < y1; };
        if (style == 1)
            return in(8, 2, 10, 8) || segDist(x, y, 3.5f, 3.f, 6.5f, 8.f) <= 1.f || segDist(x, y, 14.5f, 3.f, 11.5f, 8.f) <= 1.f;
        const bool frontOuter = in(6, 5, 18, 12);
        return (frontOuter && !in(8, 7, 16, 10)) || (in(0, 2, 12, 9) && !in(2, 4, 10, 7) && !frontOuter);
    };
    constexpr int ss = 4;  // samples per pixel and axis
    std::vector<u8> out(size_t(w) * s * h * s * 4);
    for (u32 py = 0; py < h * s; py++)
        for (u32 px = 0; px < w * s; px++) {
            int n = 0;
            for (int j = 0; j < ss; j++)
                for (int i = 0; i < ss; i++)
                    n += inside((float(px) + (float(i) + 0.5f) / ss) / float(s), (float(py) + (float(j) + 0.5f) / ss) / float(s));
            u8* o = &out[(size_t(py) * w * s + px) * 4];
            o[0] = o[1] = o[2] = 255;
            o[3] = u8(n * 255 / (ss * ss));
        }
    return out;
}

// bilinear upscale by an integer factor
std::vector<u8> upscale(const std::vector<u8>& src, u32 w, u32 h, u32 f) {
    std::vector<u8> out(size_t(w) * f * h * f * 4);
    for (u32 y = 0; y < h * f; y++)
        for (u32 x = 0; x < w * f; x++) {
            const float sx = std::clamp((float(x) + 0.5f) / float(f) - 0.5f, 0.f, float(w - 1));
            const float sy = std::clamp((float(y) + 0.5f) / float(f) - 0.5f, 0.f, float(h - 1));
            const u32 x0 = u32(sx), y0 = u32(sy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
            const float fx = sx - float(x0), fy = sy - float(y0);
            for (int k = 0; k < 4; k++) {
                auto at = [&](u32 xx, u32 yy) { return float(src[(size_t(yy) * w + xx) * 4 + k]); };
                const float v = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                out[(size_t(y) * w * f + x) * 4 + k] = u8(std::lround(v));
            }
        }
    return out;
}

// One BC7 block of white with these alphas (16, row by row): mode 6 (one subset, RGBA endpoints with
// a p-bit each), endpoints (254,254,254,0) and (255,255,255,255), the nearest of 16 steps per pixel.
void bc7WhiteAlpha(const u8 alpha[16], u8 out[16]) {
    static constexpr int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    int idx[16];
    for (int i = 0; i < 16; i++) {
        int best = 0, bestErr = 1 << 30;
        for (int k = 0; k < 16; k++) {
            const int e = std::abs(((kWeights[k] * 255 + 32) >> 6) - int(alpha[i]));
            if (e < bestErr) bestErr = e, best = k;
        }
        idx[i] = best;
    }
    // the first pixel's index has 3 bits (its top bit is 0): else the endpoints swap
    u32 a0 = 0, a1 = 127, p0 = 0, p1 = 1;
    if (idx[0] >= 8) {
        std::swap(a0, a1);
        std::swap(p0, p1);
        for (int& v : idx) v = 15 - v;
    }
    memset(out, 0, 16);
    int bit = 0;
    auto put = [&](u32 v, int n) {
        for (int i = 0; i < n; i++, bit++)
            if ((v >> i) & 1) out[bit >> 3] |= u8(1u << (bit & 7));
    };
    put(1u << 6, 7);  // mode 6
    for (int c = 0; c < 3; c++) put(127, 7), put(127, 7);  // R, G, B: 127 << 1 | p = 254 / 255
    put(a0, 7);
    put(a1, 7);
    put(p0, 1);
    put(p1, 1);
    put(u32(idx[0]), 3);
    for (int i = 1; i < 16; i++) put(u32(idx[i]), 4);
}

// one palette of one prompt: its pictures, kept for Aurora (it holds views of them)
struct Variant {
    const Prompt* prompt = nullptr;
    std::string name;       // tex1_<w>x<h>_<hash>[_<palette hash>]_<fmt>.dds
    std::vector<u8> own;    // the game's picture (w x h RGBA)
    std::vector<u8> pack;   // a pack's .dds of it (empty: none)
    std::vector<u8> rgba;   // the new picture from the game's (ownScale times the size)
    u32 ownScale = 1;
    std::vector<u8> dds;    // the new picture from the pack's (empty: not movable by blocks)
    int style = -2;         // the icon drawn in them
    aurora::texture::ReplacementRegistration reg;
};
std::map<std::string, std::unique_ptr<Variant>> s_variants;
bool s_want = false;
int s_style = -1;

bool ddsRead(void* user, const char* path, std::vector<uint8_t>& out) {
    const auto* v = static_cast<const Variant*>(user);
    const char* slash = strrchr(path, '/');
    if (strcmp(slash ? slash + 1 : path, v->name.c_str()) != 0) return false;  // (mip sidecars: none)
    out.assign(v->dds.begin(), v->dds.end());
    return true;
}

// The pack's .dds with the columns moved block by block and the icon's blocks encoded: level 0 of a
// block-compressed texture (BC1-BC7; BC7 for an icon) an integer multiple of the original's size,
// 4 or more pixels per original column. Empty if it is not one.
std::vector<u8> composePack(const Prompt& p, const std::vector<u8>& d, int style) {
    if (d.size() < 128 || memcmp(d.data(), "DDS ", 4) != 0) return {};
    auto le32 = [&](size_t o) { return u32(d[o]) | u32(d[o + 1]) << 8 | u32(d[o + 2]) << 16 | u32(d[o + 3]) << 24; };
    const u32 bh = le32(12), bw = le32(16);
    size_t data = 128;
    u32 block = 0;
    bool bc7 = false;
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
        else if ((dxgi >= 82 && dxgi <= 84) || (dxgi >= 94 && dxgi <= 96)) block = 16;  // BC5, BC6H
        else if (dxgi >= 97 && dxgi <= 99) block = 16, bc7 = true;                  // BC7
    }
    if (!block || !bw || !bh || bw % p.w || bh % p.h || (bw / p.w) % 4 || bh % 4 || (hasIcon(p) && !bc7)) return {};
    const u32 s = bw / p.w, per = s / 4;  // pixels and block columns per original column
    const u32 cols = bw / 4, rows = bh / 4;
    const size_t level0 = size_t(cols) * rows * block;
    if (d.size() < data + level0) return {};
    const u32 iconW = hasIcon(p) ? 18 : 0;
    const std::vector<u8> icon = iconW ? drawIcon(style, iconW, p.h, s) : std::vector<u8>{};
    std::vector<u8> out(d.begin(), d.begin() + ptrdiff_t(data + level0));
    out[28] = 1, out[29] = out[30] = out[31] = 0;  // one level
    for (u32 r = 0; r < rows; r++)
        for (u32 x = 0; x < p.w; x++) {
            const Col c = column(p, int(x));
            for (u32 b = 0; b < per; b++) {
                u8* to = &out[data + (size_t(r) * cols + x * per + b) * block];
                if (c.kind == 2) {
                    u8 alpha[16];
                    for (u32 py = 0; py < 4; py++)
                        for (u32 px = 0; px < 4; px++)
                            alpha[py * 4 + px] = icon[((size_t(r) * 4 + py) * iconW * s + u32(c.at) * s + b * 4 + px) * 4 + 3];
                    bc7WhiteAlpha(alpha, to);
                } else {
                    memcpy(to, &d[data + (size_t(r) * cols + u32(c.kind == 1 ? c.at : 0) * per + b) * block], block);
                }
            }
        }
    return out;
}

// v.rgba (and v.dds) for the current style
void compose(Variant& v) {
    const Prompt& p = *v.prompt;
    v.style = s_style;
    const u32 s = v.ownScale, iconW = hasIcon(p) ? 18 : 0;
    const std::vector<u8> base = s > 1 ? upscale(v.own, p.w, p.h, s) : v.own;
    const std::vector<u8> icon = iconW ? drawIcon(s_style, iconW, p.h, s) : std::vector<u8>{};
    v.rgba.assign(base.size(), 0);
    for (u32 y = 0; y < p.h * s; y++)
        for (u32 x = 0; x < p.w; x++) {
            const Col c = column(p, int(x));
            for (u32 b = 0; b < s; b++) {
                u8* o = &v.rgba[(size_t(y) * p.w * s + x * s + b) * 4];
                if (c.kind == 2) memcpy(o, &icon[(size_t(y) * iconW * s + u32(c.at) * s + b) * 4], 4);
                else memcpy(o, &base[(size_t(y) * p.w * s + u32(c.kind == 1 ? c.at : 0) * s + b) * 4], 4);
            }
        }
    v.dds = v.pack.empty() ? std::vector<u8>{} : composePack(p, v.pack, s_style);
    if (const char* dir = texdump::directory()) {  // R2_TEX_DUMP: the new pictures too
        const std::string base = std::string(dir) + "/prompt_" + v.name.substr(0, v.name.size() - 4);
        texdump::writePng(base + ".png", p.w * s, p.h * s, v.rgba.data());
        if (!v.dds.empty())
            if (FILE* f = fopen((base + ".dds").c_str(), "wb")) {
                fwrite(v.dds.data(), 1, v.dds.size(), f);
                fclose(f);
            }
    }
}

void unreg(Variant& v) {
    if (v.reg.id) aurora::texture::unregister_replacement(v.reg);
    v.reg = {};
}

// registered while the layout is in use (and, for the icon, prompts are not the GameCube's)
void apply(Variant& v) {
    const Prompt& p = *v.prompt;
    if (!s_want || (hasIcon(p) && s_style < 0)) {
        unreg(v);
        return;
    }
    if (v.reg.id && (!hasIcon(p) || v.style == s_style)) return;
    unreg(v);
    if (hasIcon(p) && v.style != s_style) compose(v);
    if (!v.dds.empty())
        v.reg = aurora::texture::register_virtual_replacement("prompt_text/" + v.name, {.read = ddsRead, .userData = &v},
                                                             {.priority = 1000});
    if (!v.reg.id) {
        const auto key = aurora::texture::parse_replacement_filename(v.name);
        if (!key) return;
        aurora::texture::RawTextureReplacement r{.bytes = {v.rgba.data(), v.rgba.size()},
                                                 .width = p.w * v.ownScale,
                                                 .height = p.h * v.ownScale,
                                                 .mipCount = 1,
                                                 .gxFormat = GX_TF_RGBA8_PC,
                                                 .label = "MGS2 layout prompt"};
        v.reg = aurora::texture::register_replacement(*key, r, {.priority = 1000});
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
        if (!texdump::decodeRgba(fmt, w, h, data, tlutFmt, tlut, tlutEntries, v->own) || v->own.size() < size_t(w) * h * 4)
            return;
        v->ownScale = hasIcon(p) ? 4 : 1;  // (the icon is drawn finer than the game's 14 lines)
        if (mods::loadedTextureCount()) {
            const std::string pack = mods::findPackFile(v->name);
            if (FILE* f = pack.empty() ? nullptr : fopen(pack.c_str(), "rb")) {
                u8 buf[65536];
                for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) v->pack.insert(v->pack.end(), buf, buf + n);
                fclose(f);
            }
        }
        compose(*v);
        logf("gfx", "MGS2 layout: %s prompt %s seen%s", p.what, v->name.c_str(),
             v->pack.empty() ? ""
             : v->dds.empty() ? " (the texture pack's is not block-compressed at a multiple of the size: the game's own is used)"
                              : " (from the texture pack)");
        apply(*v);
        return;
    }
}

void promptTextUpdate() {
    const bool want = input::mgs2LayoutInUse();
    const int style = buttonPromptStyle();
    if (want == s_want && style == s_style) return;
    s_want = want;
    s_style = style;
    for (auto& [name, v] : s_variants)
        if (!v->own.empty()) apply(*v);
    logf("gfx", "MGS2 layout prompts: %s", !want ? "the game's own" : style < 0 ? "Start alone; the call's as the game's"
                                           : style == 1 ? "Start alone; the call's with PlayStation's Create"
                                                        : "Start alone; the call's with Xbox's View");
}

}  // namespace rt::gfx
