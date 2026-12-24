// Presses that began and ended between two of the game's looks at the
// controller, which saw none of them (a tap on a computer that draws few
// frames, or during a long one). No devices: tested alone.
#pragma once

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace qilin::platform {

// Each such press counts as held at the next look. Not where the look before
// had the button down (that press goes on, or bounced), nor from 50 looks a
// second on, nor after a long time without one (the game wasn't looking: it
// loads, or the menu is up).
template <size_t N>
class QuickPresses {
public:
    static constexpr uint64_t kSlowLook = 20, kAway = 600;  // ms
    using Bits = std::bitset<N>;
    void press(size_t bit) {
        if (bit < N) pressed_.set(bit);
    }
    // At a look: what counts as held beside `held`, the buttons down now.
    Bits look(const Bits& held, uint64_t now) {
        const uint64_t apart = now - std::min(looked_at_, now);
        const Bits more = looked_at_ && apart >= kSlowLook && apart <= kAway ? pressed_ & ~seen_ & ~held : Bits{};
        seen_ = held | more;
        pressed_.reset();
        looked_at_ = std::max<uint64_t>(now, 1);
        return more;
    }
    void drop() { pressed_.reset(); }

private:
    Bits pressed_, seen_;
    uint64_t looked_at_ = 0;
};

}  // namespace qilin::platform
