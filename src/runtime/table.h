// Tables emitted by the recompiler (gen/<release>/table.cpp), one RegionCode per release of the
// game built into the program (gen/regions.cpp); the release being run is selected before it boots
// (region.cpp selectRegion), and the pointers below are its tables.
#pragma once
#include "ctx.h"

namespace rt {

struct FuncEntry {
    u32 addr;
    GuestFn fn;
};
struct SymName {
    u32 addr;
    const char* name;
};
// each function's code as the build translated it (same order as the function table): its words
// from lo to hi, FNV-1a 64 of their bytes (code_patch.cpp compares the code the game runs with it)
struct FuncRange {
    u32 lo, hi;
    u64 hash;
};
// Modules the recompiler linked ahead of time (layout.txt rel): where it linked them, {0, 0, nullptr}-terminated
struct RelModule {
    u32 addr, bss;
    const char* path;
    u64 hash;  // FNV-1a 64 of the module file the build was made from
};

// One release's recompiled code: USA GGSEA4, Europe GGSPA4, Japan GGSJA4
struct RegionCode {
    const char* id;
    const FuncEntry* funcs;
    u32 funcCount;
    u8* fnFlags;  // each function's flags (ctx.h kFnTraced / kFnChanged), table order
    const FuncRange* funcRange;
    const SymName* symNames;     // terminated by {0, nullptr}
    const FuncEntry* origTable;  // translated bodies of hooked functions, {0, nullptr}-terminated
    const RelModule* relModules;
    u64 dolHash;  // FNV-1a 64 of the main.dol the build was made from
};
extern const RegionCode* const g_regions[];  // gen/regions.cpp: the releases built in, USA first
extern const u32 g_regionCount;

// The release being run (selectRegion): its tables
extern const FuncEntry* g_funcTable;
extern u32 g_funcCount;
extern const FuncRange* g_funcRange;
extern const SymName* g_symNames;
extern const FuncEntry* g_origTable;
extern const RelModule* g_relModules;
extern u64 g_dolHash;

}  // namespace rt
