// The cheats of Dolphin's code list for this game (its Sys/GameSettings/GGSEA4.ini and the Gecko
// versions players use), built in: the same places in Snake's status record, written by
// hle_game.cpp cheatsTick while in play. Items and weapons by the game's own slots - the item array
// at the record + 0x364, the weapon (ammo) array at + 0x2D4; settings.ini names them by key.
#pragma once

namespace rt::cheats {

struct Give {
    int slot;           // the game's item / weapon slot
    const char* key;    // settings.ini (cheat_items= / cheat_weapons=, comma-separated)
    const char* label;  // the CHEATS page
    int amount;         // items: the count kept (the codes' own); weapons: used when the game has no most
};

// Items (the item window): kept at least at this count. (Stealth suit 8 and bandana 32 have
// toggles of their own.) The keycard's 99 is a level that opens every door.
inline constexpr Give kItems[] = {
    {1, "rations", "Rations", 5},
    {3, "medicine", "Cold medicine", 1},
    {4, "bandages", "Bandages", 10},
    {5, "pentazemin", "Pentazemin", 10},
    {7, "body_armor", "Body armor", 1},
    {9, "mine_detector", "Mine detector", 1},
    {11, "gas_mask", "Gas mask", 1},
    {12, "night_vision", "Night vision goggles", 1},
    {13, "thermal", "Thermal goggles", 1},
    {14, "scope", "Scope", 1},
    {15, "camera", "Digital camera", 1},
    {16, "box_a", "Cardboard box A", 1},
    {18, "keycard", "Level 99 keycard", 99},
    {20, "rope", "Rope", 1},
    {22, "box_b", "Cardboard box B", 1},
    {23, "box_c", "Cardboard box C", 1},
    {24, "ketchup", "Ketchup", 1},
    {25, "rp_sensor", "RP sensor", 1},
    {29, "suppressor", "SOCOM suppressor", 1},
    {34, "mo_disc", "MO disc", 1},
    {41, "handkerchief", "Handkerchief", 1},
};

// Weapons (the weapon window): given, with their ammo kept at the most the game allows (the same
// numbers as the codes': M9 46, SOCOM 61, ... FAMAS 211).
inline constexpr Give kWeapons[] = {
    {1, "m9", "M9", 46},
    {3, "socom", "SOCOM", 61},
    {4, "psg1", "PSG1", 61},
    {6, "nikita", "Nikita", 40},
    {7, "stinger", "Stinger", 40},
    {8, "claymore", "Claymore", 16},
    {9, "c4", "C4", 16},
    {10, "chaff", "Chaff grenade", 20},
    {11, "stun", "Stun grenade", 20},
    {16, "magazine", "Empty magazine", 100},
    {17, "grenade", "Grenade", 20},
    {18, "famas", "FAMAS", 211},
    {19, "psg1t", "PSG1-T", 61},
    {21, "book", "Book", 5},
};

inline constexpr int kItemPalKey = 42;  // the PAL key's form: 0 none, 1 warm (yellow), 2 cold (blue), 3 hot (red)
inline constexpr const char* kPalKeyNames[] = {"game", "none", "warm", "cold", "hot"};  // settings pal_key (-1..3)

}  // namespace rt::cheats
