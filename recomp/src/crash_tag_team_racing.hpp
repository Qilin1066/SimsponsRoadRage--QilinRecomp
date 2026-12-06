// Lift conventions for the exact USA Crash Tag Team Racing XBE.
#pragma once

#include "crash_tag_team_racing_audio.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "game.hpp"

namespace qilin::crash_tag_team_racing {

// Decoder and platform-specific blitters, through the end of BINK32M.
inline constexpr game::Range kBinkCode = {0x29C900, 0x2B1B0C};
inline constexpr std::string_view kBinkDataSection = "BINKDATA";
// XGraphics' shader assembler and parser helpers. The swizzle exports
// between these intervals have their own verified roots.
inline constexpr game::Range kXgShaderEntryCode = {0x2605C0, 0x2681C4};
inline constexpr game::Range kXgShaderCompilerCode = {0x26941F, 0x27CF79};
inline const std::vector<game::Range> kLibraries = {kBinkCode, kXgShaderEntryCode, kXgShaderCompilerCode};
inline const std::vector<uint32_t> kDataPointerExclusions = {
    0x131765,  // 0x2ECD8C coincides with a case in the switch at 0x1316B1
    0x2B0800,  // 0x2F2AF0 and 0x2F2EF0 coincide with a loop within 0x2B07C0
};
// The fmod dispatch table also enters 0x1FA42D after its initial FXCH.
inline const std::vector<uint32_t> kSecondaryEntries = {0x1FA42F};

inline const std::vector<uint32_t> kLiftedLibraryFunctions = [] {
    auto roots = kLiftedAudioFunctions;
    roots.insert(roots.end(), {
        // CRT initializer table entries and the XGraphics cleanup they register.
        0x1FAFCA, 0x2B30ED,
        // The CRT's x87 remainder and special-value handlers at 0x32ED90.
        0x1F7D9C, 0x1FA3F4, 0x1FA42D, 0x1FA457, 0x1FA496,
        // The CRT descriptor table allocates the next block from within its SEH frame.
        0x204D7F,
        // Script callbacks immediately following inline jump tables.
        0x3C030,  // PresentationManager::GetLanguageAsString
        0xD1350,  // AvatarManager::DestroyAvatars
        0x272AA4, 0x272AB0, 0x272ABC, 0x272AC8, 0x272AEC, 0x272B10,
        0x26A21F, 0x26A0B7, 0x26A0E0,
        0x282BBC, 0x282BC7, 0x284CC3, 0x284CCE,
        // XNET's local status, last-error, fd-set membership, and port byte order.
        0x242EE2, 0x247E0E, 0x247E13, 0x248677,
        // XNetGetTitleXnAddr and its stock local-address query paths.
        0x242EF6, 0x242E90, 0x243B34,
        0x2B07C0,  // BINKDATA's YUY2 blitter callback, with its full saved-register frame
        // Texture uploads use XGraphics' CPU swizzle for both surfaces and volumes.
        kXgIsSwizzledFormat, kXgSwizzleRect, kXgSwizzleBox,
        0x2681C4, 0x2681E3, 0x268244, 0x26826D, 0x268296, 0x2682BF, 0x2682C9,
        0x26833D, 0x26843D, 0x26853B, 0x268678, 0x2686F9, 0x2687CD, 0x268850, 0x26891C, 0x268997,
        kXgBufferGetPointer, kXgBufferGetSize, kXgBufferRelease, kXgAssembleShader,
        // Deleting destructors in shader compiler vtables at 0x2EBA70 and 0x2EBAC8.
        0x26B9D9, 0x26C4B9,
        0x24C860,  // adapter mode count
        0x24C920,  // D3D_SetPushBufferSize stores two guest globals
        0x24C870, 0x24C9F0,  // adapter capabilities and the capability structure copy
        0x24C8A0,  // texture format support
        0x24CA10, kD3dGetGammaRamp,  // queries against the current D3D device
        0x24CC30, kD3dGetViewport, 0x24D310,  // transform, viewport and framebuffer queries
        kD3dSetVerticalBlankCallback, kPddiVerticalBlankCallback,
        // Texture and image-surface allocation, texture level queries, and resource release.
        0x24F430, 0x24F4E0, 0x24F4F0, 0x24F590, 0x24F620, 0x24F8A0, 0x255B60,
        0x24DED0, 0x24DF60, 0x2509C0,  // binds palettes, indices and vertex streams
        // PDDI's material, light, depth-surface, and texture level operations.
        0x24CCA0, 0x24CCD0, 0x24CD00, 0x24D6B0,
        kD3dSetLight, kD3dLightEnable,
        0x2544D0, 0x2545A0, 0x254600, 0x254630, 0x255570, 0x255580, 0x2555E0,
        0x24F540, 0x24F570, 0x24F580, 0x24F6D0, 0x255AF0, 0x255D90, 0x255E30,
        0x24F9F0, 0x24FA30, 0x24FAD0,  // vertex and index buffers and palette allocation
        // Shader objects and state shadow, including pixel shader binding.
        0x250390, 0x250530, 0x250630, 0x250770, 0x250790, 0x2507F0, 0x2508A0, 0x250980,
        0x251AA0, 0x252A10, 0x252A60, 0x252A80, 0x252AA0, 0x252CA0,
        // Device creation and the memory-side state it initializes. The host
        // renderer handles push-buffer space, tiling, and synchronization.
        kD3dInitialMethods, kD3dInitFrameBuffers, kD3dFreeFrameBuffers, kD3dSetVertexShader, kD3dSetRenderTarget,
        kD3dDefaultState, kD3dGetRenderTarget, kD3dSurfaceGetDesc,
        // The host drains its work and disables the hardware ring before teardown.
        kD3dDestroyDevice, kD3dFreeNativePushBuffer, kD3dDisplayQueuePending,
        0x24CB10, 0x24CEF0, 0x24D6D0, 0x24DD20, 0x24E200, 0x24E500, 0x24F5F0,
        0x24F6F0, 0x24F740, 0x24F820, 0x24F860, 0x24F8F0, 0x24F980,
        0x250130, 0x250270, 0x250320, 0x250A50, 0x250AB0, 0x250B50, 0x250CB0,
        0x250F40, 0x250F70, 0x250FD0, 0x251100, 0x2517B0, 0x2518C0, 0x251930, 0x251970,
        0x2519B0, 0x251B10, 0x251D00, 0x251D60, 0x251E30, 0x253270, 0x2543D0, 0x254C20,
        0x255560, 0x2555F0, 0x255600, 0x255710, 0x255750, 0x255870, 0x2558E0, 0x255A30, 0x255ED0,
        // Render-state callbacks used by the default initializer (0x88..0xA5, except 0x9A).
        0x250F10, 0x251240, 0x251280, 0x2512C0, 0x251310, 0x251380, 0x2513C0, 0x251400,
        0x251460, 0x2514D0, 0x251550, 0x2515D0, 0x251630, 0x251680, 0x2516E0, 0x251760,
        0x252190, 0x252220, 0x2522C0, 0x252330, 0x252360, 0x2523D0, 0x252440, 0x252460,
        0x252480, 0x2524D0, 0x252500, 0x252580, 0x2525D0,
    });
    return roots;
}();

inline const std::vector<game::Replaced> kNative = {
    {kOutputDebugString, "OutputDebugStringA uses the Xbox debugger interrupt"},
    {kBinkMmxProbe, "Bink probes the Xbox's MMX capability and caches its choice"},
    {kPatchKernelCode, "XAPI startup uses the host's flat guest layout"},
    {kChangeKernelDescriptor, "unsupported Xbox kernel descriptor change"},
    {kMountMemoryUnit, "guest memory unit mount against the host controller topology"},
    {kUnmountMemoryUnit, "guest memory unit unmount against the host controller topology"},
    {kD3dCreateDevice, "creates the shared Vulkan device"},
    {kD3dReset, "resets the renderer's implicit surfaces and display mode"},
    {kD3dRelease, "updates the native device reference count"},
    {kD3dSetTile, "NV2A surface tiling"},
    {kD3dMakeSpace, "reserves space in the push-buffer sink"},
    {kD3dMakeRequestedSpace, "reserves a specified amount of push-buffer space"},
    {kD3dBlockOnResource, "synchronizes guest access to renderer-owned resources"},
    {kD3dVertexBufferLock, "returns the guest vertex-buffer address and tracks CPU writes"},
    {kD3dPaletteLock, "returns the guest palette address and tracks CPU writes"},
    {kD3dSwap, "presents the renderer image and updates guest framebuffer state"},
    {kD3dClear, "clears the renderer's surfaces"},
    {kD3dDrawVertices, "submits a Vulkan draw using the title's vertex and render state"},
    {kD3dDrawIndexed, "submits an indexed Vulkan draw"},
    {kD3dDrawVerticesUp, "submits a Vulkan draw from caller-owned vertex data"},
    {kD3dCopyRects, "copies rectangles between renderer and guest surfaces"},
    {kD3dSetGammaRamp, "applies the display gamma ramp in the renderer"},
    {kD3dBlockUntilIdle, "synchronizes queued renderer work"},
    {kD3dBeginVisibilityTest, "begins a renderer occlusion query"},
    {kD3dEndVisibilityTest, "closes a renderer occlusion query and assigns its result index"},
    {kD3dGetVisibilityTestResult, "polls an indexed renderer occlusion result"},
    {kD3dBlockUntilVerticalBlank, "waits for the scheduled display vblank"},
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
        0x1F7660, 0x1F7FA3, 0x1F824C, 0x1F9335, 0x2035A5, 0x204D7F, 0x2129E4,
        // CRT's x87 control-word restoring exits and range error path.
        0x1FA5AE, 0x1FA5BB, 0x1FA5F9, 0x20317C,
    };
    c.returns_past_caller = {0x2031CA};
    c.before_entry = {kSwitchToFiber, kDeleteFiber};
    c.after_return = {kSwitchToFiber};
    return c;
}

}  // namespace qilin::crash_tag_team_racing
