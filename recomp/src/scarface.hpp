#pragma once

#include "game.hpp"

namespace qilin::scarface {

// CRT initializer table entries and the XGraphics cleanup they register.
inline const std::vector<uint32_t> kStartupRoots = {
    0x396B4D,
    0x34FF48, 0x34FF54, 0x34FF60, 0x34FF6C, 0x34FF90, 0x34FFB4,
    0x3476F1, 0x34755B, 0x3475B2,
    0x36012B, 0x360136, 0x361A95, 0x361AA0,
};

// The analysis profile keeps Xbox-specific services as explicit runtime
// dependencies. Lifted callers stop with an unresolved call until bound.
inline const std::vector<game::Replaced> kNative = {
    {0x235B8C, "XAPI startup probes the original Xbox kernel before process initialization"},
    {0x23918C, "Xbox segment descriptor update"},
    {0x309380, "Xbox debugger output interrupt"},
    {0x310070, "MMX capability probe and codec-mode selection"},
};

inline Conventions conventions() {
    Conventions c;
    constexpr uint8_t ZF = 8;
    // The x87 argument readers return a non-finite operand in ZF.
    c.flags_out = {{0x2FFAF5, ZF}, {0x2FFB38, ZF}};
    c.flags_in = {{0x2FC15D, ZF}, {0x2FD4ED, ZF}};
    c.stack_glue = {
        0x2009A,   // shared epilogue of the block decoder
        0x2990B8,  // shared epilogue after a debug check
        0x2FB918,  // exception notification body shared by two entry points
        0x2FC290,  // strchr's shared exit
        0x2FDC3F,  // structured exception epilogue
        0x2FFB4E,  // x87 control-word restoration and stack cleanup
        0x2FFB5B,
        0x2FFB99,
        0x305FD0,  // x87 range-error exit discards the helper return address
        0x306DA4,  // shared exception helper tail
        0x310241,  // finally-block trampoline
        0x3105EC,  // structured exception prologue
    };
    c.returns_past_caller = {0x30601E};
    return c;
}

}  // namespace qilin::scarface
