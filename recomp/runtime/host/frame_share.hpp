#pragma once

#include <algorithm>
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

}  // namespace qilin::host
