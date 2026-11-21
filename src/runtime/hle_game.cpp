// The game module: The Twin Snakes' hooks (config/GGSEA4/hooks.txt) and the addresses the
// runtime needs from the game.
//
// Nothing of the game itself is identified yet beyond the SDK: the port options Red Two has for
// Rogue Leader (frame delta at high frame rates, cutscene skip, widescreen cameras and culling,
// HUD anchoring, cheats) are found again here one by one; Red Two's hle_game.cpp shows what each
// needed there.
#include "runtime.h"
#include "settings.h"
#include "table.h"

#include <cstdio>
#include <cstring>

namespace rt {

// An address named in config/GGSEA4/symbols.txt (functions and data the runtime uses), or 0
// when it has not been identified: callers then leave out what needs it.
u32 gameSym(const char* name) {
    for (const SymName* s = g_symNames; s->name; s++)
        if (!strcmp(s->name, name)) return s->addr;
    return 0;
}

// OSLink(module r3, bss r4): the game's code is a module (shared/mgso.rel) the recompiler linked
// ahead of time at the addresses layout.txt names (g_relModules). Its code refers to its bss in
// thousands of places, so the game has to link it exactly there: the module is copied to a fixed
// virtual address, the bss comes from the heap. Any other address would run code that does not
// match the module, so that stops with a message instead.
void hle_OSLink(Ctx& c) {
    static const GuestFn orig = lookupOrig(gameSym("OSLink"));
    if (!orig) fatal("hle_OSLink: OSLink is not hooked at its symbols.txt address");
    const u32 module = c.r[3], bss = c.r[4];
    const u32 id = rd32(module), bssSize = rd32(module + 0x20);
    logf("boot", "OSLink: module %u at %08X, bss %08X (%u bytes)", id, module, bss, bssSize);
    bool linked = false;
    for (const RelModule* m = g_relModules; m->path; m++) {
        if (m->addr != module) continue;
        linked = true;
        if (m->bss != bss)
            fatal("the game module %s got its bss at %08X, but this build linked it for %08X: the recompiled code "
                  "would not match it (config/GGSEA4/layout.txt)",
                  m->path, bss, m->bss);
    }
    if (!linked) logf("boot", "module %u at %08X is not recompiled: it runs in the interpreter", id, module);
    orig(c);
}

bool cinematicSkip() { return false; }  // not wired up yet

// The area the game has loaded: two stage records in the module's bss (StageSlotA / StageSlotB in
// symbols.txt; the module's data points at them from 0x7F493638) hold its name at +0x30 -
// "area01a" at the dock, "area02a_helipad" and the like elsewhere. Which of the two is the
// current one and which the next is not known yet: the log names both when they differ. Read
// from MEM1 directly (fixed addresses: the bss is checked at OSLink), never through the VM.
std::string stageName(const char* sym) {
    const u32 a = gameSym(sym);
    if (!a) return {};
    const u8* p = physPtr((a + 0x30) & 0x01FFFFFFu, 24);
    if (!p) return {};
    std::string s;
    for (int i = 0; i < 24 && p[i]; i++) {
        if (p[i] < 0x20 || p[i] > 0x7E) return {};  // not a name (yet)
        s += char(p[i]);
    }
    return s;
}

// Stage names say what kind of moment it is (seen in a run: init at boot, n_title for the title
// and its menus, demo50a the intro, demo01a the opening cutscene, area01a the dock in play).
const char* stageKind(const std::string& n) {
    if (n == "init") return "booting";
    if (n.rfind("n_", 0) == 0) return "title and menus";
    if (n.rfind("demo", 0) == 0) return "cutscene";
    if (n.rfind("area", 0) == 0) return "in play";
    return "";
}

// Slot A takes a new stage first and slot B follows it a moment later (B: the stage before).
std::string areaText() {
    const std::string a = stageName("StageSlotA"), b = stageName("StageSlotB");
    if (a.empty() && b.empty()) return "no stage loaded";
    const std::string& cur = a.empty() ? b : a;
    const char* k = stageKind(cur);
    std::string s = (a != b && !a.empty() && !b.empty() ? "loading stage " : "stage ") + cur;
    if (*k) s += std::string(" (") + k + ")";
    if (a != b && !a.empty() && !b.empty()) s += " from " + b;
    return s;
}

// For marker and state lines: what the game is doing.
std::string gameStateText() {
    char b[64];
    snprintf(b, sizeof b, "; retrace %u", viRetraceCount());
    return areaText() + b;
}

// Every retrace (hw.cpp onVi): a [state] line whenever the area changes.
void gameStateTick() {
    static std::string last;
    static u32 n = 0;
    if (++n % 15) return;  // (four times a second is enough)
    const std::string now = areaText();
    if (now == last) return;
    last = now;
    logf("state", "%s", now.c_str());
}

// The camera aspect for widescreen: the game's cameras are not identified yet (Aurora widens
// the 3D view on its own; the game still culls for 4:3).
void setGameAspect(double) {}

// Rogue Leader's passcode unlocks have no counterpart here: the menu lists none (state -1).
namespace unlocks {
const char* name(int) { return ""; }
const char* help(int) { return ""; }
int state(int) { return -1; }
void set(int, bool) {}
}  // namespace unlocks

}  // namespace rt

// --- save states ----------------------------------------------------------------------------
#include "savestate.h"
namespace rt {
void hleSaveState(state::Writer& w) { w.section("HLE "); }
void hleLoadState(state::Reader& r) { r.section("HLE "); }
void hleAfterLoad() {}
}  // namespace rt
