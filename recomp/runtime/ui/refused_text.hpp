// What the settings menu says beside an option that is chosen and isn't
// running, as the graphics card couldn't take it (gfx::Renderer::Refusals).
#pragma once

#include <cstdint>
#include <string>

namespace qilin {

inline std::string refused_option(const std::string& name, bool memory) {
    return memory ? name + " is off: the graphics card has too little free memory for it. With a lower render resolution it may fit after "
                           "restarting the game."
                  : name + " is off: this graphics card can't run it.";
}

// The render resolution chosen (as multiples of the game's 640x480) and the one in use; nothing where they are the same.
inline std::string refused_resolution(uint32_t wanted_x, uint32_t wanted_y, uint32_t used_x, uint32_t used_y, bool memory) {
    if (wanted_x == used_x && wanted_y == used_y) return {};
    const auto size = [](uint32_t x, uint32_t y) { return std::to_string(640 * x) + "x" + std::to_string(480 * y); };
    return "In use: " + size(used_x, used_y) + ". " +
           (memory ? "The graphics card has too little free memory for " : "The graphics card's largest picture is too small for ") + size(wanted_x, wanted_y) + ".";
}

}  // namespace qilin
