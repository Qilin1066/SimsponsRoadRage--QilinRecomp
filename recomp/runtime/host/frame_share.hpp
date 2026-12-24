#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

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

// The same for one thing done again on every frame while a button is held: the
// first at once, and those after it no closer together than the console's.
class FrameApart {
public:
    bool due(double now) {
        const double since = now - last_;
        if (since < kFrame - 0.002) return false;
        last_ = since < 2 * kFrame ? last_ + kFrame : now;
        return true;
    }

private:
    static constexpr double kFrame = 1.0 / 60.0;
    double last_ = -1.0;
};

// What the game works out anew each frame, told no more often than the
// console could: the last answer stands until a frame that is due (above).
// One not asked for lately is told at once.
class HeldAnswer {
public:
    float told(float answer, bool due, double now) {
        if (due || now - asked_ > kLately) answer_ = answer;
        asked_ = now;
        return answer_;
    }

private:
    static constexpr double kLately = 0.05;
    double asked_ = -1.0;
    float answer_ = 0.0f;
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

// Whether the way gone since it was last counted, at most `least` and so for
// the game a standstill, is left to count with the next frame's: it is more
// than a thing the console took for still goes in `part` of a frame.
inline bool way_kept(float way, float least, float part) { return part < 1.0f && std::abs(way) <= least && std::abs(way) > least * part; }

// The rotation (cosine, then the axis by the sine, of half the angle) of a turn
// by `by` radians in a frame that a game leaves out as nothing, being at most
// `least`, when it is more than `part` of a frame may leave out.
inline std::optional<std::array<float, 4>> small_turn(const std::array<float, 3>& by, float least, float part) {
    const float angle = std::hypot(by[0], by[1], by[2]);
    if (part >= 1.0f || angle <= least * part) return std::nullopt;
    const float side = std::sin(angle / 2) / angle;
    return std::array{std::cos(angle / 2), by[0] * side, by[1] * side, by[2] * side};
}

// `exact` milliseconds as the whole number a game truncates them to, with
// what it lost on the frames before (`rest`, kept from call to call): 0.6 of
// one a frame adds up to 60 in a hundred frames, not to nothing.
inline float whole_ms(float exact, float& rest) {
    const float sum = exact + rest, whole = std::floor(sum);
    rest = sum - whole;
    return whole;
}

// What the game moves at most a step towards its end each frame, just moved
// from `before` to `after`: where `part` of a frame leaves it. What is nearer
// than that is there, as in the game.
inline float stepped(float before, float after, float step, float part) {
    if (part >= 1.0f) return after;
    return std::clamp(after, before - step * part, before + step * part);
}

// A jump is taken in steps of a frame: the pull of `gravity` is added to the
// rise first, then the step gone at it, so each loses half a step's pull that
// a smooth arc wouldn't. What a step of `seconds` needs besides to lose what
// one of the console's does.
inline float jump_step(float gravity, float seconds) { return seconds > 0.0f && seconds < 0.015f ? gravity * (1.0f / 60.0f - seconds) / 2.0f : 0.0f; }

}  // namespace qilin::host
