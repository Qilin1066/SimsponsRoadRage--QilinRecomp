// Lift conventions for the exact Dark Summit XBE in game_builds.hpp.
#pragma once

#include "dark_summit_build.hpp"
#include "game.hpp"

namespace qilin::dark_summit {

// The BINK decoder and its executable blitter sections.
inline constexpr game::Range kBinkCode = {0x19A6E0, 0x1B2FCC};
inline constexpr std::string_view kBinkDataSection = "BINKDATA";
inline const std::vector<game::Range> kLibraries = {kBinkCode};

inline const std::vector<uint32_t> kLiftedLibraryFunctions = {
    kD3dFreeFrameBuffers,
    kD3dReleaseGuestResources, 0x161F10,  // final guest resource release and pending-report query
    0x15C7B0,  // CRT initializer: copies D3D constants
    0x1B423E,  // CRT initializer: fills the memory-unit dispatch table from a kernel thunk
    0x168920,  // reports the single supported adapter mode
    0x168930,  // checks the adapter and device type before copying the capability table
    0x15AF40,  // copies the capability table from guest memory
    0x15B000,  // reads the current gamma ramp after device creation
    0x15AF60,  // reads the device's creation parameters
    0x168960,  // checks format support from the SDK's format table
    0x166920,  // allocates a vertex buffer through the Xbox kernel
    0x1668B0,  // allocates an index-buffer resource
    0x160CB0,  // releases a resource and invokes the lifted destructor
    0x15B210,  // reads the viewport used by graphics startup
    0x15B1E0,  // copies a transform from the device
    0x15B230, 0x15B260,  // stores the front and back materials
    0x15BA70,  // returns a back-buffer resource and increments its reference
    0x15B290, 0x15BEC0, 0x15C0A0, 0x15EDC0, 0x15ED10,  // light records, enabled list and attenuation
    0x15EC30, 0x15ED80, 0x160D80, 0x160D90, 0x160DF0,  // spotlight falloff and its x87 helpers
    0x15B030, 0x15B060, 0x15B090, 0x15D650,  // allocates 2D, volume and cube textures through the Xbox kernel
    0x15B0C0, 0x15D7E0,  // creates a standalone image surface
    0x1669E0,  // allocates a palette resource
    0x1668F0, 0x15FA90, 0x15C310,  // palette lock, fence check and stage binding
    // Texture and surface queries, plus CPU locks of their memory.
    0x15D530, 0x15D710, 0x161240, 0x160AB0, 0x1610F0,
    0x15D590, 0x15D730, 0x1615A0, 0x161370, 0x160B40,
    0x15D540, 0x15D750,  // returns a surface for a texture level
    0x15D5C0, 0x15D620,  // returns or locks a cube-map face surface
    0x15D630, 0x161300, 0x15D640, 0x161640,  // volume level query and CPU lock
    // Shader descriptors, vertex streams, indices and texture bindings.
    0x15CCE0, 0x15CA40, 0x15CBE0, 0x15CE20, 0x15C3A0, 0x15C190, 0x15E340,
    0x175C00, 0x175C50, 0x175C70,  // creates, releases and binds pixel shaders
    0x15D320,  // updates the vertex constant shadow read by the renderer
    // XAudioCalculatePitch and its x87 save/restore helpers.
    0x1838CC, 0x183862, 0x180361, 0x180397,
    // Spatial voice calculation, Doppler pitch and the full HRTF lookup.
    0x181C7C, 0x180450, 0x1803D1, 0x182165,
    0x180263, 0x180279, 0x1802C9, 0x1802F0,
    0x1808FB, 0x180952, 0x180B44, 0x180BDB, 0x180C7E, 0x180D31, 0x180ECB, 0x180F73,
    0x18210D, 0x18214F, 0x1825C9, 0x182740,
    // PDDI texture upload and readback, with their memory-only XGraphics helpers.
    0x199613, 0x1986C0, 0x1986DF, 0x198740, 0x198769, 0x1987BB, 0x1987C7,
    0x19883B, 0x19893B, 0x198A39, 0x198E1D, 0x198F1F, 0x1990C7, 0x1991CD,
    0x199365, 0x19945B,
    0x199D64, 0x19A47B,  // XGUnswizzleRect and XGSwizzleBox
    0x198792, 0x198B32, 0x198C15, 0x198D27, 0x198E9E, 0x198FF3,
    0x19914A, 0x199299, 0x1993E0, 0x199537,
    // Callback entries stored by the property dispatch table initializer.
    0x09E520, 0x146A50,
    // Secondary branches of the animation name selector at 0x1C2F0.
    0x1C436, 0x1C44D, 0x1C4E9, 0x1C500,
    // Alternate event dispatch after the caller has saved registers and reserved its locals.
    0x29F42,
    // The CRT's x87 remainder and special-value handlers in the fmod table at 0x20E5D4.
    0x1332FC, 0x1363D0, 0x136409, 0x136433, 0x136472,
    // Device bring-up and its memory-side helpers. The renderer handles
    // hardware-facing operations reached by these routines.
    kD3dInitialMethods, kD3dInitFrameBuffers, kD3dDefaultState, kD3dSetVertexShader, kD3dSetRenderTarget,
    0x15FAD0, 0x15B0D0, 0x15C760, 0x15D940, 0x15E250, 0x15B450, 0x15D7B0,
    0x160C70, 0x160E10, 0x160F20, 0x1616E0, 0x15C7E0, 0x15CEB0, 0x15CF10,
    0x15D0D0, 0x15E390, 0x15BD60, 0x15DD70, 0x15E570, 0x160C30, 0x160D00,
    0x160D70, 0x160F60, 0x161080, 0x15CF90, 0x15D9A0, 0x15D910, 0x15E040,
    0x15E1D0, 0x15E210, 0x15E160, 0x160E00, 0x15C920, 0x15C9D0, 0x15C5C0,
    0x160B50, 0x15F3C0, 0x15EB30, 0x160A60, 0x15E5D0,
    // SetRenderStateNotInline reads these entries from its table in D3D.
    0x15D8E0, 0x15DFF0, 0x15DB60, 0x15DED0, 0x15DF20, 0x15DF80, 0x15DC60,
    0x15E6A0, 0x15E740, 0x15E7D0, 0x15DC20, 0x15DBB0, 0x15DCA0, 0x15DDF0,
    0x15DE70, 0x15DAE0, 0x15E9B0, 0x15EA10, 0x15D880, 0x15D8B0, 0x15DB20,
    0x15DD00, 0x15E840, 0x15E870, 0x15E8E0, 0x15E950, 0x15E970, 0x15E990,
};

inline const std::vector<game::Replaced> kNative = {
    {0x168130, "DrawRectPatch evaluates the SDK control grid and draws its tessellated mesh"},
    {0x1688E0, "DeletePatch removes the runtime's rectangular patch cache entry"},
    {kOutputDebugString, "OutputDebugStringA uses the Xbox debugger interrupt"},
    {kBinkMmxProbe, "Bink probes the Xbox's MMX capability"},
    {kD3dCreateDevice, "creates the shared Vulkan device"},
    {kD3dReset, "rebuilds the implicit presentation surfaces"},
    {kD3dRelease, "releases the renderer and guest resources on the last device reference"},
    {kD3dClear, "clears the renderer's surfaces"},
    {kD3dSetTile, "NV2A surface tiling"},
    {kD3dMakeSpace, "reserves space in the push-buffer sink"},
    {kD3dMakeRequestedSpace, "reserves a specified amount of push-buffer space"},
    {kD3dKickOff, "submits queued NV2A commands"},
    {kD3dKickOffAndWait, "waits for the NV2A command queue"},
    {kD3dBlockOnTime, "waits on an NV2A fence"},
    {kD3dVertexBufferLock, "returns the guest vertex-buffer address and tracks CPU writes"},
    {kD3dSwap, "presents the renderer image and rotates guest framebuffer memory"},
    {kD3dSetGammaRamp, "applies the display gamma ramp in the renderer"},
    {kD3dSetFlickerFilter, "sets an analog TV encoder filter"},
    {kD3dSetSoftDisplayFilter, "sets an analog TV encoder filter"},
    {kD3dBlockOnResource, "synchronizes guest access to renderer-owned resources"},
    {kD3dDrawVertices, "submits a Vulkan draw using the title's vertex and render state"},
    {kD3dDrawIndexed, "submits an indexed Vulkan draw"},
    {kD3dBeginVisibilityTest, "begins a renderer occlusion query"},
    {kD3dEndVisibilityTest, "closes, indexes and submits a renderer occlusion query"},
    {kD3dGetVisibilityTestResult, "polls an indexed renderer occlusion result"},
    {kD3dBlockUntilVerticalBlank, "waits for the next host-clock vertical blank"},
};

inline const std::vector<uint32_t> kSecondaryEntries = {0x13640B};  // the fmod table also enters 0x136409 after FXCH

inline Conventions conventions() {
    Conventions c;
    c.before_entry = {kOpeningScreenUpdate};
    constexpr uint8_t ZF = 8;
    // The x87 argument readers report a non-finite operand in ZF. The
    // CRT's wrappers pass the flag directly to the shared math bodies.
    c.flags_out = {{0x136531, ZF}, {0x136574, ZF}};
    c.flags_in = {{0x133135, ZF}, {0x135399, ZF}};
    c.stack_glue = {
        // Tail blocks reached in the enclosing game's frame.
        0x18394, 0x27FC8, 0x29EFD, 0x29F42, 0xB617F, 0x13002D,
        // Secondary entries reached from a different part of the same epilogue.
        0x1839E, 0x29F71, 0xB61DA, 0x1344F8,
        // Exception-frame teardown and __finally transfer.
        0x134405, 0x1359B6, 0x14BDDC,
        // strchr's shared exit, then the CRT's x87 control-word restoring exits.
        0x135DF0, 0x13658A, 0x136597, 0x1365D5,
        // The x87 range error path discards the helper's return address.
        0x1383E0,
    };
    c.returns_past_caller = {0x13842E};
    return c;
}

}  // namespace qilin::dark_summit
