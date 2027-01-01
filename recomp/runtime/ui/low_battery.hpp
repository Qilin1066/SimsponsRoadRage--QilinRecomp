// A controller's battery that is nearly empty, said once: again only after it
// was charged, or had more, in between.
#pragma once

#include <cstdint>
#include <set>

namespace qilin::ui {

class LowBattery {
public:
    static constexpr int kLow = 15, kEnough = 25;  // percent
    // What a controller says of its battery (percent below 0: it doesn't know). True: to be said now.
    bool now(uint32_t id, int percent, bool on_battery) {
        if (!on_battery || percent > kEnough) return said_.erase(id), false;
        return percent >= 0 && percent <= kLow && said_.insert(id).second;
    }

private:
    std::set<uint32_t> said_;
};

}  // namespace qilin::ui
