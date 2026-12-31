// Lift conventions for the exact E3 2001 demo of Road Rage in game_builds.hpp.
#pragma once

#include "game.hpp"
#include "road_rage_e3_build.hpp"

namespace qilin::road_rage_e3 {

// The game, Pure3D, Radical's libraries, XAPI and the C runtime are all in
// .text, which is lifted whole; the sections of the replaced libraries (D3D,
// DSOUND, XNET, XPP) and XGRPH have what is named here lifted.
inline const std::vector<game::Range> kLibraries = {};

// The C runtime inside .text: its functions aren't aligned, and some are
// known only by a table in the data (the start-up and exit lists at
// 0x586120-0x5878A0, the x87 maths' dispatch tables at 0x5725C0 and 0x575BD0).
inline const std::vector<game::Range> kRuntimeTables = {{0x4D2580, 0x4E8000}, {0x4EE000, 0x4EE600}};

inline const std::vector<uint32_t> kLiftedLibraryFunctions = {
    // Direct3D: what the native device calls (runtime/host/d3d.cpp): the
    // initial state, the frame buffers' surfaces, the default state,
    // SetVertexShader, SetRenderTarget and the release of a resource.
    kD3dInitialMethods, kD3dInitFrameBuffers, kD3dFreeFrameBuffers, kD3dDefaultState, kD3dSetVertexShader, kD3dSetRenderTarget,
    kD3dInternalRelease,
    // Direct3D's functions the game calls and that are memory only: states,
    // resources, their descriptions and locks, shaders, streams, lights.
    0x515EE0, 0x515EF0, 0x515F20, 0x516060, 0x516080, 0x516120, 0x516150, 0x516180, 0x5161B0, 0x5161D0, 0x5162E0, 0x516310,
    0x516330, 0x516360, 0x516390, 0x516440, 0x516920, 0x516BF0, 0x516E30, 0x517000, 0x5170E0, 0x517230, 0x517F40, 0x517F70,
    0x5180D0, 0x5180F0, 0x518280, 0x5182B0, 0x518330, 0x5188F0, 0x5189B0, 0x519580, 0x5199F0, 0x519D40, 0x519F20, 0x519FC0,
    0x51A000, 0x51A030, 0x51A040, 0x51A0F0, 0x51A160, 0x51A170, 0x51A1C0, 0x51A1F0, 0x51A200, 0x51A260, 0x51A270, 0x51C070,
    0x51C0B0,
    // What those call.
    0x516530, 0x517C80, 0x517CD0, 0x517D00, 0x517DB0, 0x517DD0, 0x517EB0, 0x517FC0, 0x518110, 0x518180, 0x5181B0, 0x5182D0,
    0x518A10, 0x518A50, 0x518A90, 0x518B20, 0x518B90, 0x518D60, 0x518DB0, 0x519450, 0x519600, 0x5196C0, 0x519730, 0x5198F0,
    0x519B30, 0x519B90, 0x519C00, 0x519D60, 0x51A280, 0x51DB70, 0x51FA00, 0x51FB00, 0x51FBD0, 0x51FC40, 0x51FC80, 0x520330,
    0x5204C0, 0x520500, 0x520A00, 0x520A20, 0x520A70, 0x520A80, 0x520A90, 0x520AF0, 0x520B00, 0x520B10, 0x520C20, 0x520D40,
    0x520DE0, 0x520F50, 0x521010, 0x521250, 0x5212E0,
    // The complex render states' setters (116 to 137), which D3D reaches
    // only through its table at 0x532E38.
    0x518250, 0x5188B0, 0x5183C0, 0x5187C0, 0x518800, 0x518850, 0x5184C0, 0x518F00, 0x5184F0, 0x518560, 0x518480, 0x518410,
    0x5185D0, 0x5186F0, 0x518770, 0x518360, 0x518FE0, 0x519030, 0x518FB0, 0x518390, 0x518620, 0x518680,
    // XGRPH: XGSwizzleRect and its loops, one for each shape and pixel size.
    0x534844, 0x534000, 0x53401F, 0x534080, 0x5340A9, 0x5340D2, 0x5340DE, 0x534152, 0x534252, 0x534350, 0x534449, 0x5344CA,
    0x53459E, 0x534621, 0x5346ED, 0x534768,
    // Methods behind a function's switch tables, known only by a virtual
    // table or by their address in code.
    0x424710, 0x475AC0, 0x48B770, 0x4D2624, 0x4E9150, 0x4E9570, 0x4EB410, 0x4EC170,
    // The C runtime's two exit functions, alone in the exit lists.
    0x4D54DF, 0x4D5B2B,
    // XNET: htonl, htons and WSAGetLastError.
    0x50DDAA, 0x50DDD4, 0x50DDE8,
};

inline const std::vector<game::Replaced> kNative = {
    {kOutputDebugString, "OutputDebugStringA uses the Xbox debugger interrupt"},
    {kDebugBreak, "Pure3D's debug break (int3) after a failed check"},
    {kD3dCreateDevice, "creates the shared Vulkan device"},
    {kD3dReset, "rebuilds the implicit presentation surfaces"},
    {kD3dRelease, "releases the renderer and guest resources on the last device reference"},
    {kD3dClear, "clears the renderer's surfaces"},
    {kD3dCopyRects, "copies between surfaces, the renderer's among them"},
    {kD3dPresent, "presents the renderer image and rotates guest framebuffer memory"},
    {kD3dSetGammaRamp, "applies the display gamma ramp in the renderer"},
    {kD3dSetTile, "NV2A surface tiling"},
    {kD3dMakeSpace, "reserves space in the push-buffer sink"},
    {kD3dKickOff, "submits queued NV2A commands"},
    {kD3dKickOffAndWait, "waits for the NV2A command queue"},
    {kD3dBlockOnTime, "waits on an NV2A fence"},
    {kD3dBlockOnResource, "synchronizes guest access to renderer-owned resources"},
    {kD3dVertexBufferLock, "returns the guest vertex-buffer address and tracks CPU writes"},
    {kD3dDrawVertices, "submits a Vulkan draw using the title's vertex and render state"},
    {kD3dDrawIndexed, "submits an indexed Vulkan draw"},
    {kD3dDrawRectPatch, "evaluates the SDK control grid and draws its tessellated mesh"},
    {kD3dDeletePatch, "removes the runtime's rectangular patch cache entry"},
    {kD3dBeginVisibilityTest, "begins a renderer occlusion query"},
    {kD3dEndVisibilityTest, "closes, indexes and submits a renderer occlusion query"},
    {kD3dGetVisibilityTestResult, "polls an indexed renderer occlusion result"},
};

// Hand-written assembly of the C runtime's that breaks the usual function
// contract: XDK 4034's (game.hpp describes each), at this build's addresses.
inline Conventions conventions() {
    constexpr uint8_t ZF = 8;
    Conventions c;
    c.flags_out = {{0x4D8F59, ZF}, {0x4D8F9C, ZF}};
    c.flags_in = {{0x4D43A9, ZF}, {0x4D4475, ZF}, {0x4EE255, ZF}, {0x4EE305, ZF}};
    c.stack_glue = {
        0x4D2B0E,            // calls a __finally block
        0x4D2F30,            // _NLG_Notify's shared body
        0x4D414C, 0x4D4185,  // __SEH_prolog and __SEH_epilog
        0x4D57E0, 0x4D5892,  // strchr's shared exits
        0x4D59A0,            // __EH_prolog
        0x4D8FB2, 0x4D8FBF, 0x4D8FFD, 0x4D8BFC,  // x87 maths' epilogues, the last dropping its return address
        0x4EE4A8,                                // the square root's error path: the same
        // Tail blocks reached in the enclosing function's frame.
        0x42E388,
        // std::vector's growth: its function's epilogue, which the code
        // behind its catch block (one that throws again) ends in too.
        0x4135EA, 0x419CAA, 0x41AAFA, 0x41FFCA, 0x4255BA, 0x42685A,
    };
    c.returns_past_caller = {0x4D8C4A};
    // The cameras' SetFOV, widened for pictures wider than 4:3, and the three
    // that read the far plane, for the draw distance (runtime/host/aspect.cpp).
    c.before_entry = {kCameraSetFov, kCameraBoundsVisibility, kCameraPointVisibility, kCameraApply};
    c.after_return = {kCameraBoundsVisibility, kCameraPointVisibility, kCameraApply};
    return c;
}

}  // namespace qilin::road_rage_e3
