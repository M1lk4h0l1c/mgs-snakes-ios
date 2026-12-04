// The port's Vulkan HDR layer as loaded into this process (hdr_layer.cpp; the layer: src/vk_hdr_layer)
#pragma once

namespace rt::gfx::hdrlayer {
bool loaded();               // the Vulkan loader loaded it (Dawn's Vulkan instance exists)
int caps();                  // what the window's surface offers: bit 0 scRGB, bit 1 HDR10
int used();                  // the last swap chain's color space: 0 sRGB, 1 scRGB, 2 HDR10
bool colorspaceExtension();  // VK_EXT_swapchain_colorspace is on
void setMode(int mode);      // 0 SDR, 1 scRGB, 2 HDR10: the color space swap chains get from now on
}  // namespace rt::gfx::hdrlayer
