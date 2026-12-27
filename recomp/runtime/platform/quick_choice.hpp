// Several settings at once, for who doesn't want to go through them: how much
// the picture asks of the graphics card, and the least delay from a button
// pressed to what it does on the screen.
#pragma once

#include <cstdint>

#include "settings.hpp"

namespace qilin::platform {

enum class Quality : uint8_t { Light, Balanced, Best };

// The resolution, the edges and the textures; the colours, the shape and the
// rest are the player's own.
inline void choose_quality(Settings& s, Quality q) {
    s.resolution = q == Quality::Light ? 1 : q == Quality::Balanced ? 2 : 0;  // (0: the window's size)
    s.fsr = q != Quality::Best;
    s.smaa = q != Quality::Light;
    s.fsr3 = Settings::Fsr3::Off;
    s.fsr3_fg = false;
    s.anisotropy = q == Quality::Light ? 1 : q == Quality::Balanced ? 4 : 16;
}
inline bool has_quality(const Settings& s, Quality q) {
    Settings t;
    choose_quality(t, q);
    return s.resolution == t.resolution && s.fsr == t.fsr && s.smaa == t.smaa && s.fsr3 == t.fsr3 && s.fsr3_fg == t.fsr3_fg && s.anisotropy == t.anisotropy;
}

// No picture waits for the screen, and none is held for one made in between.
// The frame rate stays as it is chosen.
inline void choose_least_delay(Settings& s) { s.vsync = false, s.low_latency = true, s.fsr3_fg = false; }
inline bool has_least_delay(const Settings& s) { return !s.vsync && s.low_latency && !s.fsr3_fg; }

}  // namespace qilin::platform
