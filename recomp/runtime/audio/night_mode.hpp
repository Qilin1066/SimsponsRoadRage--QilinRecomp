// Night mode: quiet sounds brought up and loud ones down, for playing low.
// (GBTGhoulies' NightMode, with its own way in and out.)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "audio_math.hpp"

namespace qilin::audio {

// Over -36 dB the level rises a third as fast as the game's, everything 12 dB
// up with it: -40 dB comes out at -28, -20 at about -19, full scale at -12.
// The level is the loudest channel's over 32 frames, falling back over about
// 400 ms so the gain doesn't follow a single wave, and one gain serves every
// channel, so sounds stay where they are. The sound waits 64 frames (1.3 ms):
// a bang after a quiet moment would otherwise be out, 12 dB up and past full
// scale, before its level was known.
class NightMode {
public:
    static constexpr uint32_t kHop = 32, kWait = 2 * kHop;
    static constexpr uint32_t kBlend = 480;  // frames from the plain sound to this one, and back: a switch without a step

    // Interleaved, in place. Off and blended out, the samples aren't touched.
    void process(float* io, uint32_t frames, uint32_t channels, bool on) {
        if (!on && !blend_) return;
        if (waiting_.size() != size_t(kWait) * channels) {
            *this = NightMode{};
            waiting_.assign(size_t(kWait) * channels, 0.0f);
            if (!on) return;
        }
        for (uint32_t i = 0; i < frames; ++i) {
            float* const frame = io + size_t(i) * channels;
            for (uint32_t c = 0; c < channels; ++c) peak_ = std::max(peak_, std::fabs(frame[c]));
            // What goes out came in two hops ago: the gain is on its way from
            // what that hop needed to what the one after it does.
            const float g = from_ + (to_ - from_) * (float(at_) / float(kHop));
            if (on ? blend_ < kBlend : blend_ > 0) on ? ++blend_ : --blend_;
            const float part = float(blend_) / float(kBlend);
            float* const waiting = &waiting_[size_t(wait_at_) * channels];
            for (uint32_t c = 0; c < channels; ++c) {
                const float plain = frame[c], night = std::exchange(waiting[c], plain) * g;
                frame[c] = blend_ == kBlend ? night : plain + (night - plain) * part;
            }
            wait_at_ = (wait_at_ + 1) % kWait;
            if (++at_ < kHop) continue;
            at_ = 0;
            next_hop();
        }
        if (!on && !blend_) *this = NightMode{};
    }

private:
    void next_hop() {
        constexpr float kFall = 0.99833472f;  // a hop's part of 400 ms: e^(-32 / (0.4 * 48000))
        constexpr double kThreshold = -36.0, kSlope = 1.0 / 3.0, kUp = 12.0;
        level_ = std::max(peak_, level_ * kFall);
        peak_ = 0;
        const double db = level_ > 1e-5f ? math::ylog2(6.020599913, double(level_)) : -100.0;
        const double over = std::max(0.0, db - kThreshold);
        const float next = float(math::exp2((kUp - (1.0 - kSlope) * over) / 6.020599913));
        from_ = std::exchange(first_, false) ? next : to_;
        to_ = next;
    }
    std::vector<float> waiting_;  // kWait frames, interleaved
    uint32_t wait_at_ = 0, at_ = 0, blend_ = 0;
    float peak_ = 0, level_ = 0;
    float from_ = 1, to_ = 1;  // the gain over this hop
    bool first_ = true;
};

}  // namespace qilin::audio
