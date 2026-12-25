// The settings menu's text size for its window.
#pragma once

#include <algorithm>
#include <cstdint>

namespace qilin {

// A window `width` x `height` (in the units the menu is laid out in), on a
// screen whose contents are shown `display` times larger (Windows' 150% is
// 1.5): the text grows with the window, by whichever side is tighter (a
// narrow, tall window ran its lines off the right by its height alone), and
// is kept readable on a dense screen's small window as far as its lines fit.
// percent: the player's own size on top, as far as the window's width has room
// for the menu's lines.
inline float menu_scale(int width, int height, float display, uint32_t percent = 100) {
    const float w = float(std::max(width, 1)), h = float(std::max(height, 1));
    const float grown = std::min(h / 720.0f, w / 960.0f);
    const float readable = std::min(0.8f * std::clamp(display, 1.0f, 4.0f), std::max(0.8f, w / 800.0f));
    const float usual = std::clamp(std::max(grown, readable), 0.8f, 3.0f) * 1.25f;
    return std::min(usual * float(percent) / 100.0f, std::max(usual, w / 640.0f));
}

}  // namespace qilin
