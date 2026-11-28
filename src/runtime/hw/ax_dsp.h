#pragma once
// The SDK's AX audio DSP ucode emulated at the command-list level (HLE); see ax_dsp.cpp.
#include <string>

#include "../ctx.h"

namespace rt {

// The game mixes with the SDK's AX library (AXInit named in symbols.txt): its ucode is run by
// ax_dsp.cpp instead of the MusyX one (musyx_dsp.cpp).
bool axDspActive();
// A CPU->DSP mail while the AX ucode runs. Returns true with the DSP's answer in `reply` when a
// command list was processed (the caller posts it with a DSP interrupt).
bool axDspMail(u32 mail, u32& reply);
std::string axDspStats();  // lists and voice frames since the last call
// The discrete channels of an output block (5.1 / 7.1 output), found by the AI DMA's stereo data,
// as musyxDiscreteBlock: per frame FL, FR, rear L, rear R, back L, back R, side L, side R. The rear
// is there in the game's Pro Logic II mode; otherwise the front pair is the stereo.
const s16* axDiscreteBlock(const u8* stereo, u32 frames);

}  // namespace rt
