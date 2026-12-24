#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qilin::host {

// Which of the frames shown stand for one of the console's: for work the game
// does once a frame drawn whatever its length, as many times a second at any
// frame rate as the console did. All that asks in one frame is told the same.
class FrameShare {
public:
    // `now` in seconds, on a clock that doesn't go back.
    bool due(uint64_t frame, double now) {
        if (started_ && frame == frame_) return due_;
        owed_ = started_ ? std::min(owed_ + (now - last_), 2 * kFrame) : kFrame;
        started_ = true, frame_ = frame, last_ = now;
        // A frame a little early is still this one's: at 60 a second every frame is due.
        due_ = owed_ >= kFrame - 0.002;
        if (due_) owed_ = std::max(owed_ - kFrame, -0.002);
        return due_;
    }

private:
    static constexpr double kFrame = 1.0 / 60.0;
    uint64_t frame_ = 0;
    double last_ = 0, owed_ = 0;
    bool started_ = false, due_ = true;
};

// How much of one of the console's frames one of `ms` milliseconds is, for
// what the game adds or takes once a frame. A frame of 15 ms and up is the
// console's own (its clock counts whole milliseconds), and nothing changes.
inline float frame_part(uint32_t ms) { return ms >= 15 ? 1.0f : float(ms) * 60.0f / 1000.0f; }

// What goes `share` of the way to its end once a frame: the share for `part` of a frame.
inline float eased(float share, float part) {
    if (part >= 1.0f || !(share > 0.0f)) return share;
    return share >= 1.0f ? 1.0f : 1.0f - std::pow(1.0f - share, part);
}

// A fade the game has just moved from `before` to `after`, by `step` and
// between 0 and 1: where `part` of a frame leaves it.
inline float faded(float before, float after, float step, float part) {
    if (part >= 1.0f || after == before) return after;
    return std::clamp(after > before ? before + step * part : before - step * part, 0.0f, 1.0f);
}

// A jump is taken in steps of a frame: the pull of `gravity` is added to the
// rise first, then the step gone at it, so each loses half a step's pull that
// a smooth arc wouldn't. What a step of `seconds` needs besides to lose what
// one of the console's does.
inline float jump_step(float gravity, float seconds) { return seconds > 0.0f && seconds < 0.015f ? gravity * (1.0f / 60.0f - seconds) / 2.0f : 0.0f; }

}  // namespace qilin::host
