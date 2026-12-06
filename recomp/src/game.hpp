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
    0x1592B0,  // frees the bound and implicit display surfaces
    kD3dReleaseGuestResources, 0x15FDF0,  // final guest resource release and pending-report query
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
    // d3d: Direct3D 8 (XDK 4034) lifted around the native device
    // (recomp/runtime/host/d3d.cpp, docs/graphics.md): every state setter,
    // resource creation, description and lock the game reaches, the complex
    // render-state setters SetRenderStateNotInline calls through its table
    // (0x17459C), the device's set-up that create_device calls
    // (CDevice_InitializeFrameBuffers and the default state), and what
    // they call that isn't native. Memory only: they keep D3D's state where
    // D3D keeps it and write GPU methods into the push-buffer sink.
    0x158F00, 0x158FC0, 0x159020, 0x159110, 0x1591F0, 0x1593D0, 0x159FB0, 0x159FE0,
    0x15A010, 0x15A040, 0x15A070, 0x15A0D0, 0x15A210, 0x15A250, 0x15A290, 0x15A2E0,
    0x15A350, 0x15A390, 0x15A3D0, 0x15A430, 0x15A4A0, 0x15A520, 0x15A5A0, 0x15A600,
    0x15A650, 0x15A6B0, 0x15A720, 0x15A770, 0x15A890, 0x15A900, 0x15A940, 0x15A980,
    0x15AA70, 0x15AAC0, 0x15ACA0, 0x15AD00, 0x15ADD0, 0x15AE70, 0x15AF00, 0x15AF70,
    0x15AFA0, 0x15B010, 0x15B080, 0x15B0A0, 0x15B0C0, 0x15B0E0, 0x15B140, 0x15B1A0,
    0x15B1C0, 0x15B260, 0x15B290, 0x15B2C0, 0x15B2F0, 0x15B320, 0x15B330, 0x15B440,
    0x15B470, 0x15B490, 0x15B4C0, 0x15B7B0, 0x15BC40, 0x15BF30, 0x15C090, 0x15C270,
    0x15C360, 0x15C4E0, 0x15C570, 0x15C790, 0x15C930, 0x15CDA0, 0x15CEE0, 0x15CF90,
    0x15D000, 0x15D1A0, 0x15D2A0, 0x15D3E0, 0x15D470, 0x15D4D0, 0x15D550, 0x15D690,
    0x15D780, 0x15D8E0, 0x15D980, 0x15D9D0, 0x15DA60, 0x15DA70, 0x15DB50, 0x15DB90,
    0x15DBD0, 0x15DC20, 0x15DCE0, 0x15E3F0, 0x15E410, 0x15E430, 0x15E490, 0x15E4C0,
    0x15E560, 0x15E570, 0x15E680, 0x15E6C0, 0x15E7E0, 0x15E850, 0x15E9A0,
    0x15EA60, 0x15EAD0, 0x15ED00, 0x15EDA0, 0x15EE40, 0x160760, 0x160860,
    0x160940, 0x1609B0, 0x1609F0, 0x160FA0, 0x160FB0, 0x160FC0, 0x161020, 0x161100,
    0x161110, 0x161160, 0x161190, 0x1611F0, 0x161200, 0x161210, 0x161220, 0x164850,
    0x164860, 0x164890, 0x1653B0, 0x165420, 0x1654E0, 0x167420, 0x167470,
};
// Entry points the runtime calls itself.
inline const std::vector<uint32_t> kStartupRoots = {
    kD3dReleaseGuestResources, 0x15FDF0,  // stock shutdown and its display report check
    // dsound: what runtime/host/dsound.cpp calls (the full table's lookup is
    // reached only through the pointer DirectSoundUseFullHRTF sets).
    0x17FBE4, 0x17E325, 0x1800CD, 0x17E3A4, 0x18183E,
    // d3d: what the native Direct3D_CreateDevice and D3DDevice_Reset call
    // (recomp/runtime/host/d3d.cpp): the GPU's initial state,
    // CDevice_InitializeFrameBuffers, the default state, SetVertexShader,
    // SetRenderTarget.
    0x159110, 0x1593D0, 0x1592B0, 0x1591F0, 0x15D780, 0x15B7B0,
    // d3d: the complex render-state setters, which D3D reaches only through
    // its table at 0x17459C (in its code section, which the closure doesn't
    // scan): SetRenderStateNotInline calls them for states 117-145.
    0x15A010, 0x15A720, 0x15A290, 0x15A600, 0x15A650, 0x15A6B0, 0x15A390, 0x15ADD0,
    0x15AE70, 0x15AF00, 0x15A350, 0x15A2E0, 0x15A3D0, 0x15A520, 0x15A5A0, 0x15A210,
    0x15B0E0, 0x15B140, 0x159FB0, 0x159FE0, 0x15A250, 0x15A430, 0x15A4A0, 0x15AF70,
    0x15AFA0, 0x15B010, 0x15B080, 0x15B0A0, 0x15B0C0,
};
// Functions inside lifted regions that belong to a replaced library and that
// only it calls: not lifted, and `qilin lift` fails if lifted code can reach one.
inline const std::vector<Replaced> kReplaced = {};
// Functions the runtime replaces natively: never lifted, each needs a
// registered replacement.
inline const std::vector<Replaced> kNative = {
    {0x166C30, "DrawRectPatch evaluates the SDK control grid and draws its tessellated mesh"},
    {0x1673E0, "DeletePatch removes the runtime's rectangular patch cache entry"},
    {0x137BD0, "OutputDebugStringA: int 0x2D, the kernel debugger's print service; the runtime prints the string"},
    {0x0D3F10, "Pure3D's debug break (int3; ret), its debug hooks' (0x1F8E5C: print 0xD3F00, break, enabled) after a failed check: the runtime stops, naming it"},
    // boot:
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
    // Native code before the cameras' SetFOV (0xD39D0, thiscall, ret 8; the
    // D3D work's finding, docs/graphics.md): its field of view and aspect
    // are widened there for pictures wider than 4:3 (host/aspect.cpp).
    // polish: and before XAPI's GetTickCount (0x960B2: the game's frame
    // clock, through its jump at 0x15310, and Bink's), which reads
    // KeTickCount: brought up to the millisecond first (host/sched.cpp).
    c.before_entry = {0xD39D0, 0x960B2};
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
    // What the runtime calls and the replaced libraries' functions lifted one
    // by one are functions however the code reaches them (some only through
    // a table in their library's code section). `qilin lift` stops if one
    // isn't a function's entry.
    c.entries = kStartupRoots;
    c.entries.insert(c.entries.end(), kLiftedLibraryFunctions.begin(), kLiftedLibraryFunctions.end());
    // Pointer tables into the unaligned library code (the C runtime's fmod).
    for (const Range& r : kLibraries) c.library_tables.emplace_back(r.lo, r.hi);
    return c;
}

}  // namespace qilin::game
