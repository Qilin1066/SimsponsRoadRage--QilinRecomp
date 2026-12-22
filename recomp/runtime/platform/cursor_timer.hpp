// When the mouse's cursor is over the game: shown while the settings menu
// wants it and for a moment after the mouse moves, else hidden (it stood in
// the middle of the picture for the whole of a race played full screen).
#pragma once

#include <cstdint>

namespace qilin::platform {

class CursorTimer {
public:
    static constexpr uint64_t kShownMs = 2000;

    void moved(uint64_t now) { until_ = now + kShownMs; }
    // Whether the cursor should show now; `wanted`: the menu is up.
    bool visible(uint64_t now, bool wanted) {
        if (wanted) moved(now);  // and a moment after the menu closes
        return wanted || now < until_;
    }

private:
    uint64_t until_ = kShownMs;  // (the start of the run counts as a move)
};

}  // namespace qilin::platform
