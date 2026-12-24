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
#include <cmath>
#include <cstdint>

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

}  // namespace qilin::host::car_steps
