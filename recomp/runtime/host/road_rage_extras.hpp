// What the settings menu turns on in The Simpsons: Road Rage that the game has
// itself: its cheats, its three hidden cars, and its start without the films.
// Kept apart from the hooks (game_hooks.cpp) so that it can be tried without
// the game.
//
// The game's state object (0x207918) holds the cheats in force as bits
// (+0x274), set by a code of four buttons (0x152A0, from the table at
// 0x1BED88) and let go when the front end starts anew (0x14790). A driver's
// bit has a word of its own (+0x278, by the bit's number) for the controller
// that typed it, 0xFFFFFFFF for none: whom that player picks becomes the
// hidden driver (0x732D8).
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace qilin::host::extras {

// In the order of Settings::cheats' bits (settings.cpp's kCheats names them).
struct Cheat {
    std::string_view name;
    uint32_t bits;
};
inline constexpr std::array<Cheat, 10> kCheats = {{
    {"night", 0x8},
    {"more_cameras", 0x10},
    {"from_above", 0x410},
    {"side_by_side", 0x80},
    {"no_map", 0x8000},
    {"slow_motion", 0x200},
    {"flat_people", 0x100},
    {"special_moves", 0x10000},
    {"collision_boxes", 0x8000000},
    {"time_trial", 0x2},
}};

inline constexpr std::array<uint32_t, 4> kHiddenCars = {0, 0x20, 0x40, 0x1};  // none; Burns' limousine, the nuclear bus, the red brick car
inline constexpr uint32_t kNobody = 0xFFFFFFFF;

// The bits the chosen cheats stand for.
constexpr uint32_t cheat_bits(uint32_t chosen) {
    uint32_t bits = 0;
    for (size_t k = 0; k < kCheats.size(); ++k)
        if (chosen >> k & 1) bits |= kCheats[k].bits;
    return bits;
}

// The game's word with the chosen bits in it. Bits the game had already (a
// code typed in) stay when the menu lets go of them: `ours` are those that
// came from here.
constexpr uint32_t with_cheats(uint32_t word, uint32_t wanted, uint32_t& ours) {
    word &= ~(ours & ~wanted);
    ours = (ours & wanted) | (wanted & ~word);
    return word | wanted;
}

}  // namespace qilin::host::extras
