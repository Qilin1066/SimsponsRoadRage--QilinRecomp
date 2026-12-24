// Lift conventions for the exact USA/Japan Hit & Run XBE in game_builds.hpp.
#pragma once

#include "game.hpp"
#include "hit_and_run_usa_build.hpp"

namespace qilin::hit_and_run_usa {

inline constexpr game::Range kBinkCode = {0x235060, 0x24A5AC};
inline constexpr std::string_view kBinkDataSection = "BINKDATA";
inline const std::vector<game::Range> kLibraries = {kBinkCode};
// Entries of a numeric table in .rdata (0x291A3C, 0x292748, 0x29295C,
// 0x293688) that coincide with labels inside functions. The PAL release holds
// the same numbers in the same table, though its code is elsewhere: they are
// not pointers. Its own exclusion (0x7D6F5 here) coincides with nothing.
inline const std::vector<uint32_t> kDataPointerExclusions = {0x16B8D, 0x20A6B, 0x27A72, 0x7D78F};
// fmod's special-value table also enters 0x200101 after its initial FXCH.
inline const std::vector<uint32_t> kSecondaryEntries = {0x200103};

// Array cleanup in 0xA99D0 and 0xA9EA0 passes 0x17790 as its destructor.
// Its tail target has its own stack frame. Seed it before the branch at
// 0x17576 can be mistaken for a call to a separate function at 0x17581.
inline constexpr uint32_t kArrayEntryDestructor = 0x17520;

inline const std::vector<uint32_t> kStartupRoots = {
    kArrayEntryDestructor,
    // The material parameter initializer at 0x21F880 installs this CBVV float setter.
    0x17BA70,
    // The mission command registry at 0x61469 registers SetCompletionDialog.
    0x5FB10,
    // The PDDI shader registry at 0x172A1C installs its fallback factory.
    0x172470,
    // The CRT fmod table at 0x2E1138 dispatches to these x87 handlers.
    0x1FC3C8, 0x2000C8,
    // _alloc_osfhnd expands its descriptor table in this part of its SEH frame.
    0x206EA3,
    // XPP dispatch setup and DirectSound static pointer initializers.
    0x26946D, 0x24E294, 0x24E29F, 0x25029E, 0x2502A9,
    // XAudioCalculatePitch and its x87 state and logarithm helpers.
    0x24BACD, 0x24B849, 0x24B86E, 0x24FBD5,
    // Spatial geometry, I3DL2 gain/filter calculations, and the FullHRTF dispatch targets.
    0x24D28B, 0x24C19D, 0x2502BC,
    0x24E2AA, 0x24B8BA, 0x24B907, 0x24B930, 0x24B967, 0x24B987, 0x24B9BB, 0x24B9DD,
    0x24E2B3, 0x24E2DA, 0x24E311, 0x24E35A, 0x24FB4C, 0x2525AA, 0x252936, 0x252ACE,
    0x24E397, 0x24E3E0, 0x24E543, 0x24E5D9, 0x24E624,
    0x24E735, 0x24E7C5, 0x24E894, 0x24E936, 0x24E9AF,
    // PDDI's 2D and volume texture uploads, including their CPU swizzle helpers.
    kXgSwizzleRect, kXgSwizzleBox,
    0x24A5C0, 0x24A5DF, 0x24A640, 0x24A669, 0x24A692, 0x24A6BB, 0x24A6C5,
    0x24A739, 0x24A839, 0x24A937, 0x24AA30, 0x24AAB1, 0x24AB85, 0x24AC08, 0x24ACD4, 0x24AD4F,
    // PDDI's adapter and format queries, then the push-buffer sizes before device creation.
    kD3dGetAdapterModeCount, kD3dGetDeviceCaps, kD3dDeviceGetDeviceCaps,
    kD3dCheckDeviceFormat, kD3dSetPushBufferSize,
    // Memory-side D3D initialization and PDDI's first queries after creation.
    kD3dInitialMethods, kD3dInitFrameBuffers, kD3dFreeFrameBuffers, kD3dSetVertexShader, kD3dSetRenderTarget, kD3dDefaultState,
    // Stock device shutdown after the host disables its hardware-only paths.
    kD3dDeviceShutdown, 0x222260, 0x22C640,
    kD3dGetGammaRamp, kD3dGetRenderTarget, kD3dSurfaceGetDesc, kD3dCreateTexture, kD3dResourceRelease,
    kD3dSetVerticalBlankCallback, kPddiVerticalBlankCallback, kD3dBlockUntilIdle,
    0x225340, 0x226790,  // creation parameters and palette binding
    0x222140, 0x222900, 0x2242B0, 0x224320, 0x225440, 0x225F90, 0x2265E0, 0x226AC0,
    0x226DC0, 0x227060, 0x2270B0, 0x227190, 0x2271D0, 0x227260, kD3dResourceReleaseInternal, 0x2273C0,
    0x227BC0, 0x227C50, 0x227D90, 0x227E40, 0x228550, 0x2285B0, 0x228650, 0x2287B0,
    0x2290A0, 0x2290D0, 0x229130, 0x229260, 0x229630, 0x229910, 0x229A20,
    0x229A90, 0x229AD0, 0x229B10, 0x229C70, 0x229E60, 0x229F90,
    0x22ABC0, 0x22ACC0, 0x22ACD0, 0x22ADE0, 0x22AE20, 0x22AF40, 0x22AFB0, 0x22B100, 0x22B1C0, 0x22B5A0,
    // Viewport and material queries, the light records and their math helpers.
    0x225560, 0x225590, 0x2255D0, 0x225600, 0x225630, 0x2261C0, 0x226480,
    0x2274C0, 0x227590, 0x2275F0, 0x227620, 0x227BD0, 0x227BE0, 0x227C40,
    // Vertex declarations, shader constants, and pixel shader state.
    0x227EB0, 0x228050, 0x228150, 0x228290, 0x2282F0, 0x2283A0, 0x228480,
    0x22F9E0, 0x22FA30, 0x22FC30, 0x229C00,
    // Vertex and index streams, resource creation, and texture surface locks.
    0x225BD0, 0x226820, 0x2284C0, 0x22D260, 0x22D2A0, 0x22D340,
    0x22AB60, 0x22ACA0, 0x22B230, 0x22B460, 0x22B500, 0x22F940, 0x22F990, 0x22F9D0,
    kD3dTextureGetLevelDesc, kD3dVolumeTextureGetLevelDesc, kD3dCreateImageSurface, kD3dGetDepthStencilSurface2,
    // Default state dispatches complex states 0x88..0xA5, excluding 0x9A.
    0x229070, 0x2293A0, 0x2293E0, 0x229420, 0x229470, 0x2294E0, 0x229520, 0x229560,
    0x2295C0, 0x2296B0, 0x229730, 0x229790, 0x2297E0, 0x229840, 0x2298C0,
    0x229EC0, 0x22A2F0, 0x22A380, 0x22A410, 0x22A480, 0x22A4B0, 0x22A520,
    0x22A590, 0x22A5B0, 0x22A5D0, 0x22A620, 0x22A650, 0x22A6D0, 0x22A720,
};

inline const std::vector<game::Replaced> kNative = {
    {kDisplayIsWidescreen, "the selected native display mode is fixed at boot"},
    {kXapiVerifyMedia, "the host validates the exact executable before mounting the extracted disc; no physical DVD drive"},
    {0x125C2A, "XAPI startup adjusts original Xbox kernel instructions and the GDT"},
    {0x129960, "changes the original Xbox GDT and reloads CS"},
    {kBinkMmxProbe, "Bink probes the original CPU's MMX support and caches the result"},
    {0x1FDD7D, "opens a debugger prompt with the Xbox debugger interrupt"},
    {0x209F9E, "OutputDebugStringA uses the Xbox debugger interrupt"},
    {kXMountMuA, "mounts an Xbox memory unit in a controller slot"},
    {kXUnmountMu, "unmounts an Xbox memory unit in a controller slot"},
    {kD3dCreateDevice, "creates the shared Vulkan device"},
    {kD3dDeviceRelease, "updates the native device reference count"},
    {kD3dDeviceReset, "resets renderer presentation buffers"},
    {kD3dSetTile, "NV2A surface tiling"},
    {kD3dMakeSpace, "reserves space in the push-buffer sink"},
    {kD3dMakeRequestedSpace, "reserves a specified amount of push-buffer space"},
    {kD3dBlockOnResource, "synchronizes guest access to renderer-owned resources"},
    {kD3dClear, "clears the renderer's surfaces"},
    {kD3dSwap, "presents the renderer image and updates guest framebuffer state"},
    {kD3dSetGammaRamp, "sets the renderer's display gamma ramp"},
    {kD3dKickOffAndWait, "submits and waits for pending renderer commands"},
    {kD3dBlockUntilVerticalBlank, "waits for the next display refresh"},
    {kD3dBeginVisibilityTest, "begins a renderer occlusion query"},
    {kD3dEndVisibilityTest, "closes a renderer occlusion query and assigns its result index"},
    {kD3dGetVisibilityTestResult, "polls an indexed renderer occlusion result"},
    {kD3dDrawVertices, "submits a Vulkan draw using the title's vertex and render state"},
    {kD3dDrawIndexed, "submits an indexed Vulkan draw"},
    {kD3dBegin, "starts an immediate-mode draw"},
    {kD3dEnd, "submits an immediate-mode Vulkan draw"},
    {kD3dSetVertexData2f, "updates an immediate-mode vertex attribute"},
    {kD3dSetVertexData4f, "updates an immediate-mode vertex attribute"},
    {kD3dSetVertexData4ub, "updates an immediate-mode vertex attribute"},
    {kD3dCopyRects, "copies rectangles between renderer and guest surfaces"},
    {kD3dVertexBufferLock, "returns the cached guest vertex-buffer address and tracks writes"},
    {kD3dPaletteLock, "returns the cached guest palette address and tracks writes"},
};

inline Conventions conventions() {
    Conventions c;
    c.before_entry = {kCameraSetFov, kCameraApply, kViewBegin, kViewEnd, kWorldSceneVisibility, kCarSmoke, kGagSmoke,
                      kFrameUpdate, kParticlesMove, kSparks, kCoinPull, kCoinThrown, kCoinsDrawn, kCarKnock, kEngineRevs, kCarDrawn,
                      kReversing, kLensFlareDrawn, kJumpMove, kPropRest, kCarRest, kCarParked, kCarFrame,
                      kSoundVolume, kClipServiced, kStreamServiced, kFixedCameraPace, kSkidHeard,
                      kRailStep, kCheatJump, kTrafficEvent, kPedestrians, kTurnMade};
    c.after_return = {kCameraSetFov, kCameraApply, kWorldSceneVisibility, kParticlesMove, kCoinPull, kEngineRevs, kCarDrawn,
                      kReversing, kLensFlareDrawn, kJumpMove, kPropRest, kCarRest, kCarParked, kCarFrame,
                      kSoundVolume, kClipServiced, kStreamServiced, kFixedCameraPace, kSkidHeard, kRailStep, kPedestrians, kTurnMade};
    constexpr uint8_t ZF = 8;
    // The x87 argument readers return non-finite status in ZF. The
    // enclosing CRT functions call shared bodies which consume it.
    c.flags_out = {{0x200229, ZF}, {0x20026C, ZF}};
    c.flags_in = {{0x1FB8DD, ZF}, {0x1FC305, ZF}};
    c.stack_glue = {
        // The compiler split these epilogues from the routines whose frames they close.
        0x0D7420, 0x0D7428,
        0x028ECF, 0x02C36E, 0x02DFC0, 0x02E2DF, 0x02E54E, 0x044B3F, 0x0452EA,
        0x074FF9, 0x07699A, 0x0AA40F, 0x0AA6CA, 0x0B1018, 0x0BC70C, 0x0C365F,
        0x0C48F0, 0x0E250F, 0x0F0C0D,
        // Exception-frame transfer, unwind and prologue helpers, including
        // the shared NLG notify and signal-handler continuations.
        0x1FAB4A, 0x1FAFD8, 0x1FC96F, 0x1FE378, 0x206EA3, 0x2082D9,
        // strchr's shared epilogue and the CRT's x87 state restoration exits.
        0x1FC060, 0x200282, 0x20028F, 0x2002CD, 0x205908,
    };
    // On range errors this helper reaches the block which drops its return address.
    c.returns_past_caller = {0x205956};
    return c;
}

}  // namespace qilin::hit_and_run_usa
