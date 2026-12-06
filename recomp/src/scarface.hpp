#pragma once

#include "game.hpp"
#include "scarface_audio.hpp"
#include "scarface_build.hpp"

namespace qilin::scarface {

// The BINK decoder and its executable blitter sections.
inline constexpr game::Range kBinkCode = {0x380360, 0x39556C};
inline constexpr std::string_view kBinkDataSection = "BINKDATA";
// WMADEC contains code followed by the decoder's tables.
inline constexpr game::Range kWmaDecoderCode = {0x3670E0, 0x37224C};
// XGraphics' assembler entry points and compiler. The intervening surface
// and swizzle functions have their own roots, and strings start at 0x35A408.
inline constexpr game::Range kXgShaderEntryCode = {0x33D480, 0x345084};
inline constexpr game::Range kXgShaderCompilerCode = {0x3468AD, 0x35A407};
inline const std::vector<game::Range> kLibraries = {kBinkCode, kWmaDecoderCode, kXgShaderEntryCode, kXgShaderCompilerCode};
// The CRT operand tables and their shared tails also enter existing handlers.
inline const std::vector<uint32_t> kSecondaryEntries = {0x2FF98C, 0x2FF9CF, 0x311103, 0x31112C, 0x31113D};

inline const std::vector<uint32_t> kLiftedLibraryFunctions = {
    // Retail script registrations pass these callbacks indirectly:
    // ScriptObject::SetDataField, AIBehavior::AimAt, DanceState::EnterDanceVolume.
    0x2E040, 0xF56C0, 0x177DE0,
    // Unsigned resource-key comparator passed to CRT bsearch and qsort.
    // Its entry follows the previous routine's inline jump table.
    0x1C7300,
    // CRT fmod's indirect targets, selected by the two x87 operand classes.
    0x2FD5B0, 0x2FF994, 0x2FF9CD, 0x2FF9F7, 0x2FFA36,
    // CRT sinh, cosh, and tanh select these handlers by the x87 operand class.
    0x2FF99D, 0x2FF9A2, 0x2FFA53,
    0x31109C, 0x3110B5, 0x3110EE, 0x311110, 0x31111D,
    0x311127, 0x311131, 0x311136,  // shared exits from the normal and overflow paths
    // CRT initializer table entries and the XGraphics cleanup they register.
    0x396B4D,
    0x34FF48, 0x34FF54, 0x34FF60, 0x34FF6C, 0x34FF90, 0x34FFB4,
    0x3476F1, 0x34755B, 0x3475B2,
    0x36012B, 0x360136, 0x361A95, 0x361AA0,
    // XGAssembleShader, the XGBUFFER pointer/size/release exports, and the
    // compiler's deleting destructors selected through vtables.
    0x345050, 0x33D4BC, 0x33D4C6, 0x34100D,
    0x348E7D, 0x34995D,
    // XGraphics builds surface and texture headers in guest memory from the
    // requested dimensions, format, pitch and backing address.
    0x3452A8, 0x3452E9, 0x34525C, 0x3450BD, 0x345084, 0x3450A0, 0x3450AA,
    0x345313,  // encodes a locked surface as a BMP through guest file I/O
    0x345A46,  // tests whether an Xbox texture format uses swizzled storage
    0x345A8A,  // XGraphics bytes per pixel for the PDDI mipmap upload
    // PDDI unlock copies staged 2D and volume textures back through XGSwizzleRect
    // and XGSwizzleBox, including their CPU swizzle routines.
    0x345F01, 0x346652,
    0x3455E0, 0x3455FF, 0x345660, 0x345689, 0x3456B2, 0x3456DB,
    0x34574F, 0x34584F, 0x34594D, 0x345B06, 0x345B87, 0x345C5B, 0x345CDE, 0x345DAA, 0x345E25,
    // Off-center perspective and orthographic matrices passed to SetTransform.
    0x33D320, 0x33D3C1,
    // XAudio pitch calculation, including the critical-section and logarithm helpers.
    kAudioCalculatePitch, 0x35DEE9, 0x35DF0E, 0x3613CC,
    // Adapter mode count, device capabilities and format checks.
    0x329550, 0x329560, 0x329610, 0x329590,
    // D3DDevice_GetCreationParameters reads the live CDevice flags. PDDI uses
    // the returned adapter and device type for its texture-format checks.
    0x329630,
    0x329480,  // D3D_SetPushBufferSize only updates the guest's D3D globals.
    // Device creation and the memory-side state it initializes. NV2A push
    // space, synchronization, and tiling are handled by the host renderer.
    kD3dInitialMethods, kD3dInitFrameBuffers, kD3dFreeFrameBuffers, kD3dSetVertexShader, kD3dSetRenderTarget,
    kD3dDefaultState, kD3dGetGammaRamp, kD3dGetRenderTarget, kD3dSurfaceGetDesc,
    // Final device release frees stock guest resources with the hardware paths disabled by the host.
    kD3dReleaseGuestResources, 0x331A80, 0x332E20,
    kD3dSetVerticalBlankCallback, kPddiVerticalBlankCallback,
    0x329730, 0x329AE0, 0x32A2C0, 0x32A910, 0x32ADF0, 0x32B0F0,
    0x32C520, 0x32C570, 0x32C650, 0x32C690, 0x32C6D0, 0x32C720, 0x32C7B0, 0x32C850, 0x32C880, 0x32C8E0,
    0x32CA10, 0x32CDE0, 0x32D0C0, 0x32D1D0, 0x32D240, 0x32D280, 0x32D2C0, 0x32D420,
    0x32D610, 0x32D740, 0x32DF30, 0x32E070, 0x32E120, 0x32E8A0, 0x32E900, 0x32E9A0, 0x32EB00,
    0x32EF20, 0x32FCC0, 0x331120, 0x331970, 0x3322B0, 0x332340, 0x332350, 0x332460,
    0x3324A0, 0x3325C0, 0x332630, 0x332780, 0x332C20,
    // The optional display texture created before PDDI installs its vblank callback.
    0x32ED60,
    // Transform, viewport, light and framebuffer queries used by PDDI draws.
    0x329850, 0x329880, 0x3298F0, 0x329F00, 0x32A2A0,
    // SetMaterial updates CDevice's front material and marks lighting dirty.
    0x3298C0,
    // SetLight and LightEnable populate the CDevice light records and the
    // enabled-light array the renderer reads. Their helpers compute NV2A
    // lighting parameters on the guest CPU.
    0x32A4F0, 0x32A7B0, 0x331220, 0x3312F0, 0x331350, 0x331380, 0x3322C0, 0x3322D0, 0x332330,
    // Image surfaces, texture surface views and locks through the host barrier.
    0x32EE10, 0x32EE20, 0x32EEC0, 0x32EF50, 0x32F000, 0x3328B0, 0x332AE0,
    // Texture LockRect and the neighboring volume description and LockBox
    // wrappers. Both lock paths use the host-backed resource barrier.
    0x32EE70, 0x32EEA0, 0x32EEB0, 0x332840, 0x332B80,
    0x32FC30,  // palette allocation for the indexed PDDI texture format
    // PDDI allocates and binds Xbox vertex/index buffer headers in guest memory.
    0x32FB50, 0x32FB90, 0x32AB50,
    // Back-buffer scale and multisample mode update CDevice and viewport state.
    0x32BF60, 0x32DDB0,
    // PDDI's vertex declarations, streams, constant uploads and pixel shaders.
    0x32E190, 0x32E330, 0x32E430, 0x32E570, 0x32E810,
    // The fastcall constant writers mirror the single vec4, matrix and
    // variable-size uploads in the same shadow array that host draws read.
    0x32E590, 0x32E640, 0x32E7D0,
    0x32F5F0, 0x32F640, 0x32F660, 0x32F680, 0x32F880, 0x32D3B0,  // pixel shader creation, release and binding
    0x32AAC0,  // palette binding updates the texture stage and the resource references
    // D3DDevice_SetRenderStateNotInline dispatches these from the default
    // initializer's state range (0x88..0xA5, except 0x9A) through its table.
    0x32C820, 0x32CB50, 0x32CB90, 0x32CBD0, 0x32CC20, 0x32CC90, 0x32CCD0, 0x32CD10, 0x32CD70,
    0x32CE60, 0x32CEE0, 0x32CF40, 0x32CF90, 0x32CFF0, 0x32D070, 0x32D670,
    0x32DAA0, 0x32DB30, 0x32DBD0, 0x32DC40, 0x32DC70, 0x32DCE0, 0x32DD50, 0x32DD70, 0x32DD90,
    0x32DDE0, 0x32DE10, 0x32DE90, 0x32DEE0,
};

// The analysis profile keeps Xbox-specific services as explicit runtime
// dependencies. Lifted callers stop with an unresolved call until bound.
inline const std::vector<game::Replaced> kNative = {
    {kD3dSetVertexConstant1, "writes one vertex constant without passing through the software shadow"},
    {kD3dSetVertexConstantN, "writes a block of vertex constants without passing through the software shadow"},
    {0x235B8C, "XAPI startup probes the original Xbox kernel before process initialization"},
    {0x23918C, "Xbox segment descriptor update"},
    {0x309380, "Xbox debugger output interrupt"},
    {kBinkMmxProbe, "Bink probes the Xbox's MMX capability and caches its choice"},
    {kD3dCreateDevice, "creates the shared Vulkan device"},
    {kD3dReset, "rebuilds the implicit presentation surfaces"},
    {kD3dRelease, "releases the renderer and guest resources on the last device reference"},
    {kD3dSetTile, "NV2A surface tiling"},
    {kD3dMakeSpace, "reserves space in the push-buffer sink"},
    {kD3dMakeRequestedSpace, "reserves a specified amount of push-buffer space"},
    {kD3dBlockOnResource, "synchronizes guest access to renderer-owned resources"},
    {kD3dSwap, "presents the renderer image and updates guest framebuffer state"},
    {kD3dSetGammaRamp, "sets the renderer's display gamma ramp"},
    {kD3dClear, "clears the renderer's surfaces"},
    {kD3dDrawVertices, "submits a Vulkan draw using the title's vertex and render state"},
    {kD3dDrawIndexed, "submits an indexed Vulkan draw"},
    {kD3dDrawVerticesUp, "submits a Vulkan draw from caller-owned vertex data"},
    {kD3dCopyRects, "copies rectangles between renderer and guest surfaces"},
    {kD3dVertexBufferLock, "synchronizes the vertex buffer before returning its cached address"},
    {kD3dPaletteLock, "returns the palette's cached guest address"},
    {kD3dBlockUntilIdle, "waits for queued renderer work and synchronizes guest-visible surfaces"},
    {kD3dBlockUntilVerticalBlank, "waits for the scheduled display vblank"},
    {kD3dBeginVisibilityTest, "begins a renderer occlusion query"},
    {kD3dEndVisibilityTest, "finishes and indexes a renderer occlusion query"},
    {kD3dGetVisibilityTestResult, "polls an indexed renderer occlusion result"},
    {kAudioDownloadEffectsImage, "loads the I3DL2 reverb into the host mixer"},
    {kAudioSetI3dl2Listener, "sets I3DL2 reverb parameters"},
    {kAudioCommitDeferredSettings, "applies deferred reverb parameters"},
    {kAudioSynchronizePlayback, "starts all armed sound buffers at the same mixer sample"},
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
        // The Bink wait helper reserves eight bytes at 0x383130. Both
        // alternate exits run in that frame and release its local storage.
        0x38315F, 0x383167,
    };
    c.returns_past_caller = {0x30601E};
    // XAPI saves and restores guest stacks. Suspend the matching native
    // call stack until the guest switches back to that fiber.
    c.before_entry = {kSwitchToFiber, kDeleteFiber};
    c.after_return = {kSwitchToFiber};
    return c;
}

}  // namespace qilin::scarface
