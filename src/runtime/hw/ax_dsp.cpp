// The SDK's AX audio DSP ucode emulated at the command-list level (HLE), written for this port.
//
// Every 5 ms the AX library (main.dol: AXInit 0x80032030, the frame 0x80033064) builds a command
// list (0x8003297C) and mails 0xBABE0180, then the list's address; the DSP runs the list and
// answers the task manager's "resume" (0xDCD10001), whose callback (0x800332E4) starts a frame
// that came in meanwhile. A list mixes 160 samples (32 kHz) from the voice parameter blocks
// (AXPB, 244 bytes; the DSP's array at 0x801F7D00, linked by their first word) through nine
// buses (main / aux A / aux B x L/R/S), hands the aux buses to the CPU's effect callbacks and
// takes their output back, and writes the 16-bit stereo block the AI DMA plays next.
//
// What each command carries was read from the game's own list builder. What the DSP does with
// it follows the SDK's documented AX behavior (sample formats, loops and streams, sample rate
// conversion, a volume envelope and mix ramps per sample, parameter updates per millisecond,
// depop values, the low-pass filter) on top of Red Two's MusyX DSP (musyx_dsp.cpp: MusyX's ucode
// is an AX derivative whose voice block matches AXPB word for word up to the filter). Nothing
// here comes from Dolphin's or any other emulator's code.
//
// Commands of this AX version (Jul 29 2003), with their argument words:
//   0  SETUP (2: studio block): the buses start from its nine depop ramps (s32 start, s16 delta)
//   7  (2: buffer) stereo mode: last frame's S (OUTPUT uploads it there) into L and R
//   17 (2: buffer) surround mode: last frame's S Dolby Surround style, -S into L and +S into R
//   2  (2: first voice) the voice list; 3 (0) follows it: process
//   4  (4: up, down) aux A: L/R/S up to the effect (s32 at +0/+640/+1280), its return down into main
//   5  (4: up, down) aux B, the same
//   19 (12: six buffers) Pro Logic II aux A: L/R/S and a fourth channel up, four returns down
//   16 (4: up, down) Pro Logic II rear: aux B L/R up, last frame's encoded into L (+) and R (-)
//   18 (4) compressor (0x8000, 10, table address): not applied
//   14 (4: S up, L/R out) OUTPUT
//   15 END
#include "ax_dsp.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../runtime.h"
#include "musyx_dsp.h"  // aramBase, aiTraceEvent

namespace rt {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kN = 160;   // samples per frame (5 ms at 32 kHz)
constexpr int kSub = 32;  // samples per millisecond (5 per frame)

// AXPB word indices (244 bytes = 122 words)
enum : int {
    PB_NEXT_HI = 0, PB_NEXT_LO = 1, PB_SRC_TYPE = 4, PB_COEF_SELECT = 5, PB_MIXER_CTRL = 6, PB_RUNNING = 7,
    PB_IS_STREAM = 8,
    PB_VL = 9, PB_DL = 10, PB_VR = 11, PB_DR = 12, PB_VAL = 13, PB_DAL = 14, PB_VAR = 15, PB_DAR = 16,
    PB_VBL = 17, PB_DBL = 18, PB_VBR = 19, PB_DBR = 20, PB_VBS = 21, PB_DBS = 22, PB_VS = 23, PB_DS = 24,
    PB_VAS = 25, PB_DAS = 26,
    PB_ITD_ON = 27,
    PB_UPD_NUM = 34, PB_UPD_HI = 39, PB_UPD_LO = 40,
    PB_DPOP_L = 41, PB_DPOP_AL = 42, PB_DPOP_BL = 43, PB_DPOP_R = 44, PB_DPOP_AR = 45, PB_DPOP_BR = 46,
    PB_DPOP_S = 47, PB_DPOP_AS = 48, PB_DPOP_BS = 49,
    PB_VE_VOL = 50, PB_VE_DELTA = 51,
    PB_LOOP_FLAG = 55, PB_FORMAT = 56, PB_LOOP_HI = 57, PB_LOOP_LO = 58, PB_END_HI = 59, PB_END_LO = 60,
    PB_CUR_HI = 61, PB_CUR_LO = 62,
    PB_COEFS = 63, PB_GAIN = 79, PB_PS = 80, PB_YN1 = 81, PB_YN2 = 82,
    PB_RATIO_HI = 83, PB_RATIO_LO = 84, PB_FRAC = 85, PB_LAST = 86,
    PB_LOOP_PS = 90, PB_LOOP_YN1 = 91, PB_LOOP_YN2 = 92,
    PB_LPF_ON = 93, PB_LPF_YN1 = 94, PB_LPF_A0 = 95, PB_LPF_B0 = 96,
    PB_WORDS = 122,
};

enum { L = 0, R = 1, S = 2 };
s32 s_main[3][kN], s_auxA[3][kN], s_auxB[3][kN];
s16 s_poly[128][4];

// --- Pro Logic II (AXSetMode 2: the game's SOUND option) ---------------------------------------
// What the game's list builder sends in this mode (0x8003297C, its buffer helpers 0x80032598..):
// no S fold (7 / 17); a voice's front goes to main L/R and its rear to aux B L/R; aux A becomes a
// four-channel effect send - its L/R/S block and aux B's S slot go up (19), and four separate
// returns come down: front L, front R, rear L, rear R; then (16) aux B L/R - the rear - goes up and
// comes down a frame later, rear left in phase into L and rear right inverted into R, for the
// receiver's decoder (as Red Two's MusyX DSP, whose ucode is an AX derivative, does it).
// The rear is also kept apart here so 5.1 / 7.1 output plays it on rear speakers (audio.cpp):
// front = Lt - rear L, Rt + rear R; for 7.1 each voice's rear is split between side and back by how
// far back it sits (its rear against its front volume).
float s_auxBSide[2][kN], s_auxBBack[2][kN];  // this frame's voices on aux B L/R, split (7.1)
struct RearUpload {
    u32 addr = 0;
    s32 data[2][kN];
    float side[2][kN], back[2][kN];
};
RearUpload s_rearUploads[8];
int s_rearUploadNext = 0;
s32 s_outRear[2][kN];  // the rear encoded into this frame's L/R
float s_outSide[2][kN], s_outBack[2][kN];
bool s_listDpl2 = false, s_dpl2 = false;
struct DiscreteBlock {  // an output block: its stereo and its discrete channels
    u32 addr = 0;
    u8 stereo[kN * 4];
    s16 ch[kN][8];
};
DiscreteBlock s_blocks[8];
int s_blockNext = 0;
bool s_log = false;
u64 s_lists = 0, s_voices = 0;
u32 s_pendingSize = 0;
bool s_expectList = false;

constexpr u32 kAramMask = 0x00FFFFFF;
u8* mem(u32 a, u32 len) { return physPtr(a & 0x01FFFFFF, len); }
u16 be16(const u8* p) { return u16(p[0] << 8 | p[1]); }
s32 be32s(const u8* p) { return s32(u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3]); }
void put32(u8* p, s32 v) {
    p[0] = u8(u32(v) >> 24); p[1] = u8(u32(v) >> 16); p[2] = u8(u32(v) >> 8); p[3] = u8(v);
}
s16 clamp16(s64 v) { return s16(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

void initPolyphase() {
    // 4 taps around the interpolation point (between taps 1 and 2), 128 phases: a windowed sinc
    // normalised to unity gain (Red Two's MusyX DSP). The DSP's own tables are in its ROM.
    for (int p = 0; p < 128; p++) {
        const double f = p / 128.0;
        double w[4], sum = 0;
        for (int k = 0; k < 4; k++) {
            const double x = (k - 1) - f;
            const double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double win = std::fabs(x) < 2 ? std::cos(kPi * x / 4.0) : 0.0;
            w[k] = sinc * win;
            sum += w[k];
        }
        int acc = 0;
        for (int k = 0; k < 3; k++) {
            s_poly[p][k] = s16(std::lround(w[k] / sum * 32767.0));
            acc += s_poly[p][k];
        }
        s_poly[p][3] = s16(32767 - acc);
    }
}

// --- voices ---------------------------------------------------------------------------
struct Voice {
    u16 w[PB_WORDS];
    bool ended = false;  // a one-shot reached its end address this frame
    u32 cur() const { return u32(w[PB_CUR_HI]) << 16 | w[PB_CUR_LO]; }
    void setCur(u32 a) { w[PB_CUR_HI] = u16(a >> 16); w[PB_CUR_LO] = u16(a); }
    u32 end() const { return u32(w[PB_END_HI]) << 16 | w[PB_END_LO]; }
    u32 loop() const { return u32(w[PB_LOOP_HI]) << 16 | w[PB_LOOP_LO]; }
};

// One sample from ARAM through the DSP's accelerator, advancing (and looping) the address.
// Addresses count nibbles for ADPCM, 16-bit samples for PCM16 and bytes for PCM8.
s16 fetch(Voice& v) {
    if (v.ended) return 0;
    const u8* ar = aramBase();
    u32 a = v.cur();
    s32 val = 0;
    switch (v.w[PB_FORMAT]) {
    case 0x00: {  // DSP ADPCM: 8-byte frames, a header byte (predictor, scale) and 14 nibbles
        if ((a & 15) == 0) {
            v.w[PB_PS] = ar[(a >> 1) & kAramMask];
            a += 2;
        }
        const u8 byte = ar[(a >> 1) & kAramMask];
        int nib = (a & 1) ? (byte & 15) : (byte >> 4);
        if (nib >= 8) nib -= 16;
        const u16 ps = v.w[PB_PS];
        const int scale = 1 << (ps & 15), ci = (ps >> 4) & 7;
        const s32 c1 = s16(v.w[PB_COEFS + ci * 2]), c2 = s16(v.w[PB_COEFS + ci * 2 + 1]);
        const s32 yn1 = s16(v.w[PB_YN1]), yn2 = s16(v.w[PB_YN2]);
        const s64 x = (s64(nib * scale) << 11) + s64(c1) * yn1 + s64(c2) * yn2;
        val = clamp16((x + 1024) >> 11);
        v.w[PB_YN2] = v.w[PB_YN1];
        v.w[PB_YN1] = u16(val);
        break;
    }
    case 0x0A: {  // PCM16 (gain 0x0800 = 1.0)
        const u8* p = ar + ((a * 2) & kAramMask);
        val = clamp16((s64(s16(be16(p))) * v.w[PB_GAIN]) >> 11);
        break;
    }
    case 0x19:  // PCM8 (gain 0x0100 = 1.0)
        val = clamp16(s64(s8(ar[a & kAramMask])) * v.w[PB_GAIN]);
        break;
    default:
        val = 0;
        break;
    }
    if (a == v.end()) {
        if (v.w[PB_LOOP_FLAG]) {
            a = v.loop();
            if (v.w[PB_FORMAT] == 0) {
                // the loop's frame header; a sample loop also restarts the decoder history,
                // a stream (AX_PB_TYPE_STREAM) carries it on through its buffer
                v.w[PB_PS] = v.w[PB_LOOP_PS];
                if (!v.w[PB_IS_STREAM]) {
                    v.w[PB_YN1] = v.w[PB_LOOP_YN1];
                    v.w[PB_YN2] = v.w[PB_LOOP_YN2];
                }
            }
        } else {
            v.ended = true;  // a one-shot stops here (the CPU sees running = 0)
            a++;
        }
    } else {
        a++;
    }
    v.setCur(a);
    return s16(val);
}

// 32 resampled samples (src type 0 polyphase, 1 linear, 2 none).
void resample(Voice& v, s32* out) {
    const u16 type = v.w[PB_SRC_TYPE];
    u32 ratio = u32(v.w[PB_RATIO_HI]) << 16 | v.w[PB_RATIO_LO];
    if (type == 2) ratio = 0x10000;
    u32 frac = v.w[PB_FRAC];
    s16 h[4];
    for (int k = 0; k < 4; k++) h[k] = s16(v.w[PB_LAST + k]);
    for (int i = 0; i < kSub; i++) {
        frac += ratio;
        while (frac >= 0x10000) {
            h[0] = h[1];
            h[1] = h[2];
            h[2] = h[3];
            h[3] = fetch(v);
            frac -= 0x10000;
        }
        if (type == 0) {
            const s16* c = s_poly[(frac & 0xFFFF) >> 9];
            out[i] = clamp16((s64(h[0]) * c[0] + s64(h[1]) * c[1] + s64(h[2]) * c[2] + s64(h[3]) * c[3]) >> 15);
        } else if (type == 1) {
            out[i] = h[1] + s32((s64(h[2] - h[1]) * s64(frac & 0xFFFF)) >> 16);
        } else {
            out[i] = h[3];
        }
    }
    v.w[PB_FRAC] = u16(frac);
    for (int k = 0; k < 4; k++) v.w[PB_LAST + k] = u16(h[k]);
}

struct BusMix {
    int vol, delta, dpop;
    s32* dst;
};

// R2_AX_LOG / always once each: the mixer control values the game uses and the buses that carry
// volume with them (the control bits' meaning for this AX version, read from the game's data).
void noteMixerCtrl(const Voice& v) {
    static u16 seen[32];
    static int n = 0;
    const u16 mc = v.w[PB_MIXER_CTRL];
    for (int i = 0; i < n; i++)
        if (seen[i] == mc) return;
    if (n == 32) return;
    seen[n++] = mc;
    static const char* names[9] = {"L", "R", "S", "aL", "aR", "aS", "bL", "bR", "bS"};
    static const int vols[9] = {PB_VL, PB_VR, PB_VS, PB_VAL, PB_VAR, PB_VAS, PB_VBL, PB_VBR, PB_VBS};
    std::string with;
    for (int b = 0; b < 9; b++)
        if (v.w[vols[b]] || v.w[vols[b] + 1]) with += std::string(" ") + names[b];
    logf("ax", "mixer control %04X: volume on%s", mc, with.empty() ? " none" : with.c_str());
}

// R2_AX_VOICES=1: every running voice once a second (200 lists): format, addresses, rate, envelope
// and its bus volumes, plus what it put out (peak of the enveloped samples)
void logVoice(u32 pbAddr, const Voice& v, s32 peak) {
    static const bool on = envFlag("R2_AX_VOICES");
    if (!on || s_lists % 200 != 1) return;
    logf("ax", "voice %08X fmt %02X %s cur %08X end %08X loop %08X ratio %04X%04X src %u ve %04X%+d | L %04X R %04X S %04X "
         "aL %04X aR %04X aS %04X bL %04X bR %04X bS %04X mc %04X lpf %u | peak %d",
         pbAddr, v.w[PB_FORMAT], v.w[PB_LOOP_FLAG] ? (v.w[PB_IS_STREAM] ? "stream" : "loop") : "once", v.cur(), v.end(),
         v.loop(), v.w[PB_RATIO_HI], v.w[PB_RATIO_LO], v.w[PB_SRC_TYPE], v.w[PB_VE_VOL], s16(v.w[PB_VE_DELTA]), v.w[PB_VL],
         v.w[PB_VR], v.w[PB_VS], v.w[PB_VAL], v.w[PB_VAR], v.w[PB_VAS], v.w[PB_VBL], v.w[PB_VBR], v.w[PB_VBS],
         v.w[PB_MIXER_CTRL], v.w[PB_LPF_ON], peak);
}

void processVoice(u32 pbAddr) {
    u8* p = mem(pbAddr, PB_WORDS * 2);
    if (!p) return;
    Voice v;
    for (int i = 0; i < PB_WORDS; i++) v.w[i] = be16(p + 2 * i);
    s_voices++;
    s32 peak = 0;

    BusMix bus[9] = {
        {PB_VL, PB_DL, PB_DPOP_L, s_main[L]},     {PB_VR, PB_DR, PB_DPOP_R, s_main[R]},
        {PB_VS, PB_DS, PB_DPOP_S, s_main[S]},     {PB_VAL, PB_DAL, PB_DPOP_AL, s_auxA[L]},
        {PB_VAR, PB_DAR, PB_DPOP_AR, s_auxA[R]},  {PB_VAS, PB_DAS, PB_DPOP_AS, s_auxA[S]},
        {PB_VBL, PB_DBL, PB_DPOP_BL, s_auxB[L]},  {PB_VBR, PB_DBR, PB_DPOP_BR, s_auxB[R]},
        {PB_VBS, PB_DBS, PB_DPOP_BS, s_auxB[S]},
    };

    u32 upd = u32(v.w[PB_UPD_HI]) << 16 | v.w[PB_UPD_LO];
    s32 last = 0;
    bool ran = false;
    for (int ms = 0; ms < 5; ms++) {
        // parameter updates (pairs of PB word index, value) take effect at their millisecond
        for (u16 n = v.w[PB_UPD_NUM + ms]; n; n--) {
            const u8* e = mem(upd, 4);
            upd += 4;
            if (!e) break;
            const u16 off = be16(e), val = be16(e + 2);
            if (off < PB_WORDS) v.w[off] = val;
        }
        if (v.w[PB_RUNNING] != 1) continue;
        if (!ran) {
            ran = true;
            noteMixerCtrl(v);
            if (v.w[PB_ITD_ON]) {
                static bool warned = false;
                if (!warned) {
                    warned = true;
                    logf("ax", "a voice uses the initial time delay (surround panning): not applied");
                }
            }
        }
        s32 smp[kSub];
        resample(v, smp);
        if (v.w[PB_LPF_ON]) {  // one-pole low-pass after resampling: y = (a0 x + b0 y[-1]) >> 15
            s32 y = s16(v.w[PB_LPF_YN1]);
            const s64 a0 = v.w[PB_LPF_A0], b0 = v.w[PB_LPF_B0];
            for (int i = 0; i < kSub; i++) {
                y = clamp16((a0 * smp[i] + b0 * y) >> 15);
                smp[i] = y;
            }
            v.w[PB_LPF_YN1] = u16(s16(y));
        }
        s32 vol = v.w[PB_VE_VOL];
        const s32 vdelta = s16(v.w[PB_VE_DELTA]);
        for (int i = 0; i < kSub; i++) {
            smp[i] = s32((s64(smp[i]) * vol) >> 15);
            peak = std::max(peak, std::abs(smp[i]));
            vol = std::clamp(vol + vdelta, 0, 0xFFFF);
        }
        v.w[PB_VE_VOL] = u16(vol);
        last = smp[kSub - 1];
        const int base = ms * kSub;
        // (Pro Logic II, 7.1) how far back the voice sits: its rear (aux B L/R) against its front
        const float front = float(v.w[PB_VL]) + float(v.w[PB_VR]), rear = float(v.w[PB_VBL]) + float(v.w[PB_VBR]);
        const float wBack = front + rear > 0.f ? std::clamp((rear - front) / (rear + front), 0.f, 1.f) : 0.f;
        const float gBack = std::sqrt(wBack), gSide = std::sqrt(1.f - wBack);
        for (int b = 0; b < 9; b++) {
            s32 mv = v.w[bus[b].vol];
            const s32 md = s16(v.w[bus[b].delta]);
            if (mv == 0 && md == 0) continue;
            s32* d = bus[b].dst + base;
            const int split = b == 6 ? 0 : b == 7 ? 1 : -1;  // aux B L/R
            for (int i = 0; i < kSub; i++) {
                const s32 x = s32((s64(smp[i]) * mv) >> 15);
                d[i] += x;
                if (split >= 0) {
                    s_auxBSide[split][base + i] += float(x) * gSide;
                    s_auxBBack[split][base + i] += float(x) * gBack;
                }
                mv = std::clamp(mv + md, 0, 0xFFFF);
            }
            v.w[bus[b].vol] = u16(mv);
        }
        if (v.ended) v.w[PB_RUNNING] = 0;  // the CPU frees the voice and fades its depop
    }
    if (ran) logVoice(pbAddr, v, peak);
    // depop: what each bus last received from this voice (the CPU ramps it out when it stops)
    for (int b = 0; b < 9; b++) v.w[bus[b].dpop] = u16(clamp16((s64(last) * v.w[bus[b].vol]) >> 15));
    for (int i = 0; i < PB_WORDS; i++) {
        p[2 * i] = u8(v.w[i] >> 8);
        p[2 * i + 1] = u8(v.w[i]);
    }
    watchHost(pbAddr, PB_WORDS * 2, "DSP PB write-back");
}

// --- buffers in main memory: L[160], R[160], S[160] of big-endian s32 -------------------
void readLRSInto(u32 addr, s32 (*dst)[kN]) {
    const u8* p = mem(addr, 3 * kN * 4);
    if (!p) return;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < kN; i++) dst[c][i] += be32s(p + (c * kN + i) * 4);
}
void writeLRS(u32 addr, s32 (*src)[kN]) {
    u8* p = mem(addr, 3 * kN * 4);
    if (!p) return;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < kN; i++) put32(p + (c * kN + i) * 4, src[c][i]);
    watchHost(addr, 3 * kN * 4, "DSP aux upload");
}

// R2_AX_STEPS=1: how far each part of the mix (left channel) steps across the 5 ms frame edge - its
// first sample against its last one the frame before - next to how much it moves between samples
// inside frames, logged once a second: which part clicks at the frame edges.
constexpr int kParts = 5;
const char* const kPartNames[kParts] = {"depop", "S fold", "voices", "aux returns", "output"};
struct PartSteps {
    s32 last = 0;
    double edge = 0, inner = 0;
};
PartSteps s_parts[kParts];
s32 s_partNow[kParts][kN];
int partOf(u16 cmd) {
    switch (cmd) {
    case 0: return 0;
    case 7: case 17: return 1;
    case 2: case 3: return 2;
    case 4: case 5: case 16: case 19: return 3;
    default: return -1;
    }
}
void stepsFrameDone() {
    static u32 frames = 0;
    for (int k = 0; k < kParts; k++) {
        const s32* c = k == kParts - 1 ? s_main[L] : s_partNow[k];
        PartSteps& ps = s_parts[k];
        ps.edge += std::abs(double(c[0]) - ps.last);
        double in = 0;
        for (int i = 1; i < kN; i++) in += std::abs(double(c[i]) - c[i - 1]);
        ps.inner += in / (kN - 1);
        ps.last = c[kN - 1];
    }
    if (++frames % 200) return;
    std::string s;
    for (int k = 0; k < kParts; k++) {
        char b[64];
        snprintf(b, sizeof b, "%s%s %.0f/%.0f", k ? ", " : "", kPartNames[k], s_parts[k].edge / 200, s_parts[k].inner / 200);
        s += b;
        s_parts[k].edge = s_parts[k].inner = 0;
    }
    logf("ax", "frame-edge step / step inside frames (left, mean): %s", s.c_str());
}

void runList(u32 addr) {
    s_lists++;
    s_listDpl2 = false;
    static const bool steps = envFlag("R2_AX_STEPS");
    if (steps) memset(s_partNow, 0, sizeof s_partNow);
    s32 before[kN];
    for (int guard = 0; guard < 4096; guard++) {
        const u8* p = mem(addr, 32);
        if (!p) return;
        const u16 cmd = be16(p);
        const int part = steps ? partOf(cmd) : -1;
        if (part >= 0) memcpy(before, s_main[L], sizeof before);
        if (steps && cmd == 15) stepsFrameDone();
        struct PartDone {  // after the command: what it added to the left bus
            int part;
            const s32* before;
            ~PartDone() {
                if (part >= 0)
                    for (int i = 0; i < kN; i++) s_partNow[part][i] += s_main[L][i] - (part == 0 ? 0 : before[i]);
            }
        } partDone{part, before};
        auto arg = [&](int i) { return be16(p + 2 + 2 * i); };
        auto arg32 = [&](int i) { return u32(arg(i)) << 16 | arg(i + 1); };
        if (s_log && s_lists < 4) logf("ax", "cmd %u at %08X", cmd, addr);
        switch (cmd) {
        case 0: {  // SETUP: the buses start from the studio block's depop ramps
            const u8* spb = mem(arg32(0), 0x36);
            s32* dst[9] = {s_main[L], s_main[R], s_main[S], s_auxA[L], s_auxA[R], s_auxA[S],
                           s_auxB[L], s_auxB[R], s_auxB[S]};
            for (int b = 0; b < 9; b++) {
                s32 start = spb ? be32s(spb + b * 6) : 0;
                const s32 delta = spb ? s16(be16(spb + b * 6 + 4)) : 0;
                for (int i = 0; i < kN; i++, start += delta) dst[b][i] = start;
            }
            std::memset(s_auxBSide, 0, sizeof s_auxBSide);
            std::memset(s_auxBBack, 0, sizeof s_auxBBack);
            std::memset(s_outRear, 0, sizeof s_outRear);
            std::memset(s_outSide, 0, sizeof s_outSide);
            std::memset(s_outBack, 0, sizeof s_outBack);
            addr += 2 * 3;
            break;
        }
        case 7:     // stereo: last frame's S into L and R
        case 17: {  // surround: Dolby Surround style, -S into L, +S into R
            if (const u8* q = mem(arg32(0), kN * 4))
                for (int i = 0; i < kN; i++) {
                    const s32 x = be32s(q + i * 4);
                    s_main[L][i] += cmd == 7 ? x : -x;
                    s_main[R][i] += x;
                }
            addr += 2 * 3;
            break;
        }
        case 2: {  // the voice list, then (3) process it
            u32 pb = arg32(0);
            addr += 2 * 3;
            if (const u8* q = mem(addr, 2); q && be16(q) == 3) addr += 2;
            for (int n = 0; pb && n < 256; n++) {
                const u8* h = mem(pb, 4);
                if (!h) break;
                const u32 next = u32(be16(h)) << 16 | be16(h + 2);
                processVoice(pb);
                pb = next;
            }
            break;
        }
        case 3:  // process without a list: nothing to do
            addr += 2;
            break;
        case 4:     // aux A: up to the CPU's effect, its return (from the frame before) into main
        case 5: {   // aux B
            writeLRS(arg32(0), cmd == 4 ? s_auxA : s_auxB);
            readLRSInto(arg32(2), s_main);
            addr += 2 * 5;
            break;
        }
        case 19: {  // Pro Logic II aux A: four channels up to the effect, four returns down
            // up: aux A's L/R/S block, and its fourth channel (aux B S) in a slot of its own
            writeLRS(arg32(0), s_auxA);
            if (u8* q = mem(arg32(2), kN * 4)) {
                for (int i = 0; i < kN; i++) put32(q + i * 4, s_auxB[S][i]);
                watchHost(arg32(2), kN * 4, "DSP aux A rear upload");
            }
            // down: front L and R into main, rear L and R onto the rear (16 sends them on; 7.1: at
            // the side, an effect's return has no position)
            s32* into[4] = {s_main[L], s_main[R], s_auxB[L], s_auxB[R]};
            for (int c = 0; c < 4; c++)
                if (const u8* q = mem(arg32(4 + 2 * c), kN * 4))
                    for (int i = 0; i < kN; i++) {
                        const s32 x = be32s(q + i * 4);
                        into[c][i] += x;
                        if (c >= 2) s_auxBSide[c - 2][i] += float(x);
                    }
            addr += 2 * 13;
            break;
        }
        case 16: {  // Pro Logic II: the rear (aux B L/R) up, and down a frame later encoded into L/R
            const u32 up = arg32(0), down = arg32(2);
            if (u8* q = mem(up, 2 * kN * 4)) {
                for (int c = 0; c < 2; c++)
                    for (int i = 0; i < kN; i++) put32(q + (c * kN + i) * 4, s_auxB[c][i]);
                watchHost(up, 2 * kN * 4, "DSP rear upload");
                RearUpload* slot = &s_rearUploads[s_rearUploadNext];
                for (RearUpload& u : s_rearUploads)
                    if (u.addr == up) slot = &u;
                if (slot == &s_rearUploads[s_rearUploadNext]) s_rearUploadNext = (s_rearUploadNext + 1) % 8;
                slot->addr = up;
                std::memcpy(slot->data, s_auxB, sizeof slot->data);
                std::memcpy(slot->side, s_auxBSide, sizeof slot->side);
                std::memcpy(slot->back, s_auxBBack, sizeof slot->back);
            }
            if (const u8* q = mem(down, 2 * kN * 4)) {
                const RearUpload* known = nullptr;
                for (const RearUpload& u : s_rearUploads)
                    if (u.addr == down) known = &u;
                for (int c = 0; c < 2; c++)
                    for (int i = 0; i < kN; i++) {
                        const s32 x = be32s(q + (c * kN + i) * 4);
                        s_main[c][i] += c == L ? x : -x;
                        s_outRear[c][i] += x;
                        if (known && known->data[c][i] == x) {  // (the 7.1 split went up with it)
                            s_outSide[c][i] += known->side[c][i];
                            s_outBack[c][i] += known->back[c][i];
                        } else {
                            s_outSide[c][i] += float(x);
                        }
                    }
            }
            s_listDpl2 = true;
            addr += 2 * 5;
            break;
        }
        case 18:  // compressor: not applied
            addr += 2 * 5;
            break;
        case 14: {  // OUTPUT: S up for the next frame's fold, 16-bit stereo to the AI buffer
            if (u8* surr = mem(arg32(0), kN * 4))
                for (int i = 0; i < kN; i++) put32(surr + i * 4, s_main[S][i]);
            const u32 lr = arg32(2);
            if (u8* d = mem(lr, kN * 4)) {
                DiscreteBlock& blk = s_blocks[s_blockNext];
                s_blockNext = (s_blockNext + 1) % 8;
                blk.addr = lr;
                for (int i = 0; i < kN; i++) {
                    const s16 l = clamp16(s_main[L][i]), r = clamp16(s_main[R][i]);
                    d[i * 4 + 0] = u8(u16(l) >> 8); d[i * 4 + 1] = u8(l);
                    d[i * 4 + 2] = u8(u16(r) >> 8); d[i * 4 + 3] = u8(r);
                    // discrete: the front without the rear encoded into it, the rear on its own
                    const s32 rl = s_outRear[L][i], rr = s_outRear[R][i];
                    s16* ch = blk.ch[i];
                    ch[0] = clamp16(s64(s_main[L][i]) - rl);
                    ch[1] = clamp16(s64(s_main[R][i]) + rr);
                    ch[2] = clamp16(rl);  // 5.1: all of the rear
                    ch[3] = clamp16(rr);
                    ch[4] = clamp16(std::lround(s_outBack[L][i]));  // 7.1: back and side pairs
                    ch[5] = clamp16(std::lround(s_outBack[R][i]));
                    ch[6] = clamp16(std::lround(s_outSide[L][i]));
                    ch[7] = clamp16(std::lround(s_outSide[R][i]));
                }
                std::memcpy(blk.stereo, d, sizeof blk.stereo);
                // R2_SURROUND_LOG=1: levels every quarter second (Lt, Rt, the rear, the front without it)
                static const bool slog = envFlag("R2_SURROUND_LOG");
                if (slog) {
                    static double e[6];
                    static int frames = 0;
                    for (int i = 0; i < kN; i++) {
                        const double v[6] = {double(s_main[L][i]), double(s_main[R][i]), double(s_outRear[L][i]),
                                             double(s_outRear[R][i]), double(blk.ch[i][0]), double(blk.ch[i][1])};
                        for (int k = 0; k < 6; k++) e[k] += v[k] * v[k];
                    }
                    if (++frames == 50) {
                        auto dbv = [](double x) { return x > 0 ? 10.0 * std::log10(x / (50.0 * kN) / (32768.0 * 32768.0)) : -120.0; };
                        logf("ax", "surround: Lt %.1f Rt %.1f rearL %.1f rearR %.1f FL %.1f FR %.1f dB", dbv(e[0]), dbv(e[1]),
                             dbv(e[2]), dbv(e[3]), dbv(e[4]), dbv(e[5]));
                        frames = 0;
                        std::memset(e, 0, sizeof e);
                    }
                }
            }
            watchHost(lr, kN * 4, "DSP output");
            aiTraceEvent('M', lr);
            addr += 2 * 5;
            break;
        }
        case 15:  // END
            if (s_listDpl2 != s_dpl2) {
                s_dpl2 = s_listDpl2;
                logf("ax", "Pro Logic II mixing %s (the game's SOUND option): the rear %s", s_dpl2 ? "on" : "off",
                     s_dpl2 ? "is encoded into the stereo, and played on rear speakers with 5.1 / 7.1 output"
                            : "is gone");
            }
            return;
        default: {
            static int warned = 0;
            if (warned++ < 8) logf("ax", "unknown command %u at %08X", cmd, addr);
            return;
        }
        }
    }
}

}  // namespace

bool axDspActive() {
    static const bool on = gameSym("AXInit") != 0;
    return on;
}

bool axDspMail(u32 mail, u32& reply) {
    static bool init = false;
    if (!init) {
        init = true;
        initPolyphase();
        s_log = envFlag("R2_AX_LOG");
        logf("ax", "AX ucode run at the command-list level");
    }
    if (s_expectList) {
        s_expectList = false;
        runList(mail);
        reply = 0xDCD10001;  // done with this frame: the task manager calls AX's resume callback
        return true;
    }
    if ((mail >> 16) == 0xBABE) {
        s_pendingSize = mail & 0xFFFF;
        s_expectList = true;
        return false;
    }
    if (s_log) logf("ax", "mail %08X ignored", mail);
    return false;
}

const s16* axDiscreteBlock(const u8* stereo, u32 frames) {
    if (frames != kN) return nullptr;
    for (const DiscreteBlock& b : s_blocks)
        if (b.addr && !std::memcmp(b.stereo, stereo, sizeof b.stereo)) return &b.ch[0][0];
    return nullptr;
}

std::string axDspStats() {
    char b[96];
    snprintf(b, sizeof b, "%llu lists, %llu voice frames", (unsigned long long)s_lists, (unsigned long long)s_voices);
    s_lists = s_voices = 0;
    return b;
}

}  // namespace rt

// --- save states ----------------------------------------------------------------------------
#include "../savestate.h"
namespace rt {
void axSaveState(state::Writer& w) {
    w.section("AX  ");
    w.pod(s_pendingSize);
    w.pod(s_expectList);
}
void axLoadState(state::Reader& r) {
    r.section("AX  ");
    r.pod(s_pendingSize);
    r.pod(s_expectList);
}
}  // namespace rt
