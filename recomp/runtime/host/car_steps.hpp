// Road Rage's cars, knocked objects, traffic and particles: what their update
// applies once an update, however short, made to go by its length (game_hooks.cpp).
//
// The game's loop steps up to 16 ms and a millisecond more (18 at the
// console's rate), and the cars' physics divides that into updates of its own
// of at most about 8.5 ms (0x9EF30): two of 8 or 8.5, or three of 6. A frame
// shorter than the console's is an update by itself, or two: 8 ms at 120
// frames a second, 4 and 5 at 240. The traffic, on its rails, takes the
// frame's step whole.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace qilin::host::car_steps {

inline constexpr uint32_t kShortestConsoleStep = 15;  // ms: a frame this long is the console's own, and nothing is changed
inline constexpr float kConsoleUpdate = 0.008f;       // s: the console's usual update

// How many of the console's updates one of `update` seconds is.
inline float share(float update) { return update > 0.0f && update < kConsoleUpdate ? update / kConsoleUpdate : 1.0f; }

// What is multiplied by `factor` once an update: the factor for one of
// `update` seconds, so that as much is left after the same time.
inline float decay(float factor, float update) {
    const float s = share(update);
    return s == 1.0f ? factor : std::pow(factor, s);
}

// The speed of a traffic car close behind another: its update has just taken
// it from `before` to `after`, a share of it that goes by the distance, once a
// frame of `step` ms. What a frame this short leaves of it; as it is on the
// console's frames, and when it was stopped or turned back.
inline float following(float before, float after, uint32_t step) {
    if (step >= kShortestConsoleStep || !(before > 0.0f) || !(after > 0.0f) || after >= before) return after;
    return before * std::pow(after / before, float(step) / 16.0f);
}

// Something the game slows once a frame, whatever the frame's length: `before`
// and `after` are its value around that (a vector's largest part). What to
// multiply it by, so that a frame of `step` ms slowed it by its share of a console frame's;
// 1 on the console's frames, and for what wasn't slowed, or was stopped.
inline float slowed_too_much(float before, float after, uint32_t step) {
    if (step == 0 || step >= kShortestConsoleStep || before == 0.0f) return 1.0f;
    const float left = after / before;
    return left > 0.0f && left < 1.0f ? std::pow(left, float(step) / 16.0f) / left : 1.0f;
}

// The ground under a knocked object is a plane, and the box that decides
// whether the two are tested against each other has no height: once all of the
// object is below the plane it is never tested again, and falls out of the
// world (0xA4580). Half the height the box is given here, in the game's metres:
// more than an object sinks between two tests, which have no limit of depth
// themselves, and less than a storey.
inline constexpr float kGroundDepth = 3.0f;
inline float ground_depth(float half_height) { return half_height < kGroundDepth ? kGroundDepth : half_height; }

// The physics turns a body by its spin times the update, and leaves out a turn
// whose squared length is 1e-7 or less (0x1A7F0, 0xA61E0). In the console's
// 8 ms that is a spin of 0.04 rad/s; in 4 ms it was one of 0.08, and what
// turned slower than that stood still. The turn (cosine of its half, then the
// axis by the sine) that an update of `update` seconds should have made of
// `turn`, which the game left out; none if the console would leave it out too.
inline constexpr float kLeastTurn = 3.1622776e-4f;  // rad
inline std::optional<std::array<float, 4>> small_turn(const std::array<float, 3>& turn, float update) {
    const float s = share(update), angle = std::hypot(turn[0], turn[1], turn[2]);
    if (s == 1.0f || !(angle > kLeastTurn * s)) return std::nullopt;
    const float sine = std::sin(angle * 0.5f) / angle;
    return std::array<float, 4>{std::cos(angle * 0.5f), turn[0] * sine, turn[1] * sine, turn[2] * sine};
}

// Whether something noted once an update, for a mean over the last ten, moves
// on to its next place: about every 8 ms, on the nearest update. `since` is
// its own, 0 to begin with.
inline bool sample_due(float& since, float update) {
    if (share(update) == 1.0f) return true;
    since += update;
    if (since < kConsoleUpdate - update * 0.5f) return false;
    since -= kConsoleUpdate;
    return true;
}

// Something eased once a frame, which keeps `kept` of what it was and takes
// the rest from `wanted`: what to put for `was` before a frame of `step` ms
// does so, for that frame to do its share only.
inline float eased_from(float was, float wanted, float kept, uint32_t step) {
    if (step == 0 || step >= kShortestConsoleStep) return was;
    return wanted + (was - wanted) * (std::pow(kept, float(step) / 16.0f) / kept);
}

// Whether a skidding wheel's mark may get its next piece in this frame of
// `step` ms, at the game's time `now`: its last was at `last`. The console's
// frames always may; shorter ones about every 16 ms, on the nearest frame.
inline bool mark_due(uint32_t now, uint32_t last, uint32_t step) {
    return step >= kShortestConsoleStep || now - last + step / 2 >= 16;
}

// The driver's bobbing is drawn by how far the car went since the frame
// before. After a frame of `ms`, how many times that way is missing from what
// one of the console's frames would have been; none after one as long.
inline float way_missing(uint32_t ms) { return ms == 0 || ms >= kShortestConsoleStep ? 0.0f : 1001.0f / 60.0f / float(ms) - 1.0f; }

// How many particles an emitter has due (its rate by the frame's `step` ms)
// goes to a sum; once that is past 1 the game emits it rounded and drops the
// rest, so how many come in a second goes by the frame: of 105 a second, 120
// at the console's rate, 80 at 240. Shorter frames keep the console's rule by
// its own frames: one that enters the next of them, at the game's time `now`,
// has the whole of a console frame's due, and the ones between have none.
inline float particles_due(float due, uint32_t now, uint32_t step) {
    if (step == 0 || step >= kShortestConsoleStep) return due;
    const auto frame = [](uint32_t ms) { return uint64_t(ms) * 60 / 1001; };
    return frame(now) == frame(now - step) ? 0.0f : due * (1001.0f / 60.0f / float(step));
}

// The chase camera follows the car by springs (0x48DB0): one step of `t` (its
// pace by the update's length) takes `at` along the cubic that starts there
// with `speed` and would rest at the target after a whole one.
struct Spring {
    double at = 0.0, speed = 0.0;
};
inline Spring spring_step(Spring s, double target, double t) {
    const double off = s.at - target, bend = -3.0 * off - 2.0 * s.speed, twist = 2.0 * off + s.speed;
    return {s.at + t * (s.speed + t * (bend + t * twist)), s.speed + t * (2.0 * bend + t * 3.0 * twist)};
}

// The same, in an update of `update` seconds, for the camera to be where the
// console's updates would have it: shorter steps left it further behind a
// moving car (0.27 m of some 8 at 80 m/s and 240 frames a second). The step is
// the console's own to the power of the update's share, and its way behind a
// target that moves evenly (`way` since the last update) is the console's too.
// None on the console's updates, and for a step too long to have such a power.
inline std::optional<Spring> spring_share(Spring s, double target, double way, double t, float update) {
    const double part = share(update);
    if (part == 1.0 || !(t > 0.0)) return std::nullopt;
    const double full = t / part;
    // The console's step, about the target: {a, b; c, d}.
    const Spring by_at = spring_step({1.0, 0.0}, 0.0, full), by_speed = spring_step({0.0, 1.0}, 0.0, full);
    const double a = by_at.at, b = by_speed.at, c = by_at.speed, d = by_speed.speed;
    const double middle = (a + d) / 2.0, size = a * d - b * c, turn2 = size - middle * middle;
    if (!(size > 0.0) || !(turn2 > 0.0)) return std::nullopt;
    const double turn = std::sqrt(turn2), angle = part * std::atan2(turn, middle), left = std::pow(size, part / 2.0);
    const double even = left * std::cos(angle), odd = left * std::sin(angle) / turn;
    const auto shared = [&](Spring v) {
        return Spring{even * v.at + odd * ((a - middle) * v.at + b * v.speed), even * v.speed + odd * (c * v.at + (d - middle) * v.speed)};
    };
    // Where the console's steps keep it behind a target going `way / part` a
    // step: s = M(s - way), so s = -(1 - M)^-1 M way.
    const double whole = way / part, det = (1.0 - a) * (1.0 - d) - b * c;
    const Spring behind{-((1.0 - d) * a + b * c) * whole / det, -(c * a + (1.0 - a) * c) * whole / det};
    const Spring moved = shared({s.at - (target - way) - behind.at, s.speed - behind.speed});
    return Spring{target + behind.at + moved.at, behind.speed + moved.speed};
}

}  // namespace qilin::host::car_steps
