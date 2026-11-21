#pragma once
// The session log's start lines about the build, the PC and the display (sysinfo.cpp).
namespace rt::sysinfo {
void logStart();    // the build's commit and package, how it was started; CPU threads / AVX2, RAM, GPU driver and video memory
void logDisplay();  // the window's display (mode, refresh, HDR) and the window, once Aurora is up
}  // namespace rt::sysinfo
