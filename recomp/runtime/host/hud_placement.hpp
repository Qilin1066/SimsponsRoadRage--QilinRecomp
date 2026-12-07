// Corner HUD placement in guest framebuffer pixels; independent of the GPU.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace qilin::host::hud {

using Rect = std::array<float, 4>;  // left, right, top, bottom
struct Offset { float x = 0, y = 0; };

// Nearby pieces form one rigid group. Native inset viewports are included in
// the layout so the minimap, its frame, icons and clipping share an anchor.
inline Offset corner_inset(Rect group, std::span<const Rect> layout, float width, float height,
                           float squeeze, unsigned inset_x, unsigned inset_y) {
    const auto usable = [&](const Rect& r) {
        return std::ranges::all_of(r, [](float v) { return std::isfinite(v); }) &&
               r[1] > r[0] && r[3] > r[2] && r[1] - r[0] < 0.8f * width && r[3] - r[2] < 0.8f * height;
    };
    if (!(width > 0 && height > 0 && squeeze > 0) || !usable(group)) return {};
    const float gap_x = 0.02f * width, gap_y = 0.02f * height;
    for (bool grew = true; grew;) {
        grew = false;
        for (const Rect& r : layout) {
            if (!usable(r) || r[0] > group[1] + gap_x || r[1] < group[0] - gap_x ||
                r[2] > group[3] + gap_y || r[3] < group[2] - gap_y) continue;
            const Rect joined = {std::min(group[0], r[0]), std::max(group[1], r[1]),
                                 std::min(group[2], r[2]), std::max(group[3], r[3])};
            if (joined != group) group = joined, grew = true;
        }
    }
    const float centre_x = (group[0] + group[1]) * 0.5f, centre_y = (group[2] + group[3]) * 0.5f;
    const bool left = centre_x < width / 3, right = centre_x > width * 2 / 3;
    const bool top = centre_y < height / 3, bottom = centre_y > height * 2 / 3;
    if ((!left && !right) || (!top && !bottom)) return {};  // central messages stay centred
    const float margin_x = std::max(2.0f, width * float(std::min(inset_x, 25u)) / 100);
    const float margin_y = std::max(2.0f, height * float(std::min(inset_y, 25u)) / 100);
    const auto screen_x = [&](float x) { return width * 0.5f + (x - width * 0.5f) * squeeze; };
    return {left ? margin_x - screen_x(group[0]) : width - margin_x - screen_x(group[1]),
            top ? margin_y - group[2] : height - margin_y - group[3]};
}

}  // namespace qilin::host::hud
