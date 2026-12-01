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
inline const std::vector<Range> kLiftedRegions = {};
// Regions where every function entry is aligned to kAlignment bytes (to be
// measured on the directly-called functions, never assumed).
inline const std::vector<Range> kAlignedRegions = {};
inline constexpr uint32_t kAlignment = 16;
// Library code (the C runtime, XAPI, pure-computation XDK libraries) lifted
// function by function: only what lifted code can reach.
inline const std::vector<Range> kLibraries = {};
// Single functions of natively replaced libraries that are lifted all the
// same (pure computation whose exact results matter).
inline const std::vector<uint32_t> kLiftedLibraryFunctions = {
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
inline const std::vector<Replaced> kNative = {};
// A library's own data section holding tables of its functions, and the
// range those point into ("" for none).
inline constexpr std::string_view kLibDataSection = "";
inline constexpr Range kLibDataPointers = {0, 0};

// Hand-written assembly that breaks the usual function contract (flags
// passed between routines, shared stack epilogues), reviewed one by one.
inline Conventions conventions() {
    // Hand-written assembly breaking the usual contract (flags passed between
    // routines, shared epilogues) and the native hooks (before_entry,
    // after_return): none recorded until this game's code is read.
    return {};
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
