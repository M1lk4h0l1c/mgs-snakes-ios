// Tables emitted by the recompiler (gen/table.cpp).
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

extern const FuncEntry g_funcTable[];
extern const u32 g_funcCount;
// each function's code as the build translated it (same order as g_funcTable): its words from
// lo to hi, FNV-1a 64 of their bytes (code_patch.cpp compares the code the game runs with it)
struct FuncRange {
    u32 lo, hi;
    u64 hash;
};
extern const FuncRange g_funcRange[];
extern const SymName g_symNames[];  // terminated by {0, nullptr}
extern const FuncEntry g_origTable[];  // translated bodies of hooked functions, {0, nullptr}-terminated
// Modules the recompiler linked ahead of time (layout.txt rel): where it linked them, {0, 0, nullptr}-terminated
struct RelModule {
    u32 addr, bss;
    const char* path;
    u64 hash;  // FNV-1a 64 of the module file the build was made from
};
extern const RelModule g_relModules[];
extern const u64 g_dolHash;  // FNV-1a 64 of the main.dol the build was made from

}  // namespace rt
