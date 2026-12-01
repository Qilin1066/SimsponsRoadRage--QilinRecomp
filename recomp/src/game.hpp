// The one build of the game this port supports, and everything the analysis
// has established about it: the single place game-specific addresses live.
//
// Every table is EMPTY until the first analysis of the owner's copy
// (docs/xbe-analysis.md, docs/roadmap-and-design-targets.md step 1). Nothing
// here is guessed and nothing is carried over from another game: with a
// table empty, the tools fall back to what the XBE itself says (the whole of
// .text is one lifted region, no function alignment is assumed) and report
// honestly, so `qilin coverage` fails until the code is accounted for.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "build.hpp"
#include "cfg.hpp"
#include "lifter.hpp"
#include "regions.hpp"
#include "xbe.hpp"

namespace qilin::game {

struct Range {
    uint32_t lo, hi;
};
struct Replaced {
    uint32_t addr;
    std::string_view why;
};

// Regions lifted whole. Empty: the whole of .text.
inline const std::vector<Range> kLiftedRegions = {{0x11000, 0x95AD0}, {0x9C200, 0x128740}, {0x137E30, 0x1471A0}, {0x147280, 0x14C760}, {0x14C760, 0x158EF0}};
// Regions where every function entry is aligned to kAlignment bytes (to be
// measured on the directly-called functions, never assumed).
inline const std::vector<Range> kAlignedRegions = {{0x11000, 0x95AD0}, {0x9C200, 0x128740}, {0x137E30, 0x1471A0}, {0x14C760, 0x158EF0}};
inline constexpr uint32_t kAlignment = 16;
// Library code (the C runtime, XAPI, pure-computation XDK libraries) lifted
// function by function: only what lifted code can reach.
inline const std::vector<Range> kLibraries = {
    {0x95AD0, 0x9C200},    // XAPI
    {0x128740, 0x137E30},  // the C runtime (and OutputDebugStringA)
    {0x1471A0, 0x147280},  // three more of the C runtime's string functions
    {0x196640, 0x1AEF2C},  // RAD's Bink video: the BINK section and its blitters (BINK32 ... BINK32M)
    {0x1AEF40, 0x1B0160},  // the XGRPH section: XGraphics
};
// Single functions of natively replaced libraries that are lifted all the
// same (pure computation whose exact results matter).
inline const std::vector<uint32_t> kLiftedLibraryFunctions = {
    // bringup: static initializers of the replaced libraries, in the C
    // runtime's initializer table (0x1EECF0-0x1F0710), which _cinit calls
    // (0x9BE2B). Plain copies into their library's data; lifted so start-up
    // runs them as the console does.
    0x15C980,  // D3D: 16 bytes from 0x1747EC into 0x1F5F94
    0x1B142B,  // XPP: IoInvalidDeviceRequest into the memory-unit driver's dispatch table (0x1B01C4 on)
    // dsound: DirectSound 3936's pure computation, run over the 3D blocks
    // runtime/host/dsound.cpp keeps in the library's layout: no APU
    // registers. The voice client's 3D calculator (CMcpxVoiceClient, 0x17FBE4)
    // and its parts, their helpers, the I3DL2 source's levels, the
    // head-related filter lookup and the full table's (installed by
    // DirectSoundUseFullHRTF, called through 0x1965F4), the Doppler pitch,
    // XAudioCalculatePitch, and the x87 state save around them (which calls
    // the kernel only on a thread with a float state, fs:[0x58]).
    0x17FBE4,                                                              // the calculator (this, dirty flags)
    0x17E863, 0x17E8BA, 0x17EAAC, 0x17EB43, 0x17EBE6, 0x17EC99, 0x17EE33, 0x17EEDB,  // its parts, by flag
    0x17E250, 0x17E229, 0x17E1C3, 0x17E1D9,                                // their helpers
    0x1806B2, 0x18053B, 0x1800B7, 0x180075,                                // the I3DL2 source
    0x17E325, 0x1800CD,                                                    // head-related filter lookup, the full table's
    0x17E3A4, 0x1817D4, 0x18183E,                                          // Doppler pitch, 4096 log2, XAudioCalculatePitch
    0x17E2C1, 0x17E2E6,                                                    // x87 state save and restore
};
// Entry points the runtime calls itself.
inline const std::vector<uint32_t> kStartupRoots = {
    // dsound: what runtime/host/dsound.cpp calls (the full table's lookup is
    // reached only through the pointer DirectSoundUseFullHRTF sets).
    0x17FBE4, 0x17E325, 0x1800CD, 0x17E3A4, 0x18183E,
};
// Functions inside lifted regions that belong to a replaced library and that
// only it calls: not lifted, and `qilin lift` fails if lifted code can reach one.
inline const std::vector<Replaced> kReplaced = {};
// Functions the runtime replaces natively: never lifted, each needs a
// registered replacement.
inline const std::vector<Replaced> kNative = {
    {0x137BD0, "OutputDebugStringA: int 0x2D, the kernel debugger's print service; the runtime prints the string"},
    {0x0D3F10, "Pure3D's debug break (int3; ret), its debug hooks' (0x1F8E5C: print 0xD3F00, break, enabled) after a failed check: the runtime stops, naming it"},
    {0x1A5210, "Bink's MMX probe (pushfd/popfd on the ID flag, then cpuid; push ds/es around it): the runtime answers as the Xbox's Pentium III, which has MMX"},
};
// A library's own data section holding tables of its functions, and the
// range those point into ("" for none).
inline constexpr std::string_view kLibDataSection = "BINKDATA";  // Bink's blitter tables
inline constexpr Range kLibDataPointers = {0x196640, 0x1AEF2C};

// Hand-written assembly that breaks the usual function contract (flags
// passed between routines, shared stack epilogues), reviewed one by one.
inline Conventions conventions() {
    // The C runtime here (XDK 4034's LIBC) has the hand-written assembly of
    // the sister games' at other addresses; each was read before it was
    // listed (docs/code-analysis.md).
    constexpr uint8_t ZF = 8;
    Conventions c;
    // x87 maths: a helper loads the operand and returns ZF (it is infinite or
    // a NaN); the routine called next branches on that ZF.
    c.flags_out = {{0x12F64D, ZF}, {0x12F690, ZF}};
    c.flags_in = {{0x12A04D, ZF}, {0x12ACC9, ZF}};
    c.stack_glue = {
        0x128CBE,  // pop eax; pop ecx; xchg [esp], eax; jmp eax (calls a __finally block)
        0x1290E0,  // _NLG_Notify's shared body, entered by a jump after its two pushes: pop ecx; pop ebx; ret 4
        0x12AA74,  // __SEH_prolog: builds the caller's frame
        0x12AAAD,  // __SEH_epilog: tears it down
        0x12BC60,  // strchr's shared exit: lea eax, [edx-1]; pop ebx; ret
        0x12BDE0,  // __EH_prolog: returns through a pushed address with the frame built
        0x12F6A6,  // x87 maths epilogues: pop the saved control word, return
        0x12F6B3,
        0x12F6F1,
        0x12F894,  // x87 maths: pop eax (drops its return address), returns to the caller's caller
    };
    // x87 maths: the range check before f2xm1 (0x12F8E2) jumps, out of
    // range, to the glue at 0x12F894, which drops its return address and runs
    // the maths' shared error path in its caller's frame, returning to that
    // caller's caller.
    c.returns_past_caller = {0x12F8E2};

    // Native code after these (host/game_hooks.cpp; bringup's request): the
    // game's settings reset (0x14C40, language 0 among them) and its settings
    // loaded from a save (0x15170): the settings menu's language goes in.
    c.after_return = {0x14C40, 0x15170};
    return c;
}

// The control-flow pass's settings: for the supported build, what the
// analysis established; for any other executable (--any-build, the tests'
// synthetic ones), only what its XBE says: the whole of .text one lifted
// region, nothing aligned.
inline CfgConfig cfg_config(const Xbe& xbe, bool supported) {
    CfgConfig c;
    const bool known = supported && !kTextRegions.empty();
    for (const XbeSection& s : xbe.sections)
        if (s.name == c.gap_section) {
            c.dataptr_lo = s.va;
            c.dataptr_hi = s.file_end();
            if (!known) c.text_regions = {{s.name, s.va, s.file_end(), true}};
        }
    if (!known) return c;
    c.text_regions = kTextRegions;
    for (const Range& r : kAlignedRegions) c.aligned_regions.emplace_back(r.lo, r.hi);
    c.alignment = kAlignment;
    c.lib_data_section = kLibDataSection;
    c.lib_dataptr_lo = kLibDataPointers.lo;
    c.lib_dataptr_hi = kLibDataPointers.hi;
    return c;
}

}  // namespace qilin::game
