// Road Rage's own word for where it is, a bit of its main loop's object
// (0x206918, +0x2C): 4 the front end and 8 its results, 0x10 and 0x200 loading
// into and out of a race, 0x800 before it is run again (0x8E4AC; then 0x10),
// 0x20 the race, 0x40 paused, 0x1000 Mission Over. Its code tests 0x13F0 for
// "in the game" (0x69AB9). The E3 2001 demo has the same bits, up to 0x400.
#pragma once

#include <cstdint>

namespace qilin::host::road_rage {

inline constexpr uint32_t kContext = 0x206944, kFrontEnd = 0xC, kInGame = 0x13F0, kRace = 0x20, kLoading = 0x10 | 0x200 | 0x800;

// A loading page, paced by its work, told frame by frame. The states go on
// through the race's opening view, which is paced as the race is: told by its
// draws, over 300 where the page has 4. The results' state (8) begins with the
// loading page out of the race, up to its first whole picture; what it shows
// after that, however little, has its own time.
struct LoadingPage {
    uint32_t state = 0;
    bool shown = false;
    constexpr bool operator()(uint32_t context, uint32_t draws) {
        if (context != state) state = context, shown = false;
        if (draws >= 20) shown = true;
        return draws < 20 && ((context & kLoading) != 0 || (context == 8 && !shown));
    }
};

}  // namespace qilin::host::road_rage
