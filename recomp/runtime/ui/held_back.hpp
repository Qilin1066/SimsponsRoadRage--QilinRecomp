// What holds the frame rate back, for the frame rate counter (F3): said in
// words, so a player knows whether a lower resolution would help. Judged on a
// second at a time.
#pragma once

#include <cstdint>
#include <string>

namespace qilin::ui {

enum class HeldBack : uint8_t { Nothing, Card, Processor };

struct FramesSeen {
    uint32_t frames = 0;
    double ms = 0;       // how long they took together
    double card_ms = 0;  // of it: waiting for the graphics card to finish a frame, or to give a picture back
    double idle_ms = 0;  // of it: the game waiting for its frame's time
};

// `target`: the frames a second asked for, 0 for as many as there can be. One
// frame in twenty missed is nothing yet; and a rate the game itself keeps
// lower (neither waited for) isn't put on the computer.
constexpr HeldBack held_back(const FramesSeen& s, double target) {
    if (s.frames < 2 || s.ms <= 0) return HeldBack::Nothing;
    if (target > 0 && double(s.frames) * 1000.0 >= 0.95 * target * s.ms) return HeldBack::Nothing;
    if (s.card_ms >= 0.15 * s.ms) return HeldBack::Card;
    return s.idle_ms <= 0.15 * s.ms ? HeldBack::Processor : HeldBack::Nothing;
}

constexpr const char* held_back_text(HeldBack h) {
    return h == HeldBack::Card        ? "The graphics card is the limit: a lower render resolution helps"
           : h == HeldBack::Processor ? "The processor is the limit: a lower resolution won't help"
                                      : "";
}

// What the 3D picture is drawn at, in the game's 640x480; `lowered`: fewer lines than the window asked for (ResolutionEase).
inline std::string drawn_text(uint32_t x, uint32_t y, bool lowered) {
    if (lowered) return "lowered by itself to " + std::to_string(640 * x) + "x" + std::to_string(480 * y);
    return "drawn at " + std::to_string(640 * x) + "x" + std::to_string(480 * y);
}

// Frame by frame, the answer of the last whole second.
class HeldBackWatch {
public:
    void frame(double ms, double card_ms, double idle_ms, double target) {
        ++now_.frames, now_.ms += ms, now_.card_ms += card_ms, now_.idle_ms += idle_ms;
        if (now_.ms < 1000) return;
        answer_ = held_back(now_, target);
        now_ = {};
    }
    void restart() { now_ = {}, answer_ = HeldBack::Nothing; }
    HeldBack answer() const { return answer_; }

private:
    FramesSeen now_;
    HeldBack answer_ = HeldBack::Nothing;
};

// The automatic render resolution on a graphics card that can't keep up: one
// step lower after three seconds in a row under the frame rate asked for (60 at
// most: a faster display alone costs no resolution) with the card the limit.
// Three seconds later it must have helped by 7% at least, or that step is taken
// back and it's left alone: something else was the limit. It doesn't go up by
// itself, so the picture doesn't change to and fro.
class ResolutionEase {
public:
    // A frame of play; `lines`: the resolution in use, 1 and up. True: steps() is another now.
    bool frame(double ms, double card_ms, double idle_ms, double target, uint32_t lines) {
        ++second_.frames, second_.ms += ms, second_.card_ms += card_ms, second_.idle_ms += idle_ms;
        if (second_.ms < 1000) return false;
        const double took = second_.ms / second_.frames;
        const bool card = held_back(second_, target > 0 && target < 60 ? target : 60) == HeldBack::Card;
        second_ = {};
        if (left_alone_) return false;
        if (settling_) return --settling_, false;
        sum_ += took, ++seconds_;
        if (before_ > 0) {  // what the last step brought
            if (seconds_ < 3) return false;
            const bool helped = sum_ / 3 <= before_ * 0.93;
            before_ = sum_ = 0, seconds_ = 0;
            if (helped) return false;
            left_alone_ = true, --steps_;
            return true;
        }
        if (!card || lines <= 1) return sum_ = 0, seconds_ = 0, false;
        if (seconds_ < 3) return false;
        before_ = sum_ / 3, sum_ = 0, seconds_ = 0, settling_ = 1, ++steps_;
        return true;
    }
    void interrupted() { second_ = {}, sum_ = 0, seconds_ = 0; }  // loading, a menu: the seconds begin again
    void restart() { *this = {}; }                                // another window or setting
    uint32_t steps() const { return steps_; }

private:
    FramesSeen second_;
    double sum_ = 0, before_ = 0;
    uint32_t seconds_ = 0, settling_ = 0, steps_ = 0;
    bool left_alone_ = false;
};

}  // namespace qilin::ui
