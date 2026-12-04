// Game code that differs from what this build recompiled: changed while the game runs by mods
// (codes that write into the game's code, and code those mods add, which patches more) or on the
// disc itself (a patched image). Such a function runs in the interpreter, from the code in guest
// memory - as the console would run it - and everything else stays recompiled.
#pragma once
#include <string>

#include "ctx.h"

namespace rt::codepatch {

// bootDisc, main.dol loaded: whether the disc's main.dol and modules are the files this build was
// made from (main.cpp logDiscIdentity); if not, the functions that differ run in the interpreter
void boot(bool discMatchesBuild);
// hle_OSLink, after the game linked a module at module / bss (its bss decides the code's words)
void moduleLinked(u32 module, u32 bss);
// codes.cpp, every retrace: whether enabled codes change the game's code (then guest memory is
// compared with the disc's code, a slice every retrace; R2_CODE_SCAN=1 forces it, for tests)
void setWatching(bool on);
void stateLoaded();  // savestate.cpp: memory replaced (the module is in it)
bool moduleLive();   // the game's module is linked (OSLink ran, or a state of a game in progress was loaded)
void retrace();                    // hw.cpp onVi
void checkNow();                   // main.cpp after the codes' boot pass: all the code in memory now
void touched(u32 addr, u32 len);  // icbi, the codes engine writing into code: checked now
bool runChanged(Ctx& c, u32 addr, u32 index);  // fnEntry for a changed function
// the log / menu: "" or "2 functions changed by mods (in the interpreter)"
std::string summary();

}  // namespace rt::codepatch
