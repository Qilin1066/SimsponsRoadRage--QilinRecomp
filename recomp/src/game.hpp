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

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "build.hpp"
#include "cfg.hpp"
#include "lifter.hpp"
#include "regions.hpp"
#include "shape.hpp"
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
    // After its holiday costume for today's date (0x14870): the settings
    // menu's choice instead.
    // Before and after a traffic car's speed goes by the car ahead of it
    // (0x343E0, thiscall): once an update too. And after a car's knocked
    // objects are slowed (0x2B020, thiscall, ret 4), once a frame. And after
    // a body's turn in one update is made a quaternion (0xA61E0, cdecl), which
    // leaves out the smallest.
    c.after_return = {0x14870, 0x14C40, 0x15170, 0xD3C10, 0xD3D10, 0xD3DD0, 0x343E0, 0x2B020, 0xA61E0};
    // Native code before the cameras' SetFOV (0xD39D0, thiscall, ret 8; the
    // D3D work's finding, docs/graphics.md): its field of view and aspect
    // are widened there for pictures wider than 4:3 (host/aspect.cpp).
    // polish: and before XAPI's GetTickCount (0x960B2: the game's frame
    // clock, through its jump at 0x15310, and Bink's), which reads
    // KeTickCount: brought up to the millisecond first (host/sched.cpp).
    // And before a wheel's suspension force (0x23930, thiscall, ret 4), which
    // the cars' update (0x20AA0) asks for each wheel between setting its
    // damping of the car's pitch and roll and using it: that damping is per
    // update, so above the console's rate it goes by the update's length
    // (host/game_hooks.cpp). For the same reason before a wheel's own update
    // (0x23B40, thiscall: its spring's return in the air) and the spin a
    // cheat gives the handbrake (0x208C0, thiscall, a float, ret 4), and
    // before a skidding wheel's mark gets its piece for the frame (0x6BFD0,
    // thiscall, ret 0x14). And before the driver's and the passenger's bobbing
    // (0x1DB40, 0x1DE10, thiscall, a float, ret 4), once a frame. And before a
    // particle emitter's new particles for the frame (0xD6AB0, thiscall),
    // and before a car's knocked objects are looked through (0x2BAD0, thiscall).
    // And before a knocked object's speed is noted for its coming to rest
    // (0x2AAB0, thiscall, a float, ret 4), once an update, and before the
    // arrow's aim is eased (0x363F0, thiscall, a place, ret 0xC), once a frame.
    // And before the ground is put under a knocked object (0x2B4E0, thiscall,
    // the object, ret 4), once a frame: what sinks below it is caught.
    // And before a camera's spring is stepped (0x48DB0, cdecl), for the chase
    // camera's once a cars' update.
    // And before a loaded save's signature is worked out (0x93A80, thiscall,
    // ret 4), to compare with the one in it: a save from an Xbox is taken.
    c.before_entry = {0xD39D0, 0x960B2, 0xD3C10, 0xD3D10, 0xD3DD0, 0x23930, 0x23B40, 0x208C0, 0x343E0, 0x6BFD0, 0x1DB40, 0x1DE10, 0xD6AB0, 0x2BAD0, 0x2AAB0, 0x363F0, 0x2B4E0, 0x48DB0, 0x93A80};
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

// ---- Other builds (build.hpp's descriptions): how the facts above are found
//
// Every address above that is code has an anchor (anchors.inc, made by
// `qilin anchors` from the pinned build): the XDK symbol XbSymbolDatabase
// names there, or a byte pattern that matches only there. Lifting the
// pinned build checks each finds exactly its address, and that what is
// derived from them is what is recorded here: .text's regions from the
// anchors at their boundaries (each region's first function: XAPI's
// CreateEventA, Radical's first, the C runtime's, PDDI's, the three string
// functions after it, the first funclet, the first static initializer), the
// libraries' ranges from their sections. Lifting an unchecked build finds
// and derives the same, and stops naming what it couldn't find and what the
// runtime still has only the pinned build's address of (kRuntimePinned).
// (Road Rage's only: the other games keep their own pinned facts.)

// The addresses the runtime hooks or calls by name (gen/build.cpp's
// kBuildAddresses, host::build_address), found through their anchors.
struct RuntimeAddress {
    std::string_view name;
    uint32_t pinned;
};
inline const std::vector<RuntimeAddress> kRuntimeAddresses = {
    {"Pure3D debug break", 0x0D3F10},   // game_native.cpp
    {"OutputDebugStringA", 0x137BD0},   // game_native.cpp
    {"Bink MMX probe", 0x1A5210},       // game_native.cpp
    {"XInitDevices jump", 0x1B0F7C},    // xinput.cpp: the library's jump to it, which the game calls
    {"holiday costume", 0x14870},       // game_hooks.cpp: after_return
    {"settings reset", 0x14C40},        // game_hooks.cpp: after_return
    {"settings loaded", 0x15170},       // game_hooks.cpp: after_return
    {"camera point visibility", 0xD3C10},
    {"camera bounds visibility", 0xD3D10},
    {"camera apply projection", 0xD3DD0},
    {"cameras SetFOV", 0xD39D0},        // game_hooks.cpp: before_entry
    {"GetTickCount", 0x960B2},          // game_hooks.cpp: before_entry, XAPI's, the game's frame clock
    {"wheel suspension", 0x23930},      // game_hooks.cpp: before_entry
    {"wheel update", 0x23B40},          // game_hooks.cpp: before_entry
    {"save signature", 0x93A80},        // game_hooks.cpp: before_entry
    {"cheat spin", 0x208C0},            // game_hooks.cpp: before_entry
    {"traffic follow", 0x343E0},        // game_hooks.cpp: before_entry, after_return
    {"skid mark", 0x6BFD0},             // game_hooks.cpp: before_entry
    {"driver bob", 0x1DB40},            // game_hooks.cpp: before_entry
    {"passenger bob", 0x1DE10},         // game_hooks.cpp: before_entry
    {"particle emission", 0xD6AB0},     // game_hooks.cpp: before_entry
    {"knocked objects", 0x2BAD0},       // game_hooks.cpp: before_entry
    {"knocked objects slowed", 0x2B020},  // game_hooks.cpp: after_return
    {"knocked object speed", 0x2AAB0},    // game_hooks.cpp: before_entry
    {"body turn", 0xA61E0},               // game_hooks.cpp: after_return
    {"arrow aim", 0x363F0},               // game_hooks.cpp: before_entry
    {"object ground", 0x2B4E0},           // game_hooks.cpp: before_entry
    {"camera spring", 0x48DB0},           // game_hooks.cpp: before_entry
    {"chase camera", 0x46560},            // game_hooks.cpp: whose springs they are
};

// XDK functions the symbol database doesn't name, identified by reading
// them: added to the build's symbol table after the scan's (the runtime
// replaces or calls them by name).
struct ExtraSymbol {
    uint32_t pinned;
    std::string_view library, name;
};
inline const std::vector<ExtraSymbol> kExtraSymbols = {
    {0x15B530, "D3D8", "D3DDevice_BlockUntilIdle"},  // a jump to D3D_KickOffAndWaitForIdle (0x15E310); the game calls it from 0x1382AE
};

// .text's region boundaries: the first function of each region after the
// game (.text's own start and end bound the first and last).
inline const std::vector<uint32_t> kRegionStarts = {0x95AD0, 0x9C200, 0x128740, 0x137E30, 0x1471A0, 0x147280, 0x14C760};

// The XDK the pinned build links: 1.0.4034, DirectSound 1.0.3936. What
// D3D's data layout and the derived offsets in the runtime (d3d.cpp) assume.
inline constexpr uint16_t xdk_build(std::string_view library) { return library == "DSOUND" ? 3936 : 4034; }

// Library ranges that are whole sections: [the first section's start, the
// end of the last section of that name prefix), or to the next section's
// start.
struct SectionRange {
    std::string_view first;   // the section's name, or a prefix with "*" ("BINK*")
    bool to_next = false;     // end at the next section's start, not the last's end
};
inline const std::vector<SectionRange> kSectionLibraries = {{"BINK*"}, {"XGRPH"}};

// What the runtime still knows only by the pinned build's address: game
// data, D3D's and DirectSound's internals it calls or reads. An unchecked
// build stops on these until each is found by shape and handed to the
// runtime as kRuntimeAddresses are.
struct PinnedOnly {
    std::string_view where;
    std::vector<uint32_t> addresses;
};
inline const std::vector<PinnedOnly> kRuntimePinned = {
    {"d3d.cpp (kRoadRageD3d): the device object, push-buffer sizes, the fixed-function shader, D3D's functions it calls, fog "
     "tables, pass-through programs, return addresses in the resource code, and the game's context word",
     {0x206944, 0x175A50, 0x1786B4, 0x1786BC, 0x1786B8, 0x176004, 0x178780, 0x159110, 0x1593D0, 0x1591F0, 0x15D780, 0x15B7B0, 0x17557C,
      0x1C1998, 0x1C1994, 0x1749D8, 0x174928, 0x174868, 0x1592B0, kD3dReleaseGuestResources, kD3dPrivateDataList, 0x15DA92,
      0x15ED16, 0x15EDBA}},
    {"dsound.cpp (kRoadRageLayout): the default mix bins, the HRTF tables, the 3D calculator and pitch", {0x183878, 0x1965F4, 0x1800CD, 0x18183E}},
    {"aspect.cpp: the cameras' SetFOV and vtables, and the cheats in force", {0xD39D0, 0x1C456C, 0x1C2534, 0x1C51E4, 0x207B8C}},
    {"game_hooks.cpp: the language index, the frame clock's globals, the update's step and the simulation", {0x2079EC, 0x21D220, 0x21D228, 0x217250, 0x206930, 0x207D90}},
};

// Every address with an anchor: the code addresses above and the runtime's.
inline std::vector<uint32_t> anchored_addresses() {
    std::vector<uint32_t> a = kRegionStarts;
    a.insert(a.end(), kLiftedLibraryFunctions.begin(), kLiftedLibraryFunctions.end());
    a.insert(a.end(), kStartupRoots.begin(), kStartupRoots.end());
    for (const Replaced& r : kNative) a.push_back(r.addr);
    for (const Replaced& r : kReplaced) a.push_back(r.addr);
    const Conventions c = conventions();
    for (auto [address, mask] : c.flags_in) a.push_back(address);
    for (auto [address, mask] : c.flags_out) a.push_back(address);
    a.insert(a.end(), c.stack_glue.begin(), c.stack_glue.end());
    a.insert(a.end(), c.returns_past_caller.begin(), c.returns_past_caller.end());
    a.insert(a.end(), c.after_return.begin(), c.after_return.end());
    a.insert(a.end(), c.before_entry.begin(), c.before_entry.end());
    for (const RuntimeAddress& r : kRuntimeAddresses) a.push_back(r.pinned);
    for (const ExtraSymbol& s : kExtraSymbols) a.push_back(s.pinned);
    std::ranges::sort(a);
    a.erase(std::unique(a.begin(), a.end()), a.end());
    return a;
}

inline const std::vector<Anchor> kAnchors = {
#include "anchors.inc"
};

}  // namespace qilin::game
