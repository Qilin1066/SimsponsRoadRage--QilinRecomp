// Lift conventions for the exact PAL Hit & Run XBE in game_builds.hpp.
#pragma once

#include "game.hpp"

namespace qilin::hit_and_run {

// XPP dispatch setup and DirectSound static pointer initializers.
inline const std::vector<uint32_t> kStartupRoots = {0x26ACAD, 0x24FAC7, 0x24FAD2, 0x251AC8, 0x251AD3};

inline const std::vector<game::Replaced> kNative = {
    {0x126B7A, "XAPI startup adjusts original Xbox kernel instructions and the GDT"},
    {0x12A8B0, "changes the original Xbox GDT and reloads CS"},
    {0x1FB870, "probes the original CPU's MMX support and caches the result"},
    {0x1FED7D, "opens a debugger prompt with the Xbox debugger interrupt"},
    {0x20B17E, "OutputDebugStringA uses the Xbox debugger interrupt"},
};

inline Conventions conventions() {
    Conventions c;
    constexpr uint8_t ZF = 8;
    // The x87 argument readers return non-finite status in ZF. The
    // enclosing CRT functions call shared bodies which consume it.
    c.flags_out = {{0x20140D, ZF}, {0x201450, ZF}};
    c.flags_in = {{0x1FC8D9, ZF}, {0x1FD305, ZF}};
    c.stack_glue = {
        // The compiler split these epilogues from the routines whose frames they close.
        0x0D8000, 0x0D8008,
        0x028F4F, 0x02C42E, 0x02E0C0, 0x02E44F, 0x02E6BE, 0x044CDF, 0x04542A,
        0x075139, 0x076AEA, 0x0AAD9F, 0x0AB05A, 0x0B19A8, 0x0BD0FC, 0x0C413F,
        0x0C52C0, 0x0E319F, 0x0F198D,
        // Exception-frame transfer, unwind and prologue helpers, including
        // the shared NLG notify and signal-handler continuations.
        0x1FBB0A, 0x1FBF98, 0x1FD96F, 0x1FF378, 0x2094B9,
        // strchr's shared epilogue and the CRT's x87 state restoration exits.
        0x1FD060, 0x201466, 0x201473, 0x2014B1, 0x206AEC,
    };
    // On range errors this helper reaches the block which drops its return address.
    c.returns_past_caller = {0x206B3A};
    return c;
}

}  // namespace qilin::hit_and_run
