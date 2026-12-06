// Lift conventions for the exact USA Crash Tag Team Racing XBE.
#pragma once

#include "crash_tag_team_racing_build.hpp"
#include "game.hpp"

namespace qilin::crash_tag_team_racing {

// CRT initializer table entries and the XGraphics cleanup they register.
inline const std::vector<uint32_t> kStartupRoots = {
    0x1FAFCA, 0x2B30ED,
    0x272AA4, 0x272AB0, 0x272ABC, 0x272AC8, 0x272AEC, 0x272B10,
    0x26A21F, 0x26A0B7, 0x26A0E0,
    0x282BBC, 0x282BC7, 0x284CC3, 0x284CCE,
};

inline const std::vector<game::Replaced> kNative = {
    {kOutputDebugString, "OutputDebugStringA uses the Xbox debugger interrupt"},
    {kBinkMmxProbe, "Bink probes the Xbox's MMX capability and caches its choice"},
    {kPatchKernelCode, "XAPI startup uses the host's flat guest layout"},
    {kChangeKernelDescriptor, "unsupported Xbox kernel descriptor change"},
};

inline const std::vector<game::Replaced> kReplaced = {
    {0x1EE650, "unreachable debug-break continuation discovered as an independent function"},
};

inline Conventions conventions() {
    Conventions c;
    constexpr uint8_t ZF = 8;
    // The CRT's x87 load helpers return whether the operand is non-finite.
    c.flags_out = {{0x1FA555, ZF}, {0x1FA598, ZF}};
    c.flags_in = {{0x1F6C39, ZF}, {0x1F7DC9, ZF}};
    c.stack_glue = {
        // The game tail-jumps to shared exits that pop the caller's saved registers.
        0x141D2, 0x10FF1D,
        // CRT string exit, exception frames, and a shared non-local exit.
        0x1F7660, 0x1F7FA3, 0x1F824C, 0x1F9335, 0x2035A5, 0x2129E4,
        // CRT's x87 control-word restoring exits and range error path.
        0x1FA5AE, 0x1FA5BB, 0x1FA5F9, 0x20317C,
    };
    c.returns_past_caller = {0x2031CA};
    return c;
}

}  // namespace qilin::crash_tag_team_racing
