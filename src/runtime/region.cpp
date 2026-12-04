// The releases of the game built into this program (USA GGSEA4, Europe GGSPA4, Japan GGSJA4): each
// one's code is recompiled from its own disc into namespace rt::<ID> (src/recompiler, config/<ID>,
// tools/region_match.py), and the disc the player starts decides which one runs. Selecting a
// release points the runtime's tables (table.h) at its code, names and hooks; the hooks themselves
// (hle_*) are shared and find the release's addresses through gameSym().
#include <string>

#include "runtime.h"
#include "table.h"

namespace rt {

const FuncEntry* g_funcTable = nullptr;
u32 g_funcCount = 0;
u8* g_fnFlags = nullptr;
const FuncRange* g_funcRange = nullptr;
const SymName* g_symNames = nullptr;
const FuncEntry* g_origTable = nullptr;
const RelModule* g_relModules = nullptr;
u64 g_dolHash = 0;

namespace {
const RegionCode* s_region = nullptr;
u32 s_dolLo = 0, s_dolHi = 0, s_relLo = 0, s_relHi = 0;  // (the translated functions' extent)
bool s_chosen = false;  // (the disc's release selected: before, the first one's tables stand in)
}

bool regionChosen() { return s_chosen; }

const RegionCode* findRegion(const std::string& gameId) {
    for (u32 i = 0; i < g_regionCount; i++)
        if (gameId == g_regions[i]->id) return g_regions[i];
    return nullptr;
}

void selectRegion(const RegionCode* r) {
    s_chosen = r != nullptr;
    if (!r) r = g_regions[0];
    s_region = r;
    g_funcTable = r->funcs;
    g_funcCount = r->funcCount;
    g_fnFlags = r->fnFlags;
    g_funcRange = r->funcRange;
    g_symNames = r->symNames;
    g_origTable = r->origTable;
    g_relModules = r->relModules;
    g_dolHash = r->dolHash;
    s_dolLo = s_relLo = 0xFFFFFFFFu;
    s_dolHi = s_relHi = 0;
    for (u32 i = 0; i < r->funcCount; i++) {
        const FuncRange& f = r->funcRange[i];
        u32& lo = f.lo >= 0x80000000u ? s_dolLo : s_relLo;
        u32& hi = f.lo >= 0x80000000u ? s_dolHi : s_relHi;
        if (f.lo < lo) lo = f.lo;
        if (f.hi > hi) hi = f.hi;
    }
}

bool inGameText(u32 a) { return (a >= s_dolLo && a < s_dolHi) || (a >= s_relLo && a < s_relHi); }

const char* regionId() { return s_region ? s_region->id : ""; }

const char* regionName(const std::string& gameId) {
    if (gameId == "GGSEA4") return "USA";
    if (gameId == "GGSPA4") return "Europe";
    if (gameId == "GGSJA4") return "Japan";
    return "";
}

std::string regionList() {
    std::string s;
    for (u32 i = 0; i < g_regionCount; i++) {
        if (!s.empty()) s += i + 1 == g_regionCount ? " or " : ", ";
        s += std::string(regionName(g_regions[i]->id)) + " (" + g_regions[i]->id + ")";
    }
    return s;
}

}  // namespace rt
