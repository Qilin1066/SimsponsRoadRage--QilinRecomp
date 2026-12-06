#pragma once

#include <array>
#include <cstdint>

namespace qilin::host {

struct TexcoordRoutes {
    static constexpr uint8_t absent = 0xFF;
    std::array<uint8_t, 4> source{absent, absent, absent, absent};
    uint8_t invalid_stage = 4;

    static TexcoordRoutes make(uint32_t count, const std::array<uint32_t, 4>& selected) {
        TexcoordRoutes routes;
        for (uint8_t stage = 0; stage < 4; ++stage) {
            if (selected[stage] < count && selected[stage] < 4) routes.source[stage] = uint8_t(selected[stage]);
            else if (stage < count) {
                routes.invalid_stage = stage;
                break;
            }
        }
        return routes;
    }
    uint32_t key_delta() const {
        uint32_t key = 0;
        for (uint32_t stage = 0; stage < 4; ++stage)
            if (source[stage] != absent) key |= (uint32_t(source[stage]) ^ stage) << (2 * stage);
        return key;
    }
    uint32_t width(uint32_t fvf, uint32_t stage) const {
        if (source[stage] == absent) return 0;
        constexpr uint32_t sizes[4] = {2, 3, 4, 1};
        return sizes[(fvf >> (16 + 2 * source[stage])) & 3];
    }
};

}  // namespace qilin::host
