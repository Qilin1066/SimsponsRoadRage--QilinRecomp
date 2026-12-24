// Lift conventions for the exact PAL Hit & Run XBE in game_builds.hpp.
#pragma once

#include "game.hpp"
#include "hit_and_run_build.hpp"

namespace qilin::hit_and_run {

inline constexpr game::Range kBinkCode = {0x236860, 0x24BDAC};
inline constexpr std::string_view kBinkDataSection = "BINKDATA";
inline const std::vector<game::Range> kLibraries = {kBinkCode};
// The .rdata dword at 0x292028 coincides with case 2 of the switch at
// 0x7D95C. The case restores the enclosing function's saved registers.
inline const std::vector<uint32_t> kDataPointerExclusions = {0x7DA65};
// fmod's special-value table also enters 0x2012E5 after its initial FXCH.
inline const std::vector<uint32_t> kSecondaryEntries = {0x2012E7};

// Array cleanup in 0xAA390 and 0xAA830 passes 0x177F0 as its destructor.
// Its tail target has its own stack frame. Seed it before the branch at
// 0x175D6 can be mistaken for a call to a separate function at 0x175E1.
inline constexpr uint32_t kArrayEntryDestructor = 0x17580;

inline const std::vector<uint32_t> kStartupRoots = {
    kArrayEntryDestructor,
    // The material parameter initializer at 0x220AA0 installs this CBVV float setter.
    0x17C9A0,
    // The mission command registry at 0x61573 registers SetCompletionDialog.
    0x5FC00,
    // The PDDI shader registry at 0x17396C installs its fallback factory.
    0x1733C0,
    // The CRT fmod table at 0x2E2EF8 dispatches to these x87 handlers.
    0x1FD3C8, 0x2012AC,
    // _alloc_osfhnd expands its descriptor table in this part of its SEH frame.
    0x208083,
    // XPP dispatch setup and DirectSound static pointer initializers.
    0x26ACAD, 0x24FAC7, 0x24FAD2, 0x251AC8, 0x251AD3,
    // XAudioCalculatePitch and its x87 state and logarithm helpers.
    0x24D2E7, 0x24D049, 0x24D06E, 0x2513FF,
    // Spatial geometry, I3DL2 gain/filter calculations, and the FullHRTF dispatch targets.
    0x24EA9E, 0x24D9B7, 0x251ADE,
    0x24D0CB, 0x24D0D4, 0x24D121, 0x24D14A, 0x24D181, 0x24D1A1, 0x24D1D5, 0x24D1F7,
    0x24FADD, 0x24FB04, 0x24FB3B, 0x24FB84, 0x251376, 0x253DF1, 0x25417D, 0x254315,
    0x24FBC1, 0x24FC0A, 0x24FD6D, 0x24FE03, 0x24FE4E,
    0x24FF5F, 0x24FFEF, 0x2500BE, 0x250160, 0x2501D9,
    // PDDI's 2D and volume texture uploads, including their CPU swizzle helpers.
    kXgSwizzleRect, kXgSwizzleBox,
    0x24BDC0, 0x24BDDF, 0x24BE40, 0x24BE69, 0x24BE92, 0x24BEBB, 0x24BEC5,
    0x24BF39, 0x24C039, 0x24C137, 0x24C230, 0x24C2B1, 0x24C385, 0x24C408, 0x24C4D4, 0x24C54F,
    // PDDI's adapter and format queries, then the push-buffer sizes before device creation.
    kD3dGetAdapterModeCount, kD3dGetDeviceCaps, kD3dDeviceGetDeviceCaps,
    kD3dCheckDeviceFormat, kD3dSetPushBufferSize,
    // Memory-side D3D initialization and PDDI's first queries after creation.
    kD3dInitialMethods, kD3dInitFrameBuffers, kD3dFreeFrameBuffers, kD3dSetVertexShader, kD3dSetRenderTarget, kD3dDefaultState,
    // Stock device shutdown after the host disables its hardware-only paths.
    kD3dDeviceShutdown, 0x2234F0, 0x22D8C0,
    kD3dGetGammaRamp, kD3dGetRenderTarget, kD3dSurfaceGetDesc, kD3dCreateTexture, kD3dResourceRelease,
    kD3dSetVerticalBlankCallback, kPddiVerticalBlankCallback, kD3dBlockUntilIdle,
    0x2265C0, 0x227A10,  // creation parameters and palette binding
    0x223390, 0x223B60, 0x225510, 0x225580, 0x2266C0, 0x227210, 0x227860, 0x227D40,
    0x228040, 0x2282E0, 0x228330, 0x228410, 0x228450, 0x2284E0, kD3dResourceReleaseInternal, 0x228640,
    0x228E40, 0x228ED0, 0x229010, 0x2290C0, 0x2297D0, 0x229830, 0x2298D0, 0x229A30,
    0x22A320, 0x22A350, 0x22A3B0, 0x22A4E0, 0x22A8B0, 0x22AB90, 0x22ACA0,
    0x22AD10, 0x22AD50, 0x22AD90, 0x22AEF0, 0x22B0E0, 0x22B210,
    0x22BE40, 0x22BF40, 0x22BF50, 0x22C060, 0x22C0A0, 0x22C1C0, 0x22C230, 0x22C380, 0x22C440, 0x22C820,
    // Viewport and material queries, the light records and their math helpers.
    0x2267E0, 0x226810, 0x226850, 0x226880, 0x2268B0, 0x227440, 0x227700,
    0x228740, 0x228810, 0x228870, 0x2288A0, 0x228E50, 0x228E60, 0x228EC0,
    // Vertex declarations, shader constants, and pixel shader state.
    0x229130, 0x2292D0, 0x2293D0, 0x229510, 0x229570, 0x229620, 0x229700,
    0x230C80, 0x230CD0, 0x230ED0, 0x22AE80,
    // Vertex and index streams, resource creation, and texture surface locks.
    0x226E50, 0x227AA0, 0x229740, 0x22E460, 0x22E4A0, 0x22E540,
    0x22BDE0, 0x22BF20, 0x22C4B0, 0x22C6E0, 0x22C780, 0x230BE0, 0x230C30, 0x230C70,
    kD3dTextureGetLevelDesc, kD3dVolumeTextureGetLevelDesc, kD3dCreateImageSurface, kD3dGetDepthStencilSurface2,
    // Default state dispatches complex states 0x88..0xA5, excluding 0x9A.
    0x22A2F0, 0x22A620, 0x22A660, 0x22A6A0, 0x22A6F0, 0x22A760, 0x22A7A0, 0x22A7E0,
    0x22A840, 0x22A930, 0x22A9B0, 0x22AA10, 0x22AA60, 0x22AAC0, 0x22AB40,
    0x22B140, 0x22B570, 0x22B600, 0x22B690, 0x22B700, 0x22B730, 0x22B7A0,
    0x22B810, 0x22B830, 0x22B850, 0x22B8A0, 0x22B8D0, 0x22B950, 0x22B9A0,
};

inline const std::vector<game::Replaced> kNative = {
    {kDisplayIsWidescreen, "the selected native display mode is fixed at boot"},
    {kXapiVerifyMedia, "the host validates the exact executable before mounting the extracted disc; no physical DVD drive"},
    {0x126B7A, "XAPI startup adjusts original Xbox kernel instructions and the GDT"},
    {0x12A8B0, "changes the original Xbox GDT and reloads CS"},
    {kBinkMmxProbe, "Bink probes the original CPU's MMX support and caches the result"},
    {0x1FED7D, "opens a debugger prompt with the Xbox debugger interrupt"},
    {0x20B17E, "OutputDebugStringA uses the Xbox debugger interrupt"},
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
        0x1FBB0A, 0x1FBF98, 0x1FD96F, 0x1FF378, 0x208083, 0x2094B9,
        // strchr's shared epilogue and the CRT's x87 state restoration exits.
        0x1FD060, 0x201466, 0x201473, 0x2014B1, 0x206AEC,
    };
    // On range errors this helper reaches the block which drops its return address.
    c.returns_past_caller = {0x206B3A};
    return c;
}

}  // namespace qilin::hit_and_run
