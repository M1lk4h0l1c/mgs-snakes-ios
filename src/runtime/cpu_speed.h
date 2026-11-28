#pragma once
// Full CPU speed on SteamOS (cpu_speed.cpp). SteamOS's default CPU policy (amd-pstate's
// "balance_performance" energy preference under the "powersave" governor) held a Steam Deck's
// cores at their 2.4 GHz base clock in this game: the game thread needs about 1.45x that for 60
// frames a second at the Cargo Dock (it ran at 30). steamos-manager lets the player's own programs
// choose the governor (steamosctl, no password): "performance" while the game runs (the cores
// boost to 3.5 GHz), the governor found at start again when it quits. Only on SteamOS (where
// steamosctl is), only with the setting full_cpu_speed on; elsewhere it only logs the policy.
#include <string>

namespace rt::cpuspeed {

// At start, after the settings: the CPU policy into the log, then the setting applied
void init();

// The setting changed (menu): applied at once
void apply(bool on);

// Before the process ends or replaces itself (quit, a restart): the governor found at start
// back. A restart (execv) hands it to the new image, which gives it back when it quits.
void restore(bool forRestart);

// For the menu: whether the setting does anything here, and what it is doing now
bool available();
std::string statusText();

}  // namespace rt::cpuspeed
