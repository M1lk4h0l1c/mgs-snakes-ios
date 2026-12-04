// NVIDIA DLSS (dlss.cpp): Windows, Direct3D 12, RTX GPUs; builds without the SDK have none
#pragma once
#include <string>

namespace rt::gfx::dlss {
void init();                  // after Aurora is up: NGX on Dawn's Direct3D 12 device, DLSS's availability
void shutdown();
bool available();             // DLSS can run here
const std::string& status();  // for the log and the menu: "available", "needs Direct3D 12", ...
}  // namespace rt::gfx::dlss
