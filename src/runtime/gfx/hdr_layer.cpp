// The port's Vulkan HDR layer (src/vk_hdr_layer), as the game reaches it: the Vulkan loader loads it
// into this process when Dawn creates its Vulkan instance (main.cpp vkHdrLayerSetup points the loader
// at it), and its functions say what the window's surface offers and which color space the last swap
// chain got, and take the HDR mode wanted.
#include "hdr_layer.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace rt::gfx::hdrlayer {
namespace {
struct Functions {
    void (*setMode)(int) = nullptr;
    int (*caps)() = nullptr;
    int (*used)() = nullptr;
    int (*colorspaceExt)() = nullptr;
};

Functions find() {
    Functions f;
#ifdef _WIN32
    const HMODULE m = GetModuleHandleW(L"tsr_hdr_layer.dll");
    if (!m) return f;
    const auto sym = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(m, n)); };
#elif defined(__linux__) && !defined(__ANDROID__)
    void* m = dlopen("libtsr_hdr_layer.so", RTLD_NOW | RTLD_NOLOAD);
    if (!m) return f;
    const auto sym = [&](const char* n) { return dlsym(m, n); };
#else
    const auto sym = [](const char*) -> void* { return nullptr; };
#endif
    f.setMode = reinterpret_cast<void (*)(int)>(sym("tsr_hdr_layer_set_mode"));
    f.caps = reinterpret_cast<int (*)()>(sym("tsr_hdr_layer_caps"));
    f.used = reinterpret_cast<int (*)()>(sym("tsr_hdr_layer_used"));
    f.colorspaceExt = reinterpret_cast<int (*)()>(sym("tsr_hdr_layer_colorspace_ext"));
    return f;
}

const Functions& functions() {
    static const Functions f = find();
    return f;
}
}  // namespace

bool loaded() { return functions().caps != nullptr; }
int caps() { return functions().caps ? functions().caps() : 0; }
int used() { return functions().used ? functions().used() : 0; }
bool colorspaceExtension() { return functions().colorspaceExt && functions().colorspaceExt() == 1; }
void setMode(int mode) {
    if (functions().setMode) functions().setMode(mode);
}
}  // namespace rt::gfx::hdrlayer
