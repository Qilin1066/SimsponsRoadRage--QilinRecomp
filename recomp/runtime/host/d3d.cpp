// Direct3D 8 (the XDK's D3D8, build 4034) over the Vulkan renderer
// (recomp/runtime/gfx). Seeded from the Barbie recomp's (XDK 5558, itself
// from Ghoulies'), whose design it keeps; docs/graphics.md describes it for
// this game. Every address and offset here is this build's.
//
// Two kinds of D3D code run here:
// - Lifted (game.hpp, kLiftedLibraryFunctions, the "d3d:" block): the state
//   setters (render and texture-stage state, transforms, viewport, material,
//   lights, textures, palettes, streams, indices, shaders, render target),
//   resource creation and description, the device's default state. They are
//   memory only: they keep D3D's state where D3D keeps it (the device object
//   at 0x175A50, D3D_g_RenderState at 0x178AC0 and the tables around it,
//   which the game also writes inline), and write GPU methods into a push
//   buffer nothing reads (the sink below).
// - Native (this file): what waits for or talks to the GPU or the display.
//   The device's creation, MakeSpace and the waits (fences, kick-offs,
//   blocks on resources), the draws, clears, copies and Swap, which read
//   D3D's state where the lifted setters left it and turn it into Vulkan.
//
// A D3D function that is neither lifted nor replaced stops the runtime when
// the game first calls it (host.cpp's call_unlifted names it), and anything
// not modelled yet in a replaced one (a Swap flag, a partial colour clear)
// stops it with its name.
#include <bit>
#include <cmath>
#if defined(_MSC_VER) && defined(_M_X64)
#include <xmmintrin.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <unordered_map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "start_steps.hpp"
#include "audio_out.hpp"
#include "capture.hpp"
#include "hud_placement.hpp"
#include "multisample_scale.hpp"
#include "scene_motion.hpp"
#include "file_store.hpp"
#include "build.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "device_lost.hpp"
#include "gfx.hpp"
#include "held_save.hpp"
#include "nv2a_shaders.hpp"
#include "rect_patch.hpp"
#include "spirv.hpp"
#include "texture.hpp"
#include "vsh.hpp"
#include "clock.hpp"
#include "time.hpp"
#include "host.hpp"
#include "build_line.hpp"
#include "stop_notice.hpp"
#include "profiler.hpp"
#include "dark_summit_build.hpp"
#include "road_rage_e3_build.hpp"
#include "road_rage_pages.hpp"
#include "../platform/power_saving.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "scarface_build.hpp"
#include "qilin/host/thread_priority.hpp"
#include "sched.hpp"
#include "start_up.hpp"
#include "surface_memory.hpp"
#include "texcoord_routes.hpp"
#include "picture_rate.hpp"
#include "window.hpp"
#include "input.hpp"
#include "held_back.hpp"
#include "menu.hpp"
#include "path.hpp"
#include "settings.hpp"
#include "strf.hpp"
#include "flat_shape.hpp"
#include "texture_packs.hpp"
#include "log.hpp"
#if defined(QILIN_IOS)
#include "ios.hpp"
#endif

namespace qilin::host {

namespace {

// ---------------------------------------------------------------- guest layout
// D3D's globals.
// The SDK's device and state globals have different addresses in each XBE.
struct DeviceTeardown {
    uint32_t resources, device_bytes, hardware_aperture, report_0, report_1, private_data;
};

struct D3dAddresses {
    uint32_t device, global_device, global_device_copy;
    uint32_t push_buffer_size, kickoff_size, device_made, dirty_flags, fixed_function_shader;
    uint32_t initial_methods, init_frame_buffers, default_state, set_vertex_shader, set_render_target;
    uint32_t streams, texture_states, render_states;
    uint32_t fog_flat, fog_exp, fog_exp2;
    uint32_t passthrough_no_fog, passthrough_ortho, passthrough_perspective;
    bool newer_device = false;
    uint32_t vblank_callback_offset = 0, known_vblank_callback = 0;
    uint32_t free_frame_buffers;
    DeviceTeardown teardown;
    std::array<uint32_t, 3> resource_calls;  // returns from destroy, Lock2D, Lock3D
};

// Road Rage's. D3D's pointer to its device, its dirty flags and its stream,
// texture-stage and render-state tables are what register_d3d finds in the
// build's XDK symbols (find_road_rage_d3d_globals); the values here are the
// USA build's (the rest still pinned: game.hpp's kRuntimePinned).
D3dAddresses kRoadRageD3d{
    0x175A50, 0x1786B0, 0x1786B4,
    0x1786BC, 0x1786B8, 0x176004, 0x1788B8, 0x178780,
    0x159110, 0x1593D0, 0x1591F0, 0x15D780, 0x15B7B0,
    0x1786C0, 0x1788C0, 0x178AC0,
    0x17557C, 0x1C1998, 0x1C1994,
    0x1749D8, 0x174928, 0x174868,
    false, 0, 0, 0x1592B0,
    {game::kD3dReleaseGuestResources, game::kD3dDeviceStorageBytes, game::kD3dHardwareApertureOffset,
     game::kD3dPendingBlankReportsOffset, game::kD3dPendingBlankReportsOffset + game::kD3dPendingBlankReportSlotBytes,
     game::kD3dPrivateDataList},
    {0x15DA92, 0x15ED16, 0x15EDBA},
};
constexpr D3dAddresses kDarkSummitD3d{
    0x177CB0, 0x17A910, 0x17A914,
    0x17AD84, 0x17AD80, 0x178264, 0x17A930, 0x177B90,
    dark_summit::kD3dInitialMethods, dark_summit::kD3dInitFrameBuffers, dark_summit::kD3dDefaultState,
    dark_summit::kD3dSetVertexShader, dark_summit::kD3dSetRenderTarget,
    0x177AD0, 0x17A938, 0x17AB38,
    0x177604, 0x1C429C, 0x1C4298,
    0x176848, 0x176798, 0x1766D8,
    false, 0, 0, dark_summit::kD3dFreeFrameBuffers,
    {dark_summit::kD3dReleaseGuestResources, dark_summit::kD3dDeviceStorageBytes, dark_summit::kD3dHardwareApertureOffset,
     dark_summit::kD3dPendingBlankReportsOffset, dark_summit::kD3dPendingBlankReportsOffset + dark_summit::kD3dPendingBlankReportSlotBytes,
     dark_summit::kD3dPrivateDataList},
    {0x160B72, 0x1615B6, 0x16165A},
};
// Road Rage's E3 2001 demo, linked with an earlier kit (XDK 3521) whose device
// object, states and shader objects are laid out differently (early_device).
constexpr D3dAddresses kRoadRageE3D3d{
    road_rage_e3::kD3dDeviceStorage, road_rage_e3::kD3dGlobalDevice, road_rage_e3::kD3dGlobalDeviceCopy,
    road_rage_e3::kD3dPushBufferSize, road_rage_e3::kD3dKickoffSize, road_rage_e3::kD3dDeviceMade,
    road_rage_e3::kD3dDirtyFlags, road_rage_e3::kD3dFixedFunctionShader,
    road_rage_e3::kD3dInitialMethods, road_rage_e3::kD3dInitFrameBuffers, road_rage_e3::kD3dDefaultState,
    road_rage_e3::kD3dSetVertexShader, road_rage_e3::kD3dSetRenderTarget,
    road_rage_e3::kD3dStreams, road_rage_e3::kD3dTextureStates, road_rage_e3::kD3dRenderStates,
    road_rage_e3::kD3dFogFlat, road_rage_e3::kD3dFogExp, road_rage_e3::kD3dFogExp2,
    road_rage_e3::kD3dPassthroughNoFog, road_rage_e3::kD3dPassthroughOrtho, road_rage_e3::kD3dPassthroughPerspective,
    false, 0, 0, road_rage_e3::kD3dFreeFrameBuffers,
    {0, road_rage_e3::kD3dDeviceBytes, road_rage_e3::kD3dHardwareApertureOffset,  // (its resources: release_early_resources)
     road_rage_e3::kD3dPendingBlankReportsOffset, road_rage_e3::kD3dPendingBlankReportsOffset + road_rage_e3::kD3dPendingBlankReportSlotBytes,
     road_rage_e3::kD3dPrivateDataList},
    {road_rage_e3::kD3dDestroyReturn, road_rage_e3::kD3dLock2dReturn, 0},
};
constexpr D3dAddresses kScarfaceD3d{
    scarface::kD3dDeviceStorage, scarface::kD3dDevicePointer, 0,
    0x33D2B4, 0x33D2B0, 0x33B458, scarface::kD3dDirtyFlags, scarface::kD3dFixedFunctionShader,
    scarface::kD3dInitialMethods, scarface::kD3dInitFrameBuffers, scarface::kD3dDefaultState,
    scarface::kD3dSetVertexShader, scarface::kD3dSetRenderTarget,
    scarface::kD3dStreams, scarface::kD3dTextureStates, scarface::kD3dRenderStates,
    scarface::kD3dFogFlat, scarface::kD3dFogExp, scarface::kD3dFogExp2,
    scarface::kD3dPassthroughNoFog, scarface::kD3dPassthroughOrtho, scarface::kD3dPassthroughPerspective,
    true,
    scarface::kD3dVerticalBlankCallbackOffset, scarface::kPddiVerticalBlankCallback,
    scarface::kD3dFreeFrameBuffers,
    {scarface::kD3dReleaseGuestResources, scarface::kD3dDeviceStorageBytes, scarface::kD3dHardwareApertureOffset,
     scarface::kD3dPendingBlankReportsOffset, scarface::kD3dPendingBlankReportsOffset + scarface::kD3dPendingBlankReportSlotBytes,
     0x339A54},
    {0x32C592, 0x332AF6, 0x332B9A},
};
constexpr D3dAddresses kHitAndRunD3d{
    hit_and_run::kD3dDeviceStorage, hit_and_run::kD3dGlobalDevice, 0,
    hit_and_run::kD3dPushBufferSize, hit_and_run::kD3dKickoffSize, hit_and_run::kD3dDeviceRefs,
    hit_and_run::kD3dDirtyFlags, hit_and_run::kD3dFixedFunctionShader,
    hit_and_run::kD3dInitialMethods, hit_and_run::kD3dInitFrameBuffers, hit_and_run::kD3dDefaultState,
    hit_and_run::kD3dSetVertexShader, hit_and_run::kD3dSetRenderTarget,
    hit_and_run::kD3dStreams, hit_and_run::kD3dTextureStates, hit_and_run::kD3dRenderStates,
    hit_and_run::kD3dFogFlat, hit_and_run::kD3dFogExp, hit_and_run::kD3dFogExp2,
    hit_and_run::kD3dPassthroughNoFog, hit_and_run::kD3dPassthroughOrtho, hit_and_run::kD3dPassthroughPerspective,
    true,
    hit_and_run::kD3dVBlankCallbackOffset, hit_and_run::kPddiVerticalBlankCallback,
    hit_and_run::kD3dFreeFrameBuffers,
    {hit_and_run::kD3dDeviceShutdown, hit_and_run::kD3dDeviceBytes, hit_and_run::kD3dDisplayApertureOffset,
     hit_and_run::kD3dDisplayPending0Offset, hit_and_run::kD3dDisplayPending1Offset, hit_and_run::kD3dPrivateDataList},
    {hit_and_run::kD3dDestroyReturn, hit_and_run::kD3dLock2dReturn, hit_and_run::kD3dLock3dReturn},
};
constexpr D3dAddresses kHitAndRunUsaD3d{
    hit_and_run_usa::kD3dDeviceStorage, hit_and_run_usa::kD3dGlobalDevice, 0,
    hit_and_run_usa::kD3dPushBufferSize, hit_and_run_usa::kD3dKickoffSize, hit_and_run_usa::kD3dDeviceRefs,
    hit_and_run_usa::kD3dDirtyFlags, hit_and_run_usa::kD3dFixedFunctionShader,
    hit_and_run_usa::kD3dInitialMethods, hit_and_run_usa::kD3dInitFrameBuffers, hit_and_run_usa::kD3dDefaultState,
    hit_and_run_usa::kD3dSetVertexShader, hit_and_run_usa::kD3dSetRenderTarget,
    hit_and_run_usa::kD3dStreams, hit_and_run_usa::kD3dTextureStates, hit_and_run_usa::kD3dRenderStates,
    hit_and_run_usa::kD3dFogFlat, hit_and_run_usa::kD3dFogExp, hit_and_run_usa::kD3dFogExp2,
    hit_and_run_usa::kD3dPassthroughNoFog, hit_and_run_usa::kD3dPassthroughOrtho, hit_and_run_usa::kD3dPassthroughPerspective,
    true,
    hit_and_run_usa::kD3dVBlankCallbackOffset, hit_and_run_usa::kPddiVerticalBlankCallback,
    hit_and_run_usa::kD3dFreeFrameBuffers,
    {hit_and_run_usa::kD3dDeviceShutdown, hit_and_run_usa::kD3dDeviceBytes, hit_and_run_usa::kD3dDisplayApertureOffset,
     hit_and_run_usa::kD3dDisplayPending0Offset, hit_and_run_usa::kD3dDisplayPending1Offset, hit_and_run_usa::kD3dPrivateDataList},
    {hit_and_run_usa::kD3dDestroyReturn, hit_and_run_usa::kD3dLock2dReturn, hit_and_run_usa::kD3dLock3dReturn},
};
namespace crash_d3d = crash_tag_team_racing;
constexpr D3dAddresses kCrashD3d{
    crash_d3d::kD3dDeviceStorage, crash_d3d::kD3dDevicePointer, 0,
    crash_d3d::kD3dPushBufferSize, crash_d3d::kD3dKickoffSize, crash_d3d::kD3dDeviceMade,
    crash_d3d::kD3dDirtyFlags, crash_d3d::kD3dFixedFunctionShader,
    crash_d3d::kD3dInitialMethods, crash_d3d::kD3dInitFrameBuffers, crash_d3d::kD3dDefaultState,
    crash_d3d::kD3dSetVertexShader, crash_d3d::kD3dSetRenderTarget,
    crash_d3d::kD3dStreams, crash_d3d::kD3dTextureStates, crash_d3d::kD3dRenderStates,
    crash_d3d::kD3dFogFlat, crash_d3d::kD3dFogExp, crash_d3d::kD3dFogExp2,
    crash_d3d::kD3dPassthroughNoFog, crash_d3d::kD3dPassthroughOrtho, crash_d3d::kD3dPassthroughPerspective,
    true,
    crash_d3d::kD3dVerticalBlankCallbackOffset, crash_d3d::kPddiVerticalBlankCallback,
    crash_d3d::kD3dFreeFrameBuffers,
    {crash_d3d::kD3dDestroyDevice, crash_d3d::kD3dDeviceBytes, crash_d3d::kD3dDisplayStateOffset, 0x1D9C, 0x1DA8, 0x25CD04},
    {0x24F762, 0x255DA6, 0x255E4A},
};

const D3dAddresses* g_d3d_addresses = &kRoadRageD3d;
uint32_t device_storage() { return g_d3d_addresses->device; }
// Either release of Hit & Run.
bool is_hit_and_run_d3d() { return g_d3d_addresses == &kHitAndRunD3d || g_d3d_addresses == &kHitAndRunUsaD3d; }
// The alpha kit's Direct3D (XDK 3521).
bool early_device() { return g_d3d_addresses == &kRoadRageE3D3d; }
bool is_road_rage_d3d() { return g_d3d_addresses == &kRoadRageD3d || early_device(); }


// Fields of the device object (CDevice), as this build's code uses them.
constexpr uint32_t kDevFlags = 0x08;  // 0x10 recording; 0x02 the projection has no perspective; 0x800 drawn; 0x4000 copy swap; 0x8000 half-pixel offset
constexpr uint32_t kDevIndexBase = 0x1C, kDevVertexBase = 0x20;  // SetIndices' base vertex; the one the last draw sent
constexpr uint32_t kDevPixelShader = 0x4E8;  // the handle; +0x4EC: the shader has its own final combiner
constexpr uint32_t kDevVertexShader = 0x4F8;  // the shader object; +0x4FC the handle (or FVF); +0x500 the program's first slot
constexpr uint32_t kDevEnabledLights = 0x510;  // the enabled lights' records, linked through +0x8C (D3DLIGHT8 first)
constexpr uint32_t kDevRefs = 0x5B4;           // the device's reference count
constexpr uint32_t kDevWScale = 0x5C0, kDevZScale = 0x5C4;  // 1/w-buffer range; the depth buffer's largest value
constexpr uint32_t kDevSampleScale = 0x5CC;    // the multisample scale across and down (floats)
constexpr uint32_t kDevTransforms = 0x8D0;     // D3DTS_* matrices, 64 bytes each
constexpr uint32_t kDevViewport = 0xB50;       // X, Y, Width, Height, MinZ, MaxZ
constexpr uint32_t kDevScreenOffset = 0xB68;   // SetScreenSpaceOffset's x and y, with the pixel-centre bias
constexpr uint32_t kDevMaterial = 0xB70, kDevBackMaterial = 0xBB4;  // D3DMATERIAL8 each
constexpr uint32_t kDevTextures = 0xBF8, kDevPalettes = 0xC08;      // four stages
constexpr uint32_t kDevVsConstants = 0xD18;    // shadow of the vertex constants, 16 bytes a register (-96 to 95)
constexpr uint32_t kDevVsProgram = 0x1918;     // shadow of the GPU's 136 program slots
constexpr uint32_t kDevRenderTarget = 0x21F0, kDevDepth = 0x21F4;
constexpr uint32_t kDevFrameBufferCount = 0x21F8, kDevFrameBuffers = 0x21FC;  // back buffer, front buffer, (next)
constexpr uint32_t kDevAutoDepth = 0x2208;
constexpr uint32_t kDevGammaRamps = 0x25F8, kDevGammaPending = 0x2BF8, kDevGammaCurrent = 0x2C00;  // two ramps of 0x300 bytes
constexpr uint32_t kDevSwaps = 0x2C38;

struct BootFields {
    uint32_t refs, vs, buffer_count, buffers, auto_depth, gamma_ramps, gamma_current, initial_dirty;
    uint32_t render_target, render_depth, viewport, gamma_pending, swap_count;
};
constexpr BootFields kDefaultBootFields{
    kDevRefs, kDevVertexShader, kDevFrameBufferCount, kDevFrameBuffers, kDevAutoDepth, kDevGammaRamps, kDevGammaCurrent, 0x7F7F,
    kDevRenderTarget, kDevDepth, kDevViewport, kDevGammaPending, kDevSwaps};
constexpr BootFields kNewerBootFields{
    0x938, 0x794, 0x1A10, 0x1A14, 0x1A20, 0x1E04, 0x240C, 0xFF7F7F, 0x1A04, 0x1A08, 0xEE0,
    scarface::kD3dGammaPendingOffset, scarface::kD3dSwapCountOffset};
constexpr BootFields kHitAndRunBootFields{
    hit_and_run::kD3dRefsOffset, hit_and_run::kD3dVertexShaderOffset, hit_and_run::kD3dFrameBufferCountOffset,
    hit_and_run::kD3dFrameBuffersOffset, hit_and_run::kD3dAutoDepthOffset, hit_and_run::kD3dGammaRampsOffset,
    hit_and_run::kD3dGammaCurrentOffset, hit_and_run::kD3dInitialDirtyMask, hit_and_run::kD3dRenderTargetOffset,
    hit_and_run::kD3dRenderDepthOffset, hit_and_run::kD3dViewportOffset, hit_and_run::kD3dGammaPendingOffset, hit_and_run::kD3dSwapCountOffset};
constexpr BootFields kHitAndRunUsaBootFields{
    hit_and_run_usa::kD3dRefsOffset, hit_and_run_usa::kD3dVertexShaderOffset, hit_and_run_usa::kD3dFrameBufferCountOffset,
    hit_and_run_usa::kD3dFrameBuffersOffset, hit_and_run_usa::kD3dAutoDepthOffset, hit_and_run_usa::kD3dGammaRampsOffset,
    hit_and_run_usa::kD3dGammaCurrentOffset, hit_and_run_usa::kD3dInitialDirtyMask, hit_and_run_usa::kD3dRenderTargetOffset,
    hit_and_run_usa::kD3dRenderDepthOffset, hit_and_run_usa::kD3dViewportOffset, hit_and_run_usa::kD3dGammaPendingOffset, hit_and_run_usa::kD3dSwapCountOffset};
constexpr BootFields kEarlyBootFields{
    road_rage_e3::kD3dRefsOffset, road_rage_e3::kD3dVertexShaderOffset, road_rage_e3::kD3dFrameBufferCountOffset,
    road_rage_e3::kD3dFrameBuffersOffset, road_rage_e3::kD3dAutoDepthOffset, road_rage_e3::kD3dGammaRampsOffset,
    road_rage_e3::kD3dGammaCurrentOffset, 0x7FF, road_rage_e3::kD3dRenderTargetOffset,
    road_rage_e3::kD3dRenderDepthOffset, road_rage_e3::kD3dViewportOffset, road_rage_e3::kD3dGammaPendingOffset, road_rage_e3::kD3dSwapCountOffset};
const BootFields& boot_fields() {
    if (early_device()) return kEarlyBootFields;
    if (g_d3d_addresses == &kHitAndRunD3d) return kHitAndRunBootFields;
    if (g_d3d_addresses == &kHitAndRunUsaD3d) return kHitAndRunUsaBootFields;
    return g_d3d_addresses->newer_device ? kNewerBootFields : kDefaultBootFields;
}

// Where the device's flags are: the same bits in either kit.
uint32_t device_flags() { return device_storage() + (early_device() ? road_rage_e3::kD3dFlagsOffset : kDevFlags); }

// D3DPRESENT_PARAMETERS: the alpha kit's has a word more before the
// multisample type, and no surfaces of the game's own after the interval.
struct PresentFields {
    uint32_t multisample, swap_effect, auto_depth, depth_format, interval;
};
const PresentFields& present_fields() {
    static constexpr PresentFields kPresent{16, 20, 32, 36, 48}, kEarlyPresent{20, 24, 36, 40, 52};
    return early_device() ? kEarlyPresent : kPresent;
}

// A vertex shader object's flags and attributes ({stream, offset, format}).
bool has_vertex_program(uint32_t shader_flags) { return shader_flags & (early_device() ? road_rage_e3::kD3dShaderProgram : 0x10u); }

constexpr uint32_t kFmtR5G6B5 = 0x05, kFmtLinR5G6B5 = 0x11,
                   kFmtA8R8G8B8 = 0x06, kFmtX8R8G8B8 = 0x07, kFmtLinA8R8G8B8 = 0x12, kFmtLinX8R8G8B8 = 0x1E,
                   kFmtD24S8 = 0x2A, kFmtD16 = 0x2C, kFmtLinD24S8 = 0x2E, kFmtLinD16 = 0x30;
constexpr bool is_rgb565(uint32_t format) { return format == kFmtR5G6B5 || format == kFmtLinR5G6B5; }
constexpr uint32_t kTypeVertexBuffer = 0, kTypeTexture = 0x40000, kTypeSurface = 0x50000, kTypeMask = 0x70000;

// D3DCLEAR
constexpr uint32_t kClearTarget = 0xF0, kClearZBuffer = 0x01, kClearStencil = 0x02;
// The write tracking's pages (Device::Tracking): 4 KB, the console's.
constexpr uint32_t kTrackPageBits = 12;

rt::Mem mem(const rt::Context& c) { return rt::Mem{c.mem, c.mem_size}; }
uint32_t ld(const rt::Context& c, uint32_t a) { return rt::ld32(mem(c), a, 0); }
void st(const rt::Context& c, uint32_t a, uint32_t v) { rt::st32(mem(c), a, v, 0); }

[[noreturn]] void unmodelled(const char* fn, const std::string& what) {
    static std::string why;
    why = strf("%s: %s isn't modelled yet", fn, what.c_str());
    rt::trap(0, why.c_str());
}

// ---------------------------------------------------------------- device state
// The hash for the maps a draw looks things up in: their keys are hashes
// or addresses, so one multiply mixes them enough (the standard library's
// std::hash for integers is a byte-at-a-time FNV in one of them).
struct KeyHash {
    size_t operator()(uint64_t k) const {
        k = (k ^ (k >> 32)) * 0xFF51AFD7ED558CCDull;
        return size_t(k ^ (k >> 29));
    }
};

// The cache line at p asked for ahead of its use. Any address will do, null
// or freed memory's too: a prefetch reads nothing and never faults.
inline void prefetch([[maybe_unused]] const void* p) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(p);
#elif defined(_M_X64)
    _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#endif
}

// A small direct-mapped table in front of a node-based map: a key's entry
// found again without walking the map's bucket and list (a draw looks up
// each texture and vertex run; the map is a few cache misses a time). The
// map's entries mustn't move while they're here: clear() when any is erased.
template <class V, size_t N = 256>
struct FrontCache {
    struct Slot {
        uint64_t key = 0;
        V* value = nullptr;
    };
    std::array<Slot, N> slots{};
    template <class Map>
    V& get(Map& map, uint64_t key) {
        Slot& s = slots[KeyHash{}(key) & (N - 1)];
        if (s.value && s.key == key) return *s.value;
        V& v = map[key];
        s.key = key, s.value = &v;
        return v;
    }
    // The value under `key`, or null: nothing added.
    template <class Map>
    V* find(Map& map, uint64_t key) {
        Slot& s = slots[KeyHash{}(key) & (N - 1)];
        if (s.value && s.key == key) return s.value;
        const auto it = map.find(key);
        if (it == map.end()) return nullptr;
        s.key = key, s.value = &it->second;
        return s.value;
    }
    void prefetch(uint64_t key) const { host::prefetch(&slots[KeyHash{}(key) & (N - 1)]); }
    void clear() { slots.fill({}); }
};

// Each hardware vertex attribute is stored as a vec4. An attribute can
// also be constant for the draw or backed by the renderer's vertex arena.
struct Vertices {
    uint32_t count = 0, mask = 0;
    std::vector<float> attr[16];
    uint32_t arena[16];
    uint32_t constant = 0;
    Vertices() { std::fill_n(arena, 16, gfx::DrawCmd::kNoArena); }
};

struct RectPatch {
    gfx::rect_patch::Basis basis{};
    uint32_t order = 0, width = 0, height = 0;
    std::array<std::vector<gfx::rect_patch::Vec4>, 16> control;
    std::array<uint8_t, 16> generated{}, source{};
    std::array<float, 4> segments{};
    bool fractional = false;
    Vertices vertices;
    std::vector<uint32_t> indices;
};

struct Device {
    const uint64_t serial = [] { static std::atomic<uint64_t> made{0}; return ++made; }();  // tells a new Device from one gone at the same address
    std::unique_ptr<gfx::Renderer> renderer;
    std::unique_ptr<ui::Menu> menu;  // the settings menu, once the window has shown a frame
    gfx::Picture picture;            // how frames are shown (the settings)
    bool settings_changed = false;   // by the menu, since the last frame
    // A movie's frame (show_movie_shape): this frame's draws, and a copy of
    // a whole picture from the CPU's memory into the back buffer.
    bool frame_drew = false, frame_copied_whole = false;
    bool movie_shape = false;        // the frame shown is a movie's, at 4:3
    bool frame_cleared = false;      // the game has cleared the colours in this frame
    float aspect = 0;                // the shape the game draws for and frames are shown at (0: not yet set)
    D3dConfig config;
    uint32_t width = 0, height = 0, interval = 1;
    // The game's multisample type's sample grid (across, down): the console's
    // frame buffers hold that many samples a pixel, and the game addresses
    // their memory in samples (CopyRects into the back buffer). 1, 1 without.
    uint32_t samples_x = 1, samples_y = 1;
    // The frame rate (the settings'): original (the game's interval) and 60
    // keep the console's vblank clock; display and unlimited pace frames by
    // the display (frame_pacing).
    platform::Settings::FrameRate frame_rate = platform::Settings::FrameRate::Original;
    uint32_t frame_rate_limit = 0;  // with FrameRate::Limit
    ui::ResolutionEase ease;       // the automatic resolution lowered on a card that can't keep up
    uint32_t eased_from = 0;       // the lines it began from (update_aspect)
    ui::HeldBackWatch held_back;  // what holds the frame rate back, for the counter (long_frames)
    double paced_ms = 0;          // the last frame's wait for its time (frame_pacing)
    bool saves_power = false;       // the phone saves its battery, as last looked at (Window::saves_power)
    std::chrono::steady_clock::time_point next_frame{};    // the next frame's time, pacing without vsync
    std::chrono::steady_clock::time_point last_refresh{};  // when the last early acquire returned (the display's refresh)
    std::chrono::steady_clock::time_point last_shown{};    // the last Swap's present (the frame rate counter)
    bool loading = false;  // a loading screen, paced by its work (hit_and_run_loading, road_rage_loading)
    uint32_t draws = 0;           // since the last Swap
    road_rage::LoadingPage loading_page;
    uint32_t loading_frames = 0;  // Road Rage's so far, and since when
    std::chrono::steady_clock::time_point loading_from{};
    bool menu_pause = false;  // the clocks and the sound stand still for the settings menu
    std::chrono::steady_clock::time_point loading_shown{};  // when one of its frames was last presented
    // The flat draws' extents in the frame buffer (x0, x1, y0, y1, the
    // game's pixels), this frame's and the last's: a line of text the game
    // draws in pieces moves as one when the HUD is re-anchored.
    std::vector<std::array<float, 4>> flat_now, flat_before, flat_earlier;
    // flat_before without the destination's picture, and that picture's
    // pieces (Road Rage's custom HUD placement).
    std::vector<hud::Rect> flat_hud, flat_picture;
    mutable std::array<hud::SteadyEdges, 3> steady_edges;  // the custom HUD's corners: the whole frame's, and each player's view's
    // Road Rage's two-player races draw in two half-frame viewports, which
    // nothing else of the game does (0x69B80): this frame, and the last.
    hud::Split split_now = hud::Split::None, split_before = hud::Split::None;
    hud::Split split() const { return split_now != hud::Split::None ? split_now : split_before; }
    // Flat draws as wide as the frame (0.9 of it) that don't reach both its
    // edges, this frame's and the last's: a picture drawn in one (the race's
    // GAME OVER bar with its sign and plug), which the pieces drawn on it
    // stay with.
    std::vector<std::array<float, 4>> wide_now, wide_before;
    // A flat draw in a viewport of its own (the race's map) this frame, and
    // the last: without one, the frame is the front end's (flat placement).
    bool race_now = false, race_before = false;
    // Whether any 2D was placed as the race's HUD, this frame and the last.
    bool race_hud_now = false, race_hud_before = false;
    std::optional<hud::Rect> hud_minimap;
    // Hit & Run's mission card, this frame's and the last's (hud::mission_card).
    std::optional<hud::Rect> card_now, card_before;
    uint32_t inset_noted = UINT32_MAX;  // the frame (swaps) whose map viewport is in flat_now (Road Rage)
    std::vector<uint32_t> frame_buffers;  // guest surfaces; frame_buffers[i] is the renderer's buffer i
    bool supplied_frames = false;
    gfx::Image frame_copy_pixels;  // reused for CPU-backed CopyRects uploads
    bool copy_swap = false;  // the guest keeps distinct front and back surfaces
    // Frame buffers the CPU locked (cpu_frames below): the renderer's
    // buffer index and the hash of guest memory as the image was copied there.
    struct CpuFrame {
        uint32_t index;
        uint64_t hash;
    };
    std::vector<CpuFrame> cpu_frames;
    std::optional<uint64_t> supplied_depth_hash;
    std::chrono::steady_clock::time_point cpu_frames_checked;
    uint32_t depth = 0;  // the device's own depth-stencil surface, or 0
    uint32_t vblanks = 0, swaps = 0;
    // Swaps a second, measured each second (measure_swap_rate), for ages
    // given in frames at 60 a second (swaps_for).
    float swaps_a_second = 60;
    std::chrono::steady_clock::time_point rate_from{};
    uint32_t rate_from_swap = 0;
    // FSR 3 (Picture::fsr3, docs/graphics.md "FSR 3"): this frame's 3D draws
    // into the back buffer, each projection to the screen, and last frame's,
    // for the lens and the reprojection (scene_motion.hpp); whether a 3D draw
    // came yet, and whether the scene was ended (the HUD's first draw).
    struct Scene {
        struct Seen {
            uint32_t draws = 0;
            scene_motion::Mat clip{}, screen{};
        };
        std::unordered_map<uint64_t, Seen> cameras;  // this frame's camera matrices (with the screen's), by their floats
        scene_motion::Mat before{};                  // last frame's camera's screen matrix
        bool had = false;                            // last frame had one
        float width = 640, height = 480;             // the back buffer's, the game's pixels
        bool drawn = false, ended = false;
        // Things that move on their own (DrawCmd::vs_uniforms_before): each
        // 3D draw's vertex uniforms, this frame's and last frame's, by the
        // draw (its program, primitive, vertices, indices and first texture,
        // and how many such came before it this frame).
        struct Object {
            std::vector<float> now, before;
            uint32_t swap = ~0u;  // d.swaps when `now` was written
        };
        std::unordered_map<uint64_t, Object> objects;
        std::unordered_map<uint64_t, uint32_t> occurrences;               // this frame's, by the draw
        struct Masks {
            std::array<uint64_t, 4> compared{}, read{};  // the vec4s compared (its position's), and kept (all it reads)
        };
        std::unordered_map<uint64_t, Masks> masks;  // by program
        uint32_t swept = 0;                                              // d.swaps at the last sweep of objects
        uint32_t moved = 0;                                              // this frame's draws that moved on their own
    } scene;
    uint32_t vblank_callback_tick = 0;
    struct DarkDisplay {
        uint32_t submitted = 0, displayed = 0, last_flip = 0;
    } dark_display;
    uint64_t frames_shown = 0;  // presented by Swap (--dump-frames, --frames)
    uint64_t slept_seen = 0;    // host::times_slept at the last Swap
    // Bumped whenever the CPU may have changed a resource's memory: a lock
    // or a destroy (both reach D3D_BlockOnResource), or a CopyRects. A
    // render target's memory is compared again only after one of these,
    // or once a frame (as textures are).
    uint32_t memory_epoch = 0;
    std::chrono::steady_clock::time_point frame_began{};  // for the long-frame log
    std::chrono::steady_clock::duration frame_capture{};
    mutable std::chrono::steady_clock::time_point epoch, clock_read;  // vblank 0; the last look at the clock (vblanks_elapsed)
    uint8_t gamma[3][256];
    uint32_t push_sink = 0;  // where D3D's own code (the lifted setters) writes GPU methods; never read
    // The GPU's vertex attribute registers, which a draw reads for an
    // attribute its vertices lack: SetVertexShader sets the colour ones for
    // a fixed-function shader (absent_colour_registers).
    float attribute_values[16][4] = {};
    uint32_t attributes_written = 0;
    uint32_t immediate_primitive = 0;
    Vertices immediate_vertices;
    std::array<uint32_t, 16> immediate_filled{};  // the vertices each register is written out for (fill_immediate_attribute)
    std::unordered_map<uint32_t, RectPatch> rect_patches;
    // Shaders made so far, by key, and textures uploaded, by their header and address.
    std::unordered_map<uint64_t, std::vector<uint32_t>, KeyHash> shaders;
    // What each was made from, for the renderer's pipeline library (gfx::DrawCmd::vs_program).
    std::unordered_map<uint64_t, gfx::vsh::Program, KeyHash> vs_programs;
    std::unordered_map<uint64_t, gfx::nv2a::CombinerSetup, KeyHash> fs_setups;
    // Programs that place vertices by one matrix, oPos = (v0·c[n], …, v0·c[n+3])
    // as the first four instructions: n (0-191), or -1.
    std::unordered_map<uint64_t, int, KeyHash> position_matrix;
    // Programs that take the eye position to clip space by four constants
    // in a row (the projection: camera_matrix_of): the first, or -1.
    std::unordered_map<uint64_t, int, KeyHash> camera_matrix;
    // The last draw's vertex program, which most draws share with the one
    // before, and the last few combiner set-ups (draws alternate between a
    // handful): looked up, and the combiners hashed, only when they're new.
    // The maps' entries are never erased, so the pointers hold.
    // The runs of the program's constants (vec4s 0-191) its instructions
    // read, {first, count} (constant_runs): only those are copied from
    // D3D's shadow for a draw. By the program's key, never erased.
    using ConstantRuns = std::vector<std::array<uint8_t, 2>>;
    std::unordered_map<uint64_t, ConstantRuns, KeyHash> constant_runs;
    struct LastVs {
        uint64_t key = 0;
        const std::vector<uint32_t>* code = nullptr;  // null: none yet
        const gfx::vsh::Program* program = nullptr;
        const ConstantRuns* runs = nullptr;
        const int* position = nullptr;  // its entry in position_matrix, if it has one
    } last_vs;
    // The guest can write the shader shadow directly. Compare the selected
    // program's bytes before reusing its hash, including its FINAL bit.
    static constexpr uint32_t kVertexSlots = 136;
    struct VertexMicrocode {
        std::array<uint32_t, 1 + 4 * kVertexSlots> words{};
        uint32_t start = kVertexSlots;
        uint32_t slots = 0;
        uint64_t hash = 0;
    } vertex_microcode;
    struct CompositeConstants {
        std::array<float, 16> world{}, view{}, projection{};
        std::array<float, 32> uniforms{};
        bool valid = false;
    } composite;
    struct RecentFs {
        gfx::nv2a::CombinerSetup setup{};
        uint64_t key = 0;
        const std::vector<uint32_t>* code = nullptr;  // null: none yet
        const gfx::nv2a::CombinerSetup* made_from = nullptr;
    };
    std::array<RecentFs, 8> recent_fs;
    uint32_t recent_fs_next = 0;  // the entry replaced next
    struct CachedTexture {
        uint32_t id = 0;
        std::vector<uint8_t> texels;  // the guest's texels when uploaded, compared byte for byte
        uint32_t checked_swap = ~0u, checked_epoch = ~0u;  // when the texels were last compared
        uint64_t seen = 0;       // track.gen when they were last found the same (0: compare)
        uint32_t used = 0;       // the swap it was last drawn in (sweep_textures)
        uint32_t data = 0;       // where its texels are
        uint32_t dims = 2;
        bool linear = false;
        uint32_t width = 0, height = 0, depth = 1;
        // Texture packs (texture_packs.hpp): the packs' generation it was last
        // decoded at, its name while its replacement is being read, and
        // whether a replacement is what the GPU has.
        uint64_t pack_generation = 0;
        std::string pack_waiting;
        bool pack_replaced = false;
        // How many levels larger than the game's texture its replacement is
        // (2048 for 256: 3), for the sampler's range (stage_sampler).
        int32_t level_shift = 0;
        mutable bool hud_alpha_known = false;
        mutable hud::Rect hud_alpha = {0, 1, 0, 1};
        // Its texels' changes within half a second of the one before, in a
        // row (a movie's frames): from three, not dumped until it rests
        // (Billy Hatcher's rule).
        uint32_t pack_churn = 0, pack_changed = 0;
    };
    CachedTexture back_buffer_snapshot, back_buffer_view;
    bool back_buffer_snapshot_valid = false;
    std::unordered_map<uint64_t, CachedTexture, KeyHash> textures;  // (sweep_textures erases)
    FrontCache<CachedTexture> textures_front;
    // The textures last bound, by their header's words: the answer while no
    // page was written since it was found the same (stage_texture_kept).
    // Cleared with textures_front.
    struct KeptTexture {
        uint32_t data = 0, format = 0, size = 0, bytes = 0;
        CachedTexture* texture = nullptr;
    };
    std::array<KeptTexture, 256> kept_textures{};
    struct StageTextureShape {
        uint32_t format = 0, size = 0;
        gfx::TextureShape shape;
    };
    std::array<StageTextureShape, 4> texture_shapes;
    struct StagePalette {
        std::array<uint8_t, 256 * 4> bytes{};
        uint32_t entries = 0;
        uint64_t hash = 0;
    };
    std::array<StagePalette, 4> stage_palettes;
    struct StageSampler {
        std::array<uint32_t, 9> states{};  // D3DTSS_ADDRESSU to D3DTSS_MAXANISOTROPY
        uint32_t border = 0, levels = 0;
        bool linear = false, valid = false;
        gfx::SamplerDesc descriptor;
        int32_t shift = 0;  // CachedTexture::level_shift
    };
    std::array<StageSampler, 4> stage_samplers;
    // A vertex buffer as the write tracking (Tracking, below) knows it.
    struct TrackedBuffer {
        uint64_t gen = 0;  // its last lock
        bool freed = false, foreign = false;
    };
    // Vertex streams converted once and kept in the renderer's vertex arena
    // (vertex_arrays): one stream's attributes for one run of vertices, with
    // the guest bytes they came from, compared at every draw that uses them.
    struct VertexRun {
        uint32_t at = 0, stride = 0, count = 0;
        uint64_t layout = 0;
        std::vector<uint8_t> src;
        uint32_t first = 0, vertices = 0;  // in the arena (each attribute in its plane); vertices 0 for none
        uint32_t used = 0;               // the swap it was last drawn in
        uint32_t changes = 0;            // its bytes changed this many draws in a row
        uint32_t unstable_until = 0;     // a stream that keeps changing goes the old way until this swap
        uint32_t changed = 0;            // the swap its bytes last changed in
        uint32_t checked_swap = UINT32_MAX, checked_epoch = 0;  // when they were last found the same
        uint32_t base = 0;               // the vertex buffer's data: its locks are what can change the bytes
        const TrackedBuffer* buffer = nullptr;  // its tracking
        uint64_t seen = 0;               // track.gen when they were last found the same (0: compare)
        // The run that was drawn after it the last time: only ever asked for
        // ahead of its use (it may be gone by then).
        struct Next {
            uint64_t key = 0;
            const void *run = nullptr, *buffer = nullptr;
        } next;
    };
    std::unordered_map<uint64_t, VertexRun, KeyHash> vertex_runs;
    VertexRun* last_run = nullptr;  // the last draw's (stream_from_arena); null once any run is erased
    // Runs seen in one frame only so far, by key: the swap they were first
    // drawn in. A run takes room in the vertex arena once it's drawn again
    // in a later frame (stream_from_arena).
    std::unordered_map<uint64_t, uint32_t, KeyHash> run_candidates;
    uint64_t runs_admitted = 0, runs_turned_away = 0;
    gfx::LossWatch losses;  // of the graphics device (graphics_anew)
    enum class CardBack : uint8_t { No, Same, Another, Moved } card_back = CardBack::No;  // to be said by the menu, once it can
    uint64_t card_back_from = 0;  // frames_shown then
    bool muted = false;  // the sound off while the window lacks the focus (apply_volume)
    uint32_t arena_full = 0;  // runs converted for their draw only, for want of room in the arena
    uint32_t vertex_pressure_sweep = UINT32_MAX;  // the last swap swept for lack of arena space
    uint64_t vertex_pressure_sweeps = 0;
    FrontCache<VertexRun, 1024> vertex_runs_front;  // cleared when a run is erased (a race draws some 450 a frame)
    // Textures the game renders into: the renderer's image for each, by the
    // guest address of its texels. The GPU image can be newer than guest
    // memory. Hash the guest bytes so a CPU write takes over from the image.
    struct TargetTexture {
        CachedTexture texture;  // the renderer's id, the shape
        uint32_t format = 0;
        uint64_t guest = 0;     // hash of the guest bytes when last rendered
        uint32_t pitch = 0;     // bytes a row, for a linear one
        uint32_t checked_swap = ~0u, checked_epoch = ~0u;  // when guest was last compared with the memory
        uint64_t seen = 0;  // the write-tracking generation that comparison vouches for (texture_since; 0 for none)
        bool guest_current = false;  // the GPU image has no unmirrored writes
    };
    std::map<uint32_t, TargetTexture> targets;
    bool scale_wanted = false;          // another is due (ease)
    uint32_t scale_x = 0, scale_y = 0;  // the render resolution the targets' copies were last made at (update_aspect)
    // Depth surfaces other than the device's, as the renderer's depth
    // targets, by the guest address of their data.
    struct DepthTarget {
        uint32_t id = 0, width = 0, height = 0;
        uint32_t pitch = 0;
        bool linear = false;
        uint64_t drawn = 0;   // bumped each time it's bound: what it holds may have changed
        uint64_t guest = 0;   // hash of its guest memory, which the GPU never writes
        uint32_t checked_swap = ~0u, checked_epoch = ~0u;
        uint64_t seen = 0;    // as TargetTexture's
        // Its depth and stencil as the console's memory holds them, for draws
        // that read the surface as an A8R8G8B8 texture (depth_texture).
        CachedTexture packed;
        uint64_t packed_drawn = ~0ull;
    };
    std::map<uint32_t, DepthTarget> depth_targets;
    DepthTarget device_depth;  // created on demand when a title samples implicit depth
    std::vector<std::string> said;  // notices given once
    // Which resources' memory the CPU may have written, from the game's own
    // use of Direct3D (track_*, "What the CPU writes" below).
    struct Tracking {
        // 64 bits: every lock counts, dozens a frame, and 32 were used up
        // after days at a high frame rate; with the count back at 0, whatever
        // had been compared before stood as unchanged for good.
        uint64_t gen = 1;                   // bumped by each write event
        std::vector<uint64_t> page_gen;     // each 4 KB page's last write event
        uint64_t paged = 0;                 // the last event over pages (or everything)
        uint64_t everything = 0;            // a write event whose extent isn't known: everything before it is stale
        std::map<uint32_t, uint32_t> freed;    // [lo, hi): a destroyed resource's memory, anyone's until locked again
        std::map<uint32_t, uint32_t> foreign;  // [lo, hi): locked by a thread that doesn't draw
        std::unordered_map<uint32_t, TrackedBuffer, KeyHash> buffers;  // vertex buffers, by their data's address (never erased: runs point into it)
        uint32_t draw_thread = 0;           // the guest thread (its TIB) that made the device and draws
        bool exact = true;                  // false once another thread draws: every resource compared each frame
    } track;
    // The visibility test under way, and the pixels its draws cover at most:
    // for a GPU that can't count those seen (Renderer::counts_visibility).
    bool visibility_open = false;
    double visibility_area = 0;
    std::unordered_map<uint32_t, double> visibility_areas;  // by the tests' indices
    TexturePacks packs;  // replacements and dumps (texture_packs.hpp; the settings' texture_packs and dump_textures)
    // The sound's layout and device as the settings last had them (apply_settings).
    struct Sound {
        uint32_t channels = 0;
        std::string device;
    };
    std::optional<Sound> sound;
    size_t pack_bytes = 0;  // replacements' bytes given to the GPU since the last Swap (kPackBytesPerSwap)
};
Device* g_device = nullptr;
void apply_settings(Device& d, const platform::Settings& s);
void graphics_anew(Device& d);  // (before swap)
void menu_anew(Device& d);

// A movie keeps its own shape. The game plays its movies (Bink) by copying
// each decoded picture whole into the back buffer (CopyRects, 0x138660) and
// drawing nothing: a 4:3 picture, which a wider window's shape stretched
// (only the 3D is widened for it: aspect.cpp). Such a frame is shown at
// 4:3, bars at the sides; the next frame with draws goes back to the
// game's shape. Stretch scaling still stretches. show_picture: the
// settings' picture to the renderer, at the movie's shape while one shows.
void show_picture(Device& d) {
    gfx::Picture p = d.picture;
    if (d.movie_shape) p.aspect = 4.0f / 3.0f;
    d.renderer->set_picture(p);
}
void show_movie_shape(Device& d) {
    const bool movie = d.frame_copied_whole && !d.frame_drew;
    d.frame_copied_whole = d.frame_drew = d.frame_cleared = false;
    if (movie == d.movie_shape) return;
    d.movie_shape = movie;
    if (std::fabs(d.picture.aspect - 4.0f / 3.0f) > 1e-4f) show_picture(d);  // (a 4:3 game's shape is the movie's already)
}
// A trace of what the game draws, for finding rendering bugs (docs/graphics.md):
// QILIN_TRACE_DRAWS=N[,M] logs every clear, draw and copy of frames N to M
// (default N) on stderr, with the state that matters; QILIN_TRACE_MATCH=a|b
// keeps only the lines with one of them in; QILIN_TRACE_DUMP=dir also writes
// those frames there (frame_NNNNN.png) and what each render target a logged
// draw samples holds (swap_n_address.pam).
bool trace_draws(const Device& d);
bool trace_wanted(const std::string& line);
bool g_trace_matched = false;  // a line was logged this frame: QILIN_TRACE_DUMP keeps it
void update_aspect(rt::Context& c, Device& d, bool settings_changed);

Device& device(const char* fn) {
    if (!g_device) unmodelled(fn, "a call before Direct3D_CreateDevice");
    return *g_device;
}

// ---------------------------------------------------------------- vblanks
// The display's vertical blank: 60/1.001 Hz for NTSC, which the console's
// settings select (ExQueryNonVolatileSetting). Swap waits for the vblank
// after the presentation interval. Runners with a guest vblank callback
// use the same clock to deliver its refresh count.
constexpr double kVblankHz = 60000.0 / 1001.0;

// The time since `paused` passed without vblanks, as far as the game goes.
void vblanks_held(const Device& d, host::clock::Clock::time_point paused) {
    d.clock_read = host::clock::now();
    d.epoch += d.clock_read - paused;
}

uint32_t vblanks_elapsed(const Device& d) {
    const auto now = host::clock::now();
    // The PC slept: its hours held no refreshes. (A game that counts them
    // through a callback was given every one on waking, 216,000 an hour.)
    if (!host::clock::is_virtual() && host::time::slept(now - d.clock_read)) vblanks_held(d, d.clock_read);
    else d.clock_read = now;
    const double s = std::chrono::duration<double>(d.clock_read - d.epoch).count();
    return uint32_t(s * kVblankHz);
}

// Dark Summit's CRTC subobject at device+0x23E8 has cdecl callbacks at
// +0x1C0 (Swap) and +0x1C4 (VBlank). Both take one pointer to stack data.
constexpr uint32_t kDarkSwapCallback = 0x25A8, kDarkVBlankCallback = 0x25AC;

void call_dark_display_callback(rt::Context& c, uint32_t callback, std::span<const uint32_t> payload) {
    const rt::Context saved = c;
    c.esp -= uint32_t(payload.size_bytes());
    for (size_t i = 0; i < payload.size(); ++i) st(c, c.esp + 4 * uint32_t(i), payload[i]);
    host::call_guest(c, callback, {c.esp});
    c = saved;
}

void service_dark_vblank(rt::Context& c, Device& d, uint32_t tick) {
    auto& display = d.dark_display;
    while (d.vblank_callback_tick < tick) {
        const uint32_t blank = ++d.vblank_callback_tick;
        uint32_t flags = 0;
        if (d.interval && blank - display.last_flip >= d.interval) {
            flags = 2;  // the display was ready, with no queued swap
            if (display.displayed != display.submitted) {
                ++display.displayed;
                display.last_flip = blank;
                flags = 1;
            }
        }
        const uint32_t callback = ld(c, device_storage() + kDarkVBlankCallback);
        if (callback) {
            const uint32_t data[] = {blank, display.displayed, flags};  // 0x16214A–0x162185
            call_dark_display_callback(c, callback, data);
        }
    }
}

void service_vblank(rt::Context& c, Device& d) {
    if (g_d3d_addresses == &kDarkSummitD3d) {
        service_dark_vblank(c, d, vblanks_elapsed(d));
        return;
    }
    const uint32_t slot = g_d3d_addresses->vblank_callback_offset;
    if (!slot) return;
    const uint32_t tick = vblanks_elapsed(d);
    if (tick <= d.vblank_callback_tick) return;
    const uint32_t count = tick - d.vblank_callback_tick;
    d.vblank_callback_tick = tick;
    const uint32_t callback = ld(c, device_storage() + slot);
    if (!callback) return;
    if (callback != g_d3d_addresses->known_vblank_callback)
        unmodelled("D3DDevice_SetVerticalBlankCallback", strf("a callback at %08X with unknown arguments", callback));
    // These callbacks ignore the interrupt argument. Preserve guest registers
    // and deliver missed refreshes too, since the newer renderers count them.
    const rt::Context saved = c;
    for (uint32_t elapsed = 0; elapsed < count; ++elapsed) {
        host::call_guest(c, callback, {});
        c = saved;
    }
}

void submit_dark_display_swap(rt::Context& c, Device& d) {
    service_vblank(c, d);
    auto& display = d.dark_display;
    const uint32_t swap = ++display.submitted;
    if (!d.interval) ++display.displayed;
    const uint32_t callback = ld(c, device_storage() + kDarkSwapCallback);
    if (!callback) return;

    uint32_t data[] = {swap, 0, 0, 0, 0};  // immediate case at 0x1622BC
    if (d.interval) {
        const uint32_t blank = d.vblank_callback_tick;
        const int32_t late = int32_t(blank - display.last_flip - d.interval + 1);
        data[1] = late > 0 ? blank + 1 : display.last_flip + d.interval * (swap - display.displayed);
        data[2] = uint32_t(std::max(0, late));
        if (blank >= 2) {  // the original has no measured interval before a pair of vblanks
            // 0x162377 reads RDTSC. Predict from the host's emulated refresh
            // clock in guest CPU cycles, since physical scanout isn't exposed.
            constexpr double kCpuHz = 733333333.0, kCyclesPerBlank = kCpuHz / kVblankHz;
            const double seconds = std::chrono::duration<double>(clock::now() - d.epoch).count();
            const uint64_t now = uint64_t(std::max(0.0, seconds) * kCpuHz);
            const uint64_t predicted = uint64_t(double(data[1]) * kCyclesPerBlank);
            const int32_t left = int32_t(uint32_t(predicted - now));
            data[3] = left < 0 ? 1u : uint32_t(left);
            data[4] = uint32_t(uint64_t(double(d.interval) * kCyclesPerBlank));
        }
    }
    call_dark_display_callback(c, callback, data);
}

// Hit & Run's game context (its GameFlow's table: 2 the front end, 3, 6 and 8
// loading the demo, the bonus game and the level), or 0.
constexpr uint32_t kFrontEndContext = 2;
uint32_t hit_and_run_context(const rt::Context& c) {
    if (!is_hit_and_run_d3d()) return 0;
    const uint32_t flow = ld(c, g_d3d_addresses == &kHitAndRunD3d ? hit_and_run::kGameFlow : hit_and_run_usa::kGameFlow);
    return flow ? ld(c, flow + 8) : 0;
}

// Hit & Run's loading screens. The game takes its loading one step a frame
// (the main loop, 0x4FDF0, serves the file system and the loading manager
// once each time round), hundreds of steps for a level: a new game's took
// 7.5 s at 60 frames a second and 2 s at the work's own pace.
bool hit_and_run_loading(const rt::Context& c) {
    const uint32_t context = hit_and_run_context(c);
    if (context == 3 || context == 6 || context == 8) return true;
    if (context != 1) return false;
    // Start-up: its loading, not the films before it.
    const bool pal = g_d3d_addresses == &kHitAndRunD3d;
    const uint32_t manager = ld(c, pal ? hit_and_run::kLoadingManager : hit_and_run_usa::kLoadingManager);
    const uint32_t presentation = ld(c, pal ? hit_and_run::kPresentation : hit_and_run_usa::kPresentation);
    if (!manager || !(ld(c, manager + 0x73AC) & 0xFF)) return false;
    const uint32_t film = presentation ? ld(c, presentation + 0x54) : 0, state = film ? ld(c, film + 4) : 0;
    return state == 0 || state == 4;
}

void block_until_vblank(rt::Context& c) {
    Device& d = device("D3DDevice_BlockUntilVerticalBlank");
    // PDDI adds its own optional vblank wait before Swap. Host frame pacing
    // owns that throttle in enhanced modes. Other explicit waits retain their
    // Xbox semantics, as does Original (including virtual-time regressions).
    if (is_hit_and_run_d3d() && d.frame_rate != platform::Settings::FrameRate::Original &&
        ld(c, c.esp) == (g_d3d_addresses == &kHitAndRunD3d ? hit_and_run::kPddiVblankReturn : hit_and_run_usa::kPddiVblankReturn)) {
        ret(c, 0, 0);
        return;
    }
    const uint32_t next = vblanks_elapsed(d) + 1;
    const auto period = std::chrono::duration<double>(double(next) / kVblankHz);
    host::sched::sleep_until(d.epoch + std::chrono::ceil<clock::Clock::duration>(period));
    service_vblank(c, d);
    ret(c, 0, 0);
}

// The game times its frames itself, in whole milliseconds of
// GetTickCount (KeTickCount, which the scheduler keeps from the host's
// clock). Its main loop (GameLoopInfo::Tick, 0x13C30) runs its updates
// until they have caught up with the time that passed, 16 ms at most each,
// then draws once and swaps (0x138190's display: Swap(0), then
// BlockUntilIdle). With nothing to catch up on it draws nothing, so no
// frame is drawn twice. Only Swap's wait for the vblank bounds its frame
// rate (presentation interval 0: one vblank): at any frame rate the game
// moves by the time that passed.
// Debugging aids for exploring the game in scripted runs (docs/runtime.md):
// QILIN_DUMP_RAM=frame,file writes guest memory to a file at that frame
// (to find where the game keeps something by comparing two dumps), and
// QILIN_POKE=frame:addr=value[,addr=value...][;frame:...] (hexadecimal,
// 32-bit words) writes guest memory once at each of those frames, in rising
// order (to unlock a place the script can't reach yet). Neither is set in
// normal use.
void debug_memory(rt::Context& c, const Device& d) {
    static const std::string dump_value = qilin::environment_utf8("QILIN_DUMP_RAM");  // its file named in UTF-8
    static const char* dump = dump_value.empty() ? nullptr : dump_value.c_str();
    static const char* poke = std::getenv("QILIN_POKE");
    if (dump && d.frames_shown == std::strtoull(dump, nullptr, 10)) {
        const char* comma = std::strchr(dump, ',');
        if (!comma) unmodelled("QILIN_DUMP_RAM", "a value without ,file");
        FILE* f = qilin::open_file(qilin::native_path(comma + 1), "wb");
        if (!f || !write_guest_memory(f)) unmodelled("QILIN_DUMP_RAM", strf("writing %s", comma + 1));
        std::fclose(f);
    }
    while (poke && d.frames_shown >= std::strtoull(poke, nullptr, 10)) {
        const char* p = std::strchr(poke, ':');
        if (!p) unmodelled("QILIN_POKE", "a value without frame:");
        for (++p; *p && *p != ';';) {
            char* end = nullptr;
            const uint32_t addr = uint32_t(std::strtoul(p, &end, 16));
            if (*end != '=') unmodelled("QILIN_POKE", "an entry without addr=value");
            const uint32_t value = uint32_t(std::strtoul(end + 1, &end, 16));
            rt::st32(mem(c), addr, value, 0);
            p = *end == ',' ? end + 1 : end;
            if (*end && *end != ',' && *end != ';') unmodelled("QILIN_POKE", "entries not separated by commas");
        }
        poke = *p == ';' ? p + 1 : nullptr;
    }
}

// QILIN_SETTINGS=frame:key=value[,key=value...][;frame:...]: settings changed
// in the run, as the menu changes them (not saved), in rising order of
// frames. The keys and values are roadrage.ini's; original=on and off are the
// menu's comparison with the console's picture.
void scripted_settings(Device& d) {
    static const std::string script = qilin::environment_utf8("QILIN_SETTINGS");
    static std::string_view rest = script;
    if (rest.empty() || !d.config.settings) return;
    const auto wrong = [](std::string_view what) { unmodelled("QILIN_SETTINGS", strf("\"%.*s\" isn't frame:key=value", int(what.size()), what.data())); };
    while (!rest.empty()) {
        const size_t end = std::min(rest.find(';'), rest.size()), colon = rest.find(':');
        if (colon >= end) wrong(rest.substr(0, end));
        if (d.frames_shown < std::strtoull(std::string(rest.substr(0, colon)).c_str(), nullptr, 10)) return;
        std::string_view changes = rest.substr(colon + 1, end - colon - 1);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        while (!changes.empty()) {
            const size_t comma = std::min(changes.find(','), changes.size());
            const std::string_view change = changes.substr(0, comma);
            changes.remove_prefix(std::min(comma + 1, changes.size()));
            const size_t equals = change.find('=');
            if (equals == std::string_view::npos) wrong(change);
            const std::string key(change.substr(0, equals)), value(change.substr(equals + 1));
            platform::Settings& s = *d.config.settings;
            if (key == "original") {
                platform::set_original_display(s, value == "on");
                continue;
            }
            std::string text = platform::settings_text(s);
            const size_t line = text.find("\n" + key + " =");
            if (line == std::string::npos) wrong(change);
            text.replace(line + 1, text.find('\n', line + 1) - line - 1, key + " = " + value);
            std::vector<std::string> warnings;
            platform::Settings changed = platform::parse_settings(text, warnings);
            if (!warnings.empty()) unmodelled("QILIN_SETTINGS", warnings.front());
            s = std::move(changed);
        }
        apply_settings(d, *d.config.settings);
        d.settings_changed = true;
    }
}

// Waiting for the next frame, at the end of Swap. Original: the console's
// vblank after the game's presentation interval, by the clock, as the
// console's Swap waits. 60: sixty frames a second by the clock (fewer on a
// slower display). Display and unlimited, with vsync and a window: the
// window's next image is taken here
// (acquire_early), which waits for the display's refresh when it has no
// free one, so the game reads its input for the next frame just after the
// refresh. Without vsync, the display's refresh rate is kept by the clock
// (display), or there's no wait (unlimited). The vblank count then
// catches up with the clock.
//
// The guest's other threads run only while this one waits (one processor,
// as on the console, where they ran in Swap's wait for the vblank), so a
// frame always gives up the
// processor for kYield at least, and the wait for the display is a sleep
// until just before the refresh (from when the last acquire returned), then
// the acquire: the processor is held a millisecond or so at most.
constexpr auto kYield = std::chrono::milliseconds(2);
// A frame's wait ends at its time: asleep until kFinish before it (the
// guest's other threads running), then precisely (a spin, holding the
// processor: the others have the rest of the frame). The scheduler's sleep
// wakes on the clock thread's next look, a millisecond or two late, which
// made frames at 60 fps 16.7 ms and 17.7 ms by turns in GBTGhoulies (its
// self test's 90th percentile was 17.6 ms) and, catching up, shorter ones
// after. Under virtual time a plain wait to `t`, as before: the clock moves
// only as the guest does, so there's nothing to correct, and a run stays
// the same frame for frame.
constexpr auto kFinish = std::chrono::microseconds(2500);  // the scheduler gave the thread back up to 2.1 ms late
void pace_to(std::chrono::steady_clock::time_point t) {
    using Clock = std::chrono::steady_clock;
    if (host::clock::is_virtual()) {
        host::sched::sleep_until(t);
        return;
    }
    auto ms = [](Clock::duration x) { return std::chrono::duration<double, std::milli>(x).count(); };
    double sched_late = 0;
    if (t - Clock::now() > kFinish) {
        host::sched::pace_until(t - kFinish);
        sched_late = std::max(0.0, ms(Clock::now() - (t - kFinish)));
    }
    host::sched::precise_wait_until(t);
    profiler::wait_ended(sched_late, std::max(0.0, ms(Clock::now() - t)));
}
void frame_pacing(rt::Context& c, Device& d) {
    debug_memory(c, d);
    using Rate = platform::Settings::FrameRate;
    using Clock = std::chrono::steady_clock;
    // QILIN_VIRTUAL_HZ=N: a repeatable run at a display's refresh rate, paced
    // by the virtual clock as FrameRate::Display is by the host's.
    static const double virtual_hz = [] {
        const char* v = host::clock::is_virtual() ? std::getenv("QILIN_VIRTUAL_HZ") : nullptr;
        return v ? std::clamp(std::strtod(v, nullptr), 24.0, 1000.0) : 0.0;
    }();
    if (virtual_hz > 0) {
        const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / virtual_hz));
        d.next_frame = std::max(d.next_frame + period, host::clock::now());
        pace_to(d.next_frame);
        d.vblanks = std::max(d.vblanks, vblanks_elapsed(d));
        return;
    }
    host::sched::spare_processor(d.frame_rate != Rate::Original);
    if (d.frame_rate == Rate::Original) {
        if (!d.interval) {
            d.vblanks = vblanks_elapsed(d);
            return;
        }
        const uint32_t target = std::max(d.vblanks + d.interval, vblanks_elapsed(d) + 1);
        host::report_game_work(int64_t(1e9 * std::max(d.interval, 1u) / kVblankHz));
        // The thread blocks until then, as on the console: other guest threads run.
        pace_to(d.epoch + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(target) / kVblankHz)));
        d.vblanks = target;
        return;
    }
    if (is_hit_and_run_d3d() && d.frame_rate == Rate::Unlimited && !d.picture.vsync) {
        host::sched::yield_ready();
        d.vblanks = std::max(d.vblanks, vblanks_elapsed(d));
        return;
    }
    if (d.loading) {
        // A millisecond a step, so the game's clock moves in each, and the
        // threads that read the disc and mix the sound have their turns.
        const auto next = Clock::now() + std::chrono::milliseconds(1);
        host::sched::yield_until(next);
        host::sched::precise_wait_until(next);
        d.next_frame = Clock::now();
        d.vblanks = std::max(d.vblanks, vblanks_elapsed(d));
        return;
    }
    float hz = d.config.window ? d.config.window->refresh_rate() : 0.0f;
    if (hz < 24.0f || hz > 1000.0f) hz = float(kVblankHz);
    if (d.frame_rate == Rate::Sixty) hz = std::min(hz, float(kVblankHz));
    // The player's own number: with vsync no more than the display's rate,
    // which paces the frames itself where the number is as high.
    Rate paced = d.frame_rate;
    if (paced == Rate::Limit) {
        const float limit = float(std::max(d.frame_rate_limit, platform::Settings::kLeastFrameRate));
        if (d.picture.vsync && d.config.window && limit >= hz * 0.99f) paced = Rate::Display;
        else hz = limit;
    }
    // Minimized, nothing is shown, so no display holds the frames back: with
    // vsync's pacing or Unlimited they came as fast as the processor could
    // make them, a core or more spent on a picture nobody sees. 30 a second.
    const bool minimized = d.config.window && d.config.window->minimized();
    if (minimized) hz = std::min(hz, 30.0f);
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz));
    host::report_game_work(std::chrono::nanoseconds(period).count());  // (Android: what this frame took of its time)
    const auto now = Clock::now();
    bool by_display = false;
    // A frame with time to spare waits for its time, the guest's other
    // threads running meanwhile. One that's late gives way for up to kYield
    // only while they have something to do: in GBTGhoulies a frame of 15 ms
    // of work then made 18 with an idle processor and missed its time.
    auto give_way = [&](Clock::time_point wake) {
        if (wake >= now + kYield) return pace_to(wake);
        if (wake > now) pace_to(wake);
        host::sched::yield_until(now + kYield);
    };
    if (d.picture.vsync && d.config.window && paced != Rate::Sixty && paced != Rate::Limit && !minimized) {
        const auto before_refresh = d.last_refresh + period - std::chrono::microseconds(1500);
        give_way(before_refresh);
        by_display = d.renderer->acquire_early();
        if (by_display) d.last_refresh = Clock::now();
    }
    if (!by_display) {
        if (paced != Rate::Unlimited || minimized) {
            d.next_frame += period;
            if (d.next_frame < now - period || d.next_frame > now + 2 * period) d.next_frame = now;  // fell behind, or a new start
            give_way(d.next_frame);
        } else {
            // Unlimited: the others have up to kYield, but only while one of
            // them is ready. A sleep of kYield, ending on the clock thread's
            // next look, was three quarters of a frame in GBTGhoulies' self
            // test (a median frame of 4.5 ms, 3.2 of them waiting).
            host::sched::yield_until(now + kYield);
        }
    }
    d.vblanks = std::max(d.vblanks, vblanks_elapsed(d));
}

// A run's own end (--frames, a test run's quit), asked for from the game's
// thread. With a window it ends on the host's first thread, which owns the
// window (pump_window): torn down from the game's thread, the swapchain's
// and the window's destruction wait for that thread, parked for the guest's
// processor, and the run hung there (with vsync, not responding).
std::atomic<bool> g_stop_asked{false};
void stop_run(const Device& d) {
    if (d.config.window && !host::sched::on_main_thread()) {
        g_stop_asked = true;
        return;
    }
    host::shutdown_player();
    std::exit(0);
}

// ---------------------------------------------------------------- frames out
void deliver_frame(Device& d) {
    const uint64_t n = ++d.frames_shown;
    if (qilin::start_steps()) {  // (each picture read back until one isn't black: this start is that much slower)
        static bool seen = false, presented = false;
        if (!std::exchange(presented, true)) qilin::start_step("the first picture handed over");
        if (!seen) {
            const gfx::Image im = d.renderer->read_front_buffer();
            for (size_t k = 0; !seen && k + 4 <= im.rgba.size(); k += 4) seen = im.rgba[k] > 16 || im.rgba[k + 1] > 16 || im.rgba[k + 2] > 16;
            if (seen) qilin::start_step(strf("the first picture that isn't black, picture %llu", (unsigned long long)n).c_str());
        }
    }
    frame_shown();
    start_done();
    if (!d.config.window && quit_asked()) {  // (with one, pump_window looks)
        qilin::log_out("qilin_run: the system asked the game to end, after %llu frames\n", (unsigned long long)n);
        stop_run(d);
    }
    static const std::string trace_dump = qilin::environment_utf8("QILIN_TRACE_DUMP");  // a folder, in UTF-8
    static const char* trace_dir = trace_dump.empty() ? nullptr : trace_dump.c_str();
    // QILIN_DUMP_ALL=A-B: with --dump-every, every frame from A to B as well (a close look within a long run).
    static const std::pair<uint32_t, uint32_t> all = [] {
        unsigned from = 1, to = 0;
        const char* e = std::getenv("QILIN_DUMP_ALL");
        return e && std::sscanf(e, "%u-%u", &from, &to) == 2 ? std::pair<uint32_t, uint32_t>(from, to) : std::pair<uint32_t, uint32_t>(1, 0);
    }();
    const bool dump = (!d.config.dump_dir.empty() && (n % d.config.dump_every == 0 || (n >= all.first && n <= all.second))) ||
                      (trace_dir && trace_draws(d) && std::exchange(g_trace_matched, false));
    const bool capture = gfx::capture::active();
    const auto capture_from = dump || capture ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (dump) {
        // QILIN_DUMP_SHOWN=WxH: the picture as it would be shown at that
        // size, through the settings' SMAA and FSR (which only a window's
        // presentation runs otherwise); else the frame as the game drew it.
        static const std::pair<uint32_t, uint32_t> shown = [] {
            const char* e = std::getenv("QILIN_DUMP_SHOWN");
            uint32_t w = 0, h = 0;
            if (e && *e) {
                char* end = nullptr;
                w = uint32_t(std::strtoul(e, &end, 10));
                h = *end == 'x' ? uint32_t(std::strtoul(end + 1, nullptr, 10)) : 0;
                if (!w || !h || w > 8192 || h > 8192) qilin::log_error("qilin: QILIN_DUMP_SHOWN=%s isn't WIDTHxHEIGHT; ignored\n", e), w = h = 0;
            }
            return std::pair<uint32_t, uint32_t>{w, h};
        }();
        gfx::Image im = shown.first ? d.renderer->read_shown(shown.first, shown.second) : d.renderer->read_front_buffer();
        for (size_t i = 0; i < im.rgba.size(); i += 4) {  // as the TV gets it: through the gamma ramp, alpha unused
            for (int k = 0; k < 3; ++k) im.rgba[i + k] = d.gamma[k][im.rgba[i + k]];
            im.rgba[i + 3] = 255;
        }
        std::string path = (d.config.dump_dir.empty() ? std::string(trace_dir) : d.config.dump_dir) + strf("/frame_%05llu.png", (unsigned long long)n);
        gfx::write_png_later(std::move(path), std::move(im));
    }
    // A capture (F9): every frame it spans, as the TV gets it, at the game's
    // size, and the first four at the render resolution too (full_NNNNN.png):
    // what the reduction to the game's size averages away (thin stripes,
    // edges) shows there. Written on the PNG thread: compressing takes longer
    // than a frame at high resolutions.
    if (capture) {
        const std::string dir = qilin::utf8_path(gfx::capture::dir());
        const bool full = gfx::capture::until() - d.swaps > gfx::capture::kFrames - 4;
        for (int pass = 0; pass < (full ? 2 : 1); ++pass) {
            gfx::Image im = pass ? d.renderer->read_front_buffer_full() : d.renderer->read_front_buffer();
            for (size_t i = 0; i < im.rgba.size(); i += 4) {
                for (int k = 0; k < 3; ++k) im.rgba[i + k] = d.gamma[k][im.rgba[i + k]];
                im.rgba[i + 3] = 255;
            }
            gfx::write_png_later(dir + strf(pass ? "/full_%05llu.png" : "/frame_%05llu.png", (unsigned long long)n), std::move(im));
        }
    }
    if (dump || capture) d.frame_capture = std::chrono::steady_clock::now() - capture_from;
    const bool frame_limit = d.config.max_frames && n >= d.config.max_frames;
    if (const auto& warmup = d.config.shader_warmup; warmup && (frame_limit || std::chrono::steady_clock::now() >= warmup->deadline)) {
        const auto stamp = warmup->stamp;
        const std::string cache = d.config.pipeline_cache;
        host::shutdown_player();
        if (!gfx::has_pipeline_library(cache)) {
            qilin::log_error("qilin_run: shader preparation did not produce a pipeline library\n");
            std::exit(1);
        }
        if (!platform::atomic_write(stamp, std::to_string(n) + "\n"))
            qilin::log_error("qilin_run: could not save the shader warm-up completion marker\n");
        qilin::log_out("qilin_run: saved startup pipeline library after %llu frames (%s)\n", (unsigned long long)n,
                    frame_limit ? "profile complete" : "time budget reached");
        std::exit(0);
    }
    if (frame_limit && !g_stop_asked) {
        std::fflush(stderr);
        qilin::log_out("qilin_run: %llu frames presented; stopping as asked (--frames)\n", (unsigned long long)n);
        std::fflush(stdout);
        stop_run(d);
    }
}

// ---------------------------------------------------------------- the API
void init_push_sink(rt::Context& c, Device& d);
void clear_target(rt::Context& c, Device& d, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, float z, uint32_t stencil);

// HRESULT Direct3D_CreateDevice(UINT Adapter, D3DDEVTYPE, HWND, DWORD BehaviorFlags,
//     D3DPRESENT_PARAMETERS*, IDirect3DDevice8** ppReturnedDeviceInterface):
// as the original (0x158F20, then 0x1598C0), less the hardware. The
// renderer stands for the GPU and the display; the device object is set up
// by D3D's own code, lifted: the GPU's initial state (into the push-buffer
// sink), the frame buffers and depth buffer (CDevice_InitializeFrameBuffers,
// which allocates them as the original does; their tiling, SetTile, is the
// hardware's), the fixed-function shader for D3DFVF_XYZ, the render target
// and the default state. Then the clear the original makes.
// The multisample types drawn without the console's multisampling: none,
// and its two-sample ones (D3DMULTISAMPLE_2_SAMPLES_MULTISAMPLE_LINEAR and
// _QUINCUNX; the game asks for quincunx). The console draws those into a
// frame twice as wide and filters it into a separate front buffer at Swap;
// here the frame is drawn at its size (the renderer's own anti-aliasing and
// resolution scale are the settings') and D3D's own code is told there is
// no multisampling, so its frame buffers, sample scale and swaps are the
// plain ones.
constexpr uint32_t kMultisampleNone = 0x11;
bool drawn_without_multisampling(uint32_t type) { return type == 0 || type == kMultisampleNone || type == 0x1021 || type == 0x1121; }
bool frame_color_format(uint32_t format) {
    return is_rgb565(format) || format == kFmtA8R8G8B8 || format == kFmtX8R8G8B8 ||
           format == kFmtLinA8R8G8B8 || format == kFmtLinX8R8G8B8;
}
bool frame_depth_format(uint32_t format) {
    return format == kFmtD24S8 || format == kFmtLinD24S8 || format == kFmtD16 || format == kFmtLinD16;
}
uint32_t frame_interval(uint32_t interval) {
    if (interval == 0x80000000u) return 0;
    if (interval == 0) return 1;
    return interval == 4 ? 3 : interval == 8 ? 4 : interval;
}
bool external_frame_buffers(rt::Context& c, uint32_t pp) {
    return !early_device() && ld(c, pp + 52) != 0;  // the SDK selects the supplied array by its first entry
}

bool packed_2x_samples(uint32_t type) { return type == 0x1021 || type == 0x1121; }
bool supplied_sample_back(const Device& d) { return d.supplied_frames && d.renderer->config().packed_2x_back_buffer; }

std::pair<uint32_t, uint32_t> surface_size(uint32_t format, uint32_t size);
void upload_supplied_frames(rt::Context& c, Device& d);
void return_supplied_frames(rt::Context& c, Device& d);

uint32_t linear_surface_format(uint32_t format) {
    switch (format) {
        case kFmtR5G6B5: return kFmtLinR5G6B5;
        case kFmtA8R8G8B8: return kFmtLinA8R8G8B8;
        case kFmtX8R8G8B8: return kFmtLinX8R8G8B8;
        case kFmtD24S8: return kFmtLinD24S8;
        case kFmtD16: return kFmtLinD16;
        default: return format;
    }
}

bool valid_supplied_frames(rt::Context& c, uint32_t pp, uint32_t back_buffers, const Device* old = nullptr) {
    const uint32_t width = ld(c, pp), height = ld(c, pp + 4), format = ld(c, pp + 8), samples = ld(c, pp + 16);
    const bool packed = packed_2x_samples(samples);
    if (back_buffers > 2 || (samples != 0 && samples != kMultisampleNone && !packed)) return false;
    struct Range { uint64_t first, end; };
    std::array<Range, 4> ranges{};
    size_t used = 0;
    const auto check = [&](uint32_t surf, bool depth, bool raw_samples) {
        if (!surf || (surf & 3u) || uint64_t(surf) + 24 > c.mem_size) return false;
        const uint32_t dev = device_storage();
        // The newer SDK rewrites embedded headers as it walks the input.
        if (surf >= dev && surf < dev + g_d3d_addresses->teardown.device_bytes) return false;
        const uint32_t common = ld(c, surf), refs = common & 0xFFFFu;
        if ((common & kTypeMask) != kTypeSurface || !refs || refs == 0xFFFFu) return false;
        const uint32_t desc = ld(c, surf + 12), size = ld(c, surf + 16), data = ld(c, surf + 4);
        const uint32_t fmt = (desc >> 8) & 0xFFu;
        if (depth ? !frame_depth_format(fmt) : linear_surface_format(fmt) != linear_surface_format(format)) return false;
        const auto [w, h] = surface_size(desc, size);
        const bool linear = linear_surface_format(fmt) == fmt;
        if (w != uint64_t(width) * (raw_samples ? 2u : 1u) || h != height || linear != bool(size)) return false;
        const uint32_t bpp = is_rgb565(fmt) || fmt == kFmtD16 || fmt == kFmtLinD16 ? 2 : 4;
        const uint32_t pitch = linear ? ((size >> 24) + 1) * 64 : w * bpp;
        const uint64_t end = data + uint64_t(pitch) * h;
        if (!data || pitch < uint64_t(w) * bpp || end > c.mem_size) return false;
        for (size_t i = 0; i < used; ++i)
            if (data < ranges[i].end && ranges[i].first < end) return false;
        if (old) {
            const auto owned = [&](uint32_t surface) {
                if (!surface) return false;
                if (old->supplied_frames) return surface == surf && refs < 2;
                return ld(c, surface + 4) == data;
            };
            if (std::ranges::any_of(old->frame_buffers, owned) || owned(old->depth)) return false;
        }
        ranges[used++] = {data, end};
        return true;
    };
    for (uint32_t i = 0; i <= back_buffers; ++i)
        if (!check(ld(c, pp + 52 + i * 4), false, packed && i == 0)) return false;
    const uint32_t depth = ld(c, pp + 64);
    return !depth || check(depth, true, packed);
}

bool same_surface_backing(const rt::Context& c, uint32_t a, uint32_t b) {
    return a && b && ld(c, a + 4) == ld(c, b + 4) && ld(c, a + 12) == ld(c, b + 12) && ld(c, a + 16) == ld(c, b + 16);
}

int frame_buffer_index(const rt::Context& c, const Device& d, uint32_t surf) {
    for (size_t i = 0; i < d.frame_buffers.size(); ++i) {
        const uint32_t frame = d.frame_buffers[i];
        if (frame == surf || (d.supplied_frames && same_surface_backing(c, frame, surf))) return int(i);
    }
    return -1;
}

uint32_t allocate_guest_frames(rt::Context& c, uint32_t pp) {
    const uint32_t samples_at = pp + present_fields().multisample, multisample = ld(c, samples_at);
    c.ecx = device_storage();
    if (!external_frame_buffers(c, pp)) st(c, samples_at, kMultisampleNone);
    host::call_guest(c, g_d3d_addresses->init_frame_buffers, {pp});
    st(c, samples_at, multisample);
    return c.eax;
}

void link_guest_frames(rt::Context& c, Device& d) {
    const BootFields& fields = boot_fields();
    const uint32_t dev = device_storage();
    const uint32_t buffers = ld(c, dev + fields.buffer_count);
    const uint32_t expected = d.renderer->config().back_buffers + 1;
    if (buffers != expected) unmodelled("D3D frame buffers", strf("%u frame buffers instead of %u", buffers, expected));
    d.frame_buffers.assign(buffers, 0);
    const uint32_t back = d.renderer->back_index();
    if (early_device()) {  // the surfaces are in the device, in the same order
        for (uint32_t k = 0; k < buffers; ++k)
            d.frame_buffers[k == 0 ? back : k == 1 ? d.renderer->front_index() : (back + 1) % buffers] =
                dev + fields.buffers + road_rage_e3::kD3dSurfaceBytes * k;
        d.depth = ld(c, dev + road_rage_e3::kD3dAutoDepthDataOffset) ? dev + fields.auto_depth : 0;
        return;
    }
    d.frame_buffers[back] = ld(c, dev + fields.buffers);
    d.frame_buffers[d.renderer->front_index()] = ld(c, dev + fields.buffers + 4);
    if (buffers > 2) d.frame_buffers[(back + 1) % buffers] = ld(c, dev + fields.buffers + 8);
    d.depth = ld(c, dev + fields.auto_depth);
}

void guest_pause(std::chrono::milliseconds t);
#if !defined(QILIN_IOS)
void app_away(bool away);
#endif
void create_device(rt::Context& c) {
    static constexpr const char* fn = "Direct3D_CreateDevice";
    const uint32_t behaviour = arg(c, 3), pp = arg(c, 4), out = arg(c, 5);
    if (g_device) unmodelled(fn, "creating a second device");
    // D3DPRESENT_PARAMETERS: BackBufferWidth, BackBufferHeight, BackBufferFormat,
    // BackBufferCount, MultiSampleType, SwapEffect, hDeviceWindow, Windowed,
    // EnableAutoDepthStencil, AutoDepthStencilFormat, Flags,
    // FullScreen_RefreshRateInHz, FullScreen_PresentationInterval, BufferSurfaces[3],
    // DepthStencilSurface.
    const uint32_t width = ld(c, pp), height = ld(c, pp + 4), format = ld(c, pp + 8), count = std::max<uint32_t>(ld(c, pp + 12), 1);
    const bool supplied = external_frame_buffers(c, pp);
    const PresentFields& present = present_fields();
    const uint32_t multisample = ld(c, pp + present.multisample), depth_format = ld(c, pp + present.depth_format);
    const bool auto_depth = ld(c, pp + (supplied ? 64 : present.auto_depth)) != 0;
    const uint32_t interval = ld(c, pp + present.interval);
    const bool newer = g_d3d_addresses->newer_device;
    const bool copy_swap = ld(c, pp + present.swap_effect) == 3;
    const bool immediate = interval == 0x80000000u;
    const BootFields& fields = boot_fields();
    if (!frame_color_format(format)) unmodelled(fn, strf("back buffer format %#x", format));
    if (supplied && !valid_supplied_frames(c, pp, count)) return ret(c, 0x8876086C, 24);
    if (!supplied && auto_depth && !frame_depth_format(depth_format))
        unmodelled(fn, strf("depth buffer format %#x", depth_format));
    if (count > 2) unmodelled(fn, strf("%u back buffers", count));
    const bool supplied_samples = supplied && packed_2x_samples(multisample);
    if (copy_swap && !supplied_samples && (!newer || count != 1)) unmodelled(fn, "D3DSWAPEFFECT_COPY with this device layout");
    if (!drawn_without_multisampling(multisample)) unmodelled(fn, strf("multisample type %#x", multisample));
    if ((interval & 0x80000000u) && (!newer || !immediate)) unmodelled(fn, "D3DPRESENT_INTERVAL_IMMEDIATE");

    auto d = std::make_unique<Device>();
    d->config = d3d_config();
    d->frames_shown = frames_shown();
    d->width = width;
    d->height = height;
    d->copy_swap = copy_swap;
    d->supplied_frames = supplied;
    d->samples_x = std::max(1u, (multisample >> 4) & 0xF), d->samples_y = std::max(1u, multisample & 0xF);  // 0x1121: 2 across, 1 down
    d->interval = frame_interval(interval);
    gfx::Config gc;
    gc.width = width;
    gc.height = height;
    gc.back_buffers = count;
    gc.depth_stencil = auto_depth != 0;
    gc.packed_2x_back_buffer = supplied_samples || (g_d3d_addresses == &kCrashD3d && multisample == 0x1121);
    gc.quincunx_resolve = gc.packed_2x_back_buffer && multisample == 0x1121;
    gc.gpu = d->config.gpu;
    gc.pipeline_cache = d->config.pipeline_cache;
    gc.background_thread = host::sched::run_behind;
    if (d->config.settings) gc.card = d->config.settings->graphics_card;
    // Hit & Run draws with these from its first 3D scene on. Three of them
    // were made in that scene's first frame, which took 78 to 142 ms.
    if (is_hit_and_run_d3d()) gc.vertex_planes = 0x839F;  // 0 to 4, 7 to 9 and 15
    if (platform::Window* w = d->config.window) {
        gc.surface.instance_extensions = w->vulkan_instance_extensions();
        gc.surface.loader = w->vulkan_loader();
        gc.surface.create = [w](void* instance, std::string* error) { return w->create_surface(instance, error); };
        gc.surface.size = [w](uint32_t* pw, uint32_t* ph) {
            if (w->minimized()) *pw = *ph = 0;
            else w->pixel_size(pw, ph);
        };
    }
    std::string error;
    qilin::start_step("the game asks for its picture");
    d->renderer = gfx::Renderer::create(gc, &error);
    qilin::start_step("the graphics card");
    if (!d->renderer) {
        std::fflush(stdout);
        qilin::say_build_line(stderr);
        qilin::log_error("qilin: can't start the renderer: %s\n", error.c_str());
        host::shutdown_player();  // the sound and controllers, which are up already
        qilin::notify_stop(("The game can't draw: " + error).c_str());
#if defined(QILIN_IOS)
        platform::ios::show_fatal(("The game can't draw: " + error).c_str());
#endif
        std::exit(3);
    }
#if defined(QILIN_IOS)
    // From here the app's going to the background waits for the game to
    // park (window.hpp), giving it the processor to get there.
    if (platform::Window* w = d->config.window) w->set_park_pause([] { guest_pause(std::chrono::milliseconds(5)); });
#else
    if (platform::Window* w = d->config.window) w->set_away(app_away);
#endif
    // Its work on a thread of its own (gfx::make_threaded, GBTGhoulies'
    // 0.51.0): this thread translates the game's calls and goes on with the
    // game. Off on Apple's systems for now (the window's calls belong on the
    // main thread there), and with QILIN_RENDER_THREAD=0;
    // QILIN_RENDER_THREAD=1 turns it on.
    {
        const char* e = std::getenv("QILIN_RENDER_THREAD");
#if defined(__APPLE__)
        const bool threaded = e && *e == '1';
#else
        const bool threaded = !e || *e != '0';
#endif
        if (threaded) d->renderer = gfx::make_threaded(std::move(d->renderer));
    }
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 256; ++i) d->gamma[k][i] = uint8_t(i);
    if (d->config.settings) apply_settings(*d, *d->config.settings);
    update_aspect(c, *d, true);
    d->epoch = d->clock_read = host::clock::now();
    g_device = d.release();
    Device& dv = *g_device;
    dv.track.page_gen.assign(size_t(c.mem_size >> kTrackPageBits), 0);
    dv.track.draw_thread = c.fs_base;

    // Direct3D_CreateDevice itself.
    const uint32_t dev = device_storage();
    if (!ld(c, g_d3d_addresses->push_buffer_size)) st(c, g_d3d_addresses->push_buffer_size, 0x80000);
    if (!ld(c, g_d3d_addresses->kickoff_size)) st(c, g_d3d_addresses->kickoff_size, 0x8000);
    st(c, device_flags(), ld(c, device_flags()) | (behaviour & 0x10u));
    st(c, g_d3d_addresses->global_device, dev);
    if (g_d3d_addresses->global_device_copy) st(c, g_d3d_addresses->global_device_copy, dev);
    st(c, g_d3d_addresses->device_made, 1);
    // The device's set-up (0x1598C0), less the GPU's: its push buffer is
    // the sink; everything is dirty.
    init_push_sink(c, dv);
    st(c, g_d3d_addresses->dirty_flags, ld(c, g_d3d_addresses->dirty_flags) | fields.initial_dirty);
    host::call_guest(c, g_d3d_addresses->initial_methods, {});
    const uint32_t status = allocate_guest_frames(c, pp);
    if (int32_t(status) < 0) unmodelled(fn, strf("the frame buffers' allocation failing (%08X)", status));
    link_guest_frames(c, dv);
    if (supplied) upload_supplied_frames(c, dv);
    st(c, dev + fields.vs, g_d3d_addresses->fixed_function_shader);
    if (newer) host::call_guest(c, g_d3d_addresses->set_vertex_shader, {4});  // the XDK initializes XYZRHW before XYZ
    host::call_guest(c, g_d3d_addresses->set_vertex_shader, {2});  // D3DFVF_XYZ
    host::call_guest(c, g_d3d_addresses->set_render_target, {dv.frame_buffers[dv.renderer->back_index()], dv.depth});
    host::call_guest(c, g_d3d_addresses->default_state, {});
    // The display's gamma ramps (the hardware set-up leaves the first an
    // identity, which GetGammaRamp, lifted, reads back), the reference count.
    for (uint32_t slot = 0; slot < 2; ++slot)
        for (uint32_t k = 0; k < 3; ++k)
            for (uint32_t i = 0; i < 256; ++i) rt::st8(mem(c), dev + fields.gamma_ramps + 0x300 * slot + 256 * k + i, uint8_t(i), 0);
    st(c, dev + fields.gamma_current, 0);
    st(c, dev + fields.refs, 1);
    if (newer) {
        constexpr float black[4]{};
        const uint32_t flags = gfx::kClearColor | (dv.depth ? gfx::kClearDepth | gfx::kClearStencil : 0u);
        dv.renderer->clear(nullptr, 0, flags, black, 1.0f, 0);
    } else {
        clear_target(c, dv, 0, 0, kClearTarget | kClearZBuffer | kClearStencil, 0, 1.0f, 0);
    }

    qilin::log_out("qilin_run: D3D device %ux%u, %u back buffer%s, %s, presentation interval %u, multisample type %#x, swap effect %u; Vulkan on %s\n",
                width, height, count, count == 1 ? "" : "s",
                !auto_depth ? "no depth buffer" : depth_format == kFmtD16 || depth_format == kFmtLinD16 ? "D16 depth" : "D24S8 depth",
                dv.interval, multisample, ld(c, pp + present.swap_effect), dv.renderer->device_name().c_str());
    if (out) st(c, out, dev);
    ret(c, 0, 24);  // D3D_OK
}

// Rebuild the guest's implicit buffers with the stock memory routines. The
// host color images use the same format for both 16-bit and 32-bit displays.
void reset(rt::Context& c) {
    static constexpr const char* fn = "D3DDevice_Reset";
    constexpr uint32_t invalid_call = 0x8876086C;
    constexpr uint32_t out_of_video_memory = 0x8876017C;
    Device& d = device(fn);
    const uint32_t pp = arg(c, 0);
    if (!pp) return ret(c, invalid_call, 4);
    const uint32_t width = ld(c, pp), height = ld(c, pp + 4), count = std::max<uint32_t>(ld(c, pp + 12), 1);
    const PresentFields& present = present_fields();
    const uint32_t multisample = ld(c, pp + present.multisample), interval = ld(c, pp + present.interval);
    const bool supplied = external_frame_buffers(c, pp);
    const bool auto_depth = ld(c, pp + (supplied ? 64 : present.auto_depth)) != 0;
    const bool supplied_samples = supplied && packed_2x_samples(multisample);
    const bool packed = supplied_samples || (g_d3d_addresses == &kCrashD3d && multisample == 0x1121);
    const uint32_t swap_effect = ld(c, pp + present.swap_effect);
    const bool copy_swap = swap_effect == 3;
    if (width > 4096 || height > 4096 || count > 2 || !d.renderer->supports_frame_buffers(width, height, count, packed) ||
        (!supplied && auto_depth && !frame_depth_format(ld(c, pp + present.depth_format))) || !frame_color_format(ld(c, pp + 8)) ||
        !drawn_without_multisampling(multisample) || swap_effect > 3 ||
        (copy_swap && !supplied_samples && (!g_d3d_addresses->newer_device || count != 1)) ||
        (supplied && !valid_supplied_frames(c, pp, count, &d)) ||
        ((interval & 0x80000000u) && (!g_d3d_addresses->newer_device || interval != 0x80000000u)))
        return ret(c, invalid_call, 4);

    d.renderer->flush();
    d.back_buffer_snapshot_valid = false;
    if (d.back_buffer_snapshot.id) d.renderer->destroy_texture(d.back_buffer_snapshot.id);
    d.back_buffer_snapshot = {};
    if (d.device_depth.packed.id) d.renderer->destroy_texture(d.device_depth.packed.id);
    d.device_depth = {};
    if (d.supplied_frames) return_supplied_frames(c, d);
    c.ecx = device_storage();
    host::call_guest(c, g_d3d_addresses->free_frame_buffers, {});
    d.cpu_frames.clear();
    d.supplied_depth_hash.reset();
    d.frame_buffers.clear();
    d.depth = 0;
    const uint32_t status = allocate_guest_frames(c, pp);
    const bool guest_failed = int32_t(status) < 0;
    const bool quincunx = packed && multisample == 0x1121;
    if (guest_failed || d.renderer->reconfigure_frame_buffers(width, height, count, auto_depth, packed, quincunx) != gfx::Renderer::FrameBufferStatus::Ready) {
        c.ecx = device_storage();
        host::call_guest(c, g_d3d_addresses->free_frame_buffers, {});
        return ret(c, guest_failed ? status : out_of_video_memory, 4);
    }
    link_guest_frames(c, d);
    d.width = width;
    d.height = height;
    d.copy_swap = copy_swap;
    d.supplied_frames = supplied;
    if (supplied) upload_supplied_frames(c, d);
    d.samples_x = std::max(1u, (multisample >> 4) & 0xF);
    d.samples_y = std::max(1u, multisample & 0xF);
    d.interval = frame_interval(interval);
    d.next_frame = {};
    d.last_refresh = {};
    d.flat_now.clear();
    d.flat_before.clear();
    d.flat_earlier.clear();
    d.flat_hud.clear();
    d.flat_picture.clear();
    d.wide_now.clear();
    d.wide_before.clear();
    d.race_now = d.race_before = false;
    d.race_hud_now = d.race_hud_before = false;
    d.hud_minimap.reset();
    d.card_now.reset(), d.card_before.reset();
    d.split_now = d.split_before = hud::Split::None;
    d.steady_edges = {};  // (in the old frame's pixels)
    host::call_guest(c, g_d3d_addresses->set_render_target, {d.frame_buffers[d.renderer->back_index()], d.depth});
    clear_target(c, d, 0, 0, kClearTarget | kClearZBuffer | kClearStencil, 0, 1.0f, 0);
    ret(c, 0, 4);
}

// ---------------------------------------------------------------- what the CPU writes
// Textures and vertex streams are uploaded once and used again while their
// guest memory is unchanged. Rather than comparing that memory every frame,
// the game's own Direct3D calls say when it can change (docs/graphics.md,
// "What the CPU writes", has the reading of this game's code behind it):
// - every lock of a texture, surface or vertex buffer is seen here (the
//   texture and surface locks reach D3D_BlockOnResource: the game never
//   passes the flag that skips it; vertex buffer locks are native), as are
//   destroys (D3D_BlockOnResource again) and CopyRects' CPU copies;
// - every CPU write into a live resource's memory happens between a lock of
//   it and the next draw that uses it, on the thread that draws.
// A write event stamps the memory it covers with a new generation; a
// texture or vertex run is compared again only when its memory carries a
// stamp newer than its last comparison. Where that can't be relied on, it
// is compared once a frame, as it always was: memory a destroyed resource
// had (anything may write it until a resource there is locked again),
// memory locked by a thread that doesn't draw, and everything once a
// second thread draws. QILIN_CHECK_TRACKING=1 compares everything as well
// and stops at the first change the tracking missed; QILIN_TRACE_LOCKS=1
// logs each write event with the game's return addresses on the stack.
// D3DCOMMON_TYPE (Common bits 16-18) in this XDK.

bool check_tracking() {
    static const bool on = [] { const char* e = std::getenv("QILIN_CHECK_TRACKING"); return e && *e == '1'; }();
    return on;
}
bool trace_locks() {
    static const bool on = [] { const char* e = std::getenv("QILIN_TRACE_LOCKS"); return e && *e == '1'; }();
    return on;
}

// Interval sets of guest memory, [lo, hi) by lo, kept disjoint.
void ranges_add(std::map<uint32_t, uint32_t>& set, uint32_t lo, uint32_t hi) {
    auto it = set.upper_bound(lo);
    if (it != set.begin() && std::prev(it)->second >= lo) --it;
    while (it != set.end() && it->first <= hi) {
        lo = std::min(lo, it->first), hi = std::max(hi, it->second);
        it = set.erase(it);
    }
    set.emplace(lo, hi);
}
void ranges_remove(std::map<uint32_t, uint32_t>& set, uint32_t lo, uint32_t hi) {
    auto it = set.upper_bound(lo);
    if (it != set.begin()) --it;
    while (it != set.end() && it->first < hi) {
        const uint32_t a = it->first, b = it->second;
        if (b <= lo) {
            ++it;
            continue;
        }
        it = set.erase(it);
        if (a < lo) set.emplace(a, lo);
        if (b > hi) it = std::next(set.emplace(hi, b).first);
    }
}
bool ranges_overlap(const std::map<uint32_t, uint32_t>& set, uint32_t lo, uint32_t hi) {
    if (set.empty()) return false;
    auto it = set.upper_bound(lo);
    if (it != set.end() && it->first < hi) return true;
    return it != set.begin() && std::prev(it)->second > lo;
}

// The address the tracking keeps a page under: the kernel's two RAM windows
// (0x80000000, 0xF0000000) are aliases of RAM's physical pages, kept under
// RAM's own address. The title's virtual memory above RAM (below
// 0x80000000) is its own.
uint32_t tracked_address(uint32_t a) { return a >= rt::kRamCachedAlias ? a & 0x0FFFFFFFu : a; }
uint64_t track_changed_pages(Device::Tracking& t, uint32_t lo, uint64_t bytes) {
    const uint64_t gen = t.paged = ++t.gen;
    const uint64_t hi = std::min<uint64_t>(uint64_t(lo) + bytes, uint64_t(t.page_gen.size()) << kTrackPageBits);
    if (lo < hi)
        for (uint64_t p = lo >> kTrackPageBits; p <= (hi - 1) >> kTrackPageBits; ++p) t.page_gen[size_t(p)] = gen;
    return hi;
}

// Guest memory [lo, lo + bytes) written, or about to be, by the CPU.
// `freed`: a destroy, after which anything may write it; `foreign`: by a
// thread that doesn't draw, whose writes may come at any time.
void track_write(Device& d, uint32_t lo, uint64_t bytes, bool freed, bool foreign) {
    Device::Tracking& t = d.track;
    lo = tracked_address(lo);
    const uint64_t hi = track_changed_pages(t, lo, bytes);
    if (lo >= hi) return;
    // (A destroy ends another thread's writes too: they were to the resource
    // that's gone. Without that, memory a loading thread once locked was
    // compared every frame for the rest of the session.)
    if (freed) ranges_remove(t.foreign, lo, uint32_t(hi)), ranges_add(t.freed, lo, uint32_t(hi));
    else if (foreign) ranges_add(t.foreign, lo, uint32_t(hi));
    else ranges_remove(t.freed, lo, uint32_t(hi));  // a resource there again, locked
}
void track_everything(Device& d) { d.track.everything = d.track.paged = ++d.track.gen; }

// How a resource's memory stands against its last comparison (`seen`, a
// generation; 0 for none): unchanged, to compare, or to compare once a
// frame (the old way, where the tracking can't vouch for it).
enum class Since { Same, Compare, EachFrame };
Since texture_since(const Device& d, uint32_t lo, uint64_t bytes, uint64_t seen) {
    const Device::Tracking& t = d.track;
    if (!t.exact) return Since::EachFrame;
    // Nothing paged since (the open ranges change only with pages): as it was.
    if (seen && seen >= t.paged) return Since::Same;
    lo = tracked_address(lo);
    const uint64_t hi = std::min<uint64_t>(uint64_t(lo) + bytes, uint64_t(t.page_gen.size()) << kTrackPageBits);
    if (lo >= hi || ranges_overlap(t.freed, lo, uint32_t(hi)) || ranges_overlap(t.foreign, lo, uint32_t(hi))) return Since::EachFrame;
    if (!seen || t.everything > seen) return Since::Compare;
    for (uint64_t p = lo >> kTrackPageBits; p <= (hi - 1) >> kTrackPageBits; ++p)
        if (t.page_gen[size_t(p)] > seen) return Since::Compare;
    return Since::Same;
}
Since buffer_since(const Device& d, const Device::TrackedBuffer& b, uint64_t seen) {
    const Device::Tracking& t = d.track;
    if (!t.exact || b.freed || b.foreign) return Since::EachFrame;
    if (!seen || t.everything > seen) return Since::Compare;
    return b.gen > seen ? Since::Compare : Since::Same;
}
// Whether a surface's memory is hashed again: not while the tracking vouches
// for it, whatever else was locked since; where it can't, once a frame and
// after every lock.
bool surface_compared(const Device& d, Since s, uint32_t checked_swap, uint32_t checked_epoch) {
    return s == Since::Compare || (s == Since::EachFrame && (checked_swap != d.swaps || checked_epoch != d.memory_epoch));
}
// The generation a comparison made now vouches for (0 where the tracking doesn't).
uint64_t seen_now(const Device& d, Since s) { return s == Since::EachFrame ? 0 : d.track.gen; }

[[noreturn]] void tracking_missed(const Device& d, const char* what, uint32_t at) {
    unmodelled("QILIN_CHECK_TRACKING",
               strf("%s at %08X changed by swap %u with no lock, destroy or copy seen since it was last compared", what, at, d.swaps));
}

// The game's return addresses on the guest stack (its code section's), for QILIN_TRACE_LOCKS.
std::string stack_trail(const rt::Context& c) {
    std::string out;
    int n = 0;
    for (uint32_t a = c.esp; a < c.esp + 0x600 && n < 8; a += 4) {
        const uint32_t v = ld(c, a);
        if (v >= 0x11000 && v < 0x158F00) out += strf(" %X", v), ++n;
    }
    return out;
}

// A lock or destroy of a resource (D3D_BlockOnResource, the vertex buffer
// lock) as a write event over its memory.
void track_resource(rt::Context& c, Device& d, uint32_t resource, bool destroy) {
    Device::Tracking& t = d.track;
    const bool foreign = c.fs_base != t.draw_thread;
    const uint32_t common = ld(c, resource), type = common & kTypeMask, data = ld(c, resource + 4);
    uint64_t bytes = 0;
    if (type == kTypeVertexBuffer) {
        Device::TrackedBuffer& b = t.buffers[data];
        b.gen = ++t.gen;
        if (destroy) b.freed = true, b.foreign = false;
        else if (foreign) b.foreign = true;
        else b.freed = false;
    } else if (type == kTypeTexture || type == kTypeSurface) {
        gfx::TextureShape shape;
        std::string why;
        if (gfx::texture_shape(ld(c, resource + 12), ld(c, resource + 16), &shape, &why)) {
            bytes = shape.bytes;
            track_write(d, data, bytes, destroy, foreign);
        } else {
            track_everything(d);
        }
    }
    // Index buffers and push buffers aren't kept (indices are read at each
    // draw), nor palettes (a palettized texture's key has its entries).
    if (trace_locks())
        qilin::log_error("qilin: lock %u %s thread=%08X res=%08X common=%08X data=%08X bytes=%llu%s\n", d.swaps,
                     destroy ? "destroy" : "lock", c.fs_base, resource, common, data, static_cast<unsigned long long>(bytes),
                     stack_trail(c).c_str());
}

// ---------------------------------------------------------------- waiting for the GPU
// The renderer finishes a frame's work before Swap returns and copies what
// a draw reads when it is recorded, so the GPU never holds guest memory and
// no fence the game can name is outstanding: the original's waits return
// at once. What stays of them is the CPU's side: a lock or a destroy (both
// reach D3D_BlockOnResource or the lock's wait, 0x15E3B0) may change a
// resource's memory, and a frame buffer the CPU is about to read or write
// has its image copied into guest memory first (cpu_frame_to_guest).
void cpu_frame_to_guest(rt::Context& c, Device& d, uint32_t index);
bool cpu_supplied_depth_to_guest(rt::Context& c, Device& d);
void sweep_vertex_runs(Device& d, uint32_t idle);
// Frames for an age given at 60 a second: as many more as are shown now.
// Counted in frames alone, at 240 a second what was out of sight for half a
// second left the vertex arena (converted all again on looking back), and a
// texture was decoded again after 2.5 s away instead of 10.
uint32_t swaps_for(const Device& d, uint32_t at_sixty) {
    return uint32_t(float(at_sixty) * std::clamp(d.swaps_a_second / 60.0f, 1.0f, 40.0f));
}
void measure_swap_rate(Device& d) {
    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::chrono::duration<float>(now - d.rate_from).count();
    if (seconds < 1) return;
    // (Over a long gap, a pause or the menu, the rate isn't the game's: kept.)
    if (d.rate_from_swap && seconds < 5) d.swaps_a_second = float(d.swaps - d.rate_from_swap) / seconds;
    d.rate_from = now, d.rate_from_swap = d.swaps;
}
void sweep_textures(Device& d);
void give_memory_back(Device& d);
void flush_cpu_frames(rt::Context& c, Device& d);
void hand_back_target(rt::Context& c, Device& d, uint32_t data);
Device::TargetTexture& texture_target(rt::Context& c, Device& d, uint32_t data, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pitch);

void cpu_may_write(rt::Context& c, uint32_t resource, bool destroy) {
    if (!g_device) return;
    ++g_device->memory_epoch;
    // A texture the GPU drew or copied into: its texels come back to guest
    // memory before the CPU touches them.
    hand_back_target(c, *g_device, ld(c, resource + 4));
    const int frame = frame_buffer_index(c, *g_device, resource);
    if (frame >= 0) {
        // Locked again with no draw between: what the CPU wrote since the
        // last lock is newer than the image, and goes into it first.
        if (g_device->supplied_depth_hash || !g_device->cpu_frames.empty()) flush_cpu_frames(c, *g_device);
        cpu_frame_to_guest(c, *g_device, uint32_t(frame));
    }
    else if (g_device->supplied_frames && (resource == g_device->depth || same_surface_backing(c, resource, g_device->depth))) {
        flush_cpu_frames(c, *g_device);
        cpu_supplied_depth_to_guest(c, *g_device);
    }
    track_resource(c, *g_device, resource, destroy);
}

// VOID D3D_BlockOnResource(D3DResource*), and the lock's wait (0x15E3B0,
// the same for one resource). D3D_DestroyResource calls it before freeing
// the memory; any other caller is a lock.
void block_on_resource(rt::Context& c) {
    const uint32_t from = ld(c, c.esp);
    const auto& calls = g_d3d_addresses->resource_calls;
    const bool destroy = from == calls[0];
    const bool lock = from == calls[1] || from == calls[2];
    if (!destroy && !lock && trace_locks())
        qilin::log_error("qilin: D3D_BlockOnResource from %08X\n", from);
    cpu_may_write(c, arg(c, 0), destroy);
    ret(c, c.eax, 4);
}

// VOID D3D_BlockOnTime(DWORD Time, BOOL): every time has passed.
void block_on_time(rt::Context& c) { ret(c, c.eax, 8); }
// The alpha kit's takes the time alone.
void block_on_time_early(rt::Context& c) { ret(c, c.eax, 4); }
// VOID CDevice::KickOff() (this: the device): the GPU starts on what was queued; nothing is queued.
void kick_off(rt::Context& c) { ret(c, c.eax, 0); }
// VOID D3D_KickOffAndWaitForIdle(), also exposed as D3DDevice_BlockUntilIdle.
void kick_off_and_wait(rt::Context& c) {
    if (g_device) g_device->renderer->block_until_idle();  // (through the render thread: no wait)
    ret(c, c.eax, 0);
}

// Dark Summit polls the submitted GPU queue before its blocking wait.
void is_busy(rt::Context& c) {
    // GPU fence completion depends on host load. In virtual time, finish the
    // queue without charging guest time instead of exposing variable poll counts.
    if (g_device && host::clock::is_virtual()) {
        g_device->renderer->finish();
        return ret(c, 0, 0);
    }
    ret(c, g_device && g_device->renderer->busy() ? 1 : 0, 0);
}

void begin_visibility_test(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_BeginVisibilityTest";
    Device& d = device(fn);
    d.renderer->begin_visibility_test();
    d.visibility_open = true, d.visibility_area = 0;
    ret(c, c.eax, 0);
}

void end_visibility_test(rt::Context& c) {
    constexpr uint32_t invalid_call = 0x8876086C;
    Device& d = device("D3DDevice_EndVisibilityTest");
    auto& renderer = *d.renderer;
    if (!renderer.end_visibility_test(arg(c, 0))) return ret(c, invalid_call, 4);
    if (std::exchange(d.visibility_open, false) && !renderer.counts_visibility()) d.visibility_areas[arg(c, 0)] = d.visibility_area;
    // The older XDK used by Road Rage and Dark Summit submits the report at End.
    if (!g_d3d_addresses->newer_device) renderer.flush();
    ret(c, 0, 4);
}

void get_visibility_test_result(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_GetVisibilityTestResult";
    constexpr uint32_t incomplete = 0x88760828;
    constexpr uint32_t invalid_call = 0x8876086C;
    const uint32_t index = arg(c, 0), count = arg(c, 1), timestamp = arg(c, 2);
    if (timestamp) unmodelled(fn, "a GPU timestamp request");
    if (!count) return ret(c, invalid_call, 12);

    uint64_t samples = 0;
    using Status = gfx::Renderer::VisibilityStatus;
    auto& renderer = *device(fn).renderer;
    auto status = renderer.visibility_test_result(index, samples);
    if (status == Status::Pending && host::clock::is_virtual()) {
        renderer.finish();
        status = renderer.visibility_test_result(index, samples);
    }
    switch (status) {
        case Status::Missing: return ret(c, invalid_call, 12);
        case Status::Pending: return ret(c, incomplete, 12);
        case Status::Ready:
            // (A GPU that only says whether any was seen: then all that was drawn was.)
            if (samples && !renderer.counts_visibility()) samples = uint64_t(std::clamp(device(fn).visibility_areas[index], 1.0, 4e9));
            st(c, count, uint32_t(std::min<uint64_t>(samples, UINT32_MAX)));
            return ret(c, 0, 12);
    }
}

// These two display filters affect the console's analog TV encoder.
void tv_encoder_filter(rt::Context& c) { ret(c, c.eax, 4); }
// VOID D3DDevice_SetTile(DWORD Index, CONST D3DTILE*): the memory
// controller's tiling of a frame or depth buffer, the hardware's alone.
// Only the device's set-up calls it here.
void set_tile(rt::Context& c) { ret(c, 0, 8); }

// HRESULT D3DVertexBuffer_Lock(D3DVertexBuffer*, UINT OffsetToLock, UINT
//     SizeToLock, BYTE** ppbData, DWORD Flags): the data's address in the
// contiguous-memory window plus the offset, as the original (0x165480)
// returns it. The original waits for the GPU first unless the flags say
// not to (0xA0), and without D3DLOCK_NOOVERWRITE (0x10) also has the GPU
// drop its vertex cache: neither matters with no GPU behind it. The
// vertices may change: compared again at their next draw.
void vertex_buffer_lock(rt::Context& c) {
    if (g_device) ++g_device->memory_epoch, track_resource(c, *g_device, arg(c, 0), false);
    st(c, arg(c, 3), (ld(c, arg(c, 0) + 4) | rt::kRamCachedAlias) + arg(c, 1));
    ret(c, 0, 20);
}

// HRESULT D3DPalette_Lock(D3DPalette*, D3DCOLOR** ppColors, DWORD Flags):
// the entries' address in the contiguous-memory window, as the original
// (0x1653F0) returns it.
void palette_lock(rt::Context& c) {
    if (g_device) ++g_device->memory_epoch;
    st(c, arg(c, 1), ld(c, arg(c, 0) + 4) | rt::kRamCachedAlias);
    ret(c, 0, 12);
}

// The Xbox Lock2 variants return the cached address directly. Both wait
// for the GPU unless their flags permit skipping the wait.
void resource_lock2(rt::Context& c) {
    const uint32_t resource = arg(c, 0);
    cpu_may_write(c, resource, false);
    ret(c, ld(c, resource + 4) | rt::kRamCachedAlias, 8);
}

// The alpha kit's own teardown waits for the push buffer's hardware between
// its releases, so they are made here: the frame buffers, then the device's
// reference to what is still set, and its lights.
void release_early_resources(rt::Context& c) {
    using namespace road_rage_e3;
    const uint32_t dev = device_storage();
    c.ecx = dev;
    host::call_guest(c, kD3dFreeFrameBuffers, {});
    const auto release = [&](uint32_t at) {
        if (const uint32_t resource = ld(c, at)) st(c, at, 0), host::call_guest(c, kD3dInternalRelease, {resource});
    };
    release(dev + kD3dIndexBufferOffset);
    for (uint32_t stage = 0; stage < 4; ++stage) release(dev + kD3dTexturesOffset + 4 * stage), release(dev + kD3dPalettesOffset + 4 * stage);
    for (uint32_t stream = 0; stream < 16; ++stream) release(kD3dStreams + 12 * stream + 8);
    if (const uint32_t lights = ld(c, dev + kD3dLightsOffset)) host::call_guest(c, kLocalFree, {lights});
    std::memset(c.mem + kD3dStreams, 0, 16 * 12);
}

void device_release(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_Release";
    Device& d = device(fn);
    const uint32_t dev = device_storage(), refs_at = dev + boot_fields().refs;
    const uint32_t refs = ld(c, refs_at);
    if (!refs) unmodelled(fn, "an already released device");
    if (refs > 1) {
        st(c, refs_at, refs - 1);
        return ret(c, refs - 1, 0);
    }

    const DeviceTeardown& teardown = g_d3d_addresses->teardown;
    if (ld(c, dev + teardown.hardware_aperture) || ld(c, dev + teardown.report_0) || ld(c, dev + teardown.report_1) ||
        ld(c, teardown.private_data))
        unmodelled(fn, "an active Xbox display queue or D3D private-data callbacks");

    if (d.supplied_frames) return_supplied_frames(c, d);
    else flush_cpu_frames(c, d);
    d.renderer->flush();
    // The SDK uses the push cursor to decide whether to drain a hardware
    // ring. The host sink has no ring, and the hardware display state is empty.
    // The remaining routine drops stock references and frees guest allocations.
    st(c, dev, 0);
    c.ecx = dev;
    if (early_device()) release_early_resources(c);
    else host::call_guest(c, teardown.resources, {});
    if (!vm().release(d.push_sink)) unmodelled(fn, "a missing host push-buffer allocation");
    st(c, g_d3d_addresses->global_device, 0);
    if (g_d3d_addresses->global_device_copy) st(c, g_d3d_addresses->global_device_copy, 0);
    std::memset(c.mem + dev, 0, teardown.device_bytes);
    shutdown_d3d();
    ret(c, 0, 0);
}

// VOID D3DDevice_SetGammaRamp(DWORD Flags, CONST D3DGAMMARAMP*): the
// display's ramp, 256 entries per channel (red, green, blue, a byte each).
// As the original (0x15B200) it goes into the device's ramp for the frame
// being drawn (the swap count's parity), which GetGammaRamp (lifted) reads
// back, to be taken at the next vblank (or at once with D3DSGR_IMMEDIATE,
// the same thing here). It applies to what's shown from the next frame:
// the window shows frames through it, and frames written with
// --dump-frames go through it.
void set_gamma_ramp(rt::Context& c) {
    Device& d = device("D3DDevice_SetGammaRamp");
    const BootFields& fields = boot_fields();
    const uint32_t dev = device_storage();
    const uint32_t ramp = arg(c, 1), slot = ld(c, dev + fields.swap_count) & 1;
    if (g_d3d_addresses->newer_device) {
        const uint32_t current = ld(c, dev + fields.gamma_current);
        if (current < 2) {
            const rt::Mem m = mem(c);
            const uint32_t previous = dev + fields.gamma_ramps + 0x300 * current;
            rt::check(m, ramp, sizeof d.gamma, 0);
            rt::check(m, previous, sizeof d.gamma, 0);
            if (std::memcmp(m.base + ramp, m.base + previous, sizeof d.gamma) == 0)
                return ret(c, c.eax, 8);
        }
    }
    for (uint32_t k = 0; k < 3; ++k)
        for (uint32_t i = 0; i < 256; ++i) {
            d.gamma[k][i] = rt::ld8(mem(c), ramp + k * 256 + i, 0);
            rt::st8(mem(c), dev + fields.gamma_ramps + 0x300 * slot + k * 256 + i, d.gamma[k][i], 0);
        }
    st(c, dev + fields.gamma_current, slot);
    if (!(arg(c, 0) & 2)) st(c, dev + fields.gamma_pending + 4 * slot, 1);
    d.renderer->set_gamma_ramp(d.gamma);
    ret(c, c.eax, 8);
}

std::pair<uint32_t, uint32_t> apply_target(rt::Context& c, Device& d, const char* fn);
void hand_back_target(rt::Context& c, Device& d, uint32_t data);
bool trace_draws(const Device& d) {
    static const std::pair<uint32_t, uint32_t> range = [] {
        const char* e = std::getenv("QILIN_TRACE_DRAWS");
        if (!e || !*e) return std::pair<uint32_t, uint32_t>{1, 0};
        char* end = nullptr;
        const uint32_t a = uint32_t(std::strtoul(e, &end, 10));
        return std::pair<uint32_t, uint32_t>{a, *end == ',' ? uint32_t(std::strtoul(end + 1, nullptr, 10)) : a};
    }();
    return gfx::capture::active() || (d.swaps >= range.first && d.swaps <= range.second);
}

// QILIN_TRACE_MATCH=a|b: only the lines with one of them in.
bool trace_wanted(const std::string& line) {
    static const char* match = std::getenv("QILIN_TRACE_MATCH");
    if (!match) return true;
    for (std::string_view m = match; !m.empty();) {
        const size_t bar = m.find('|');
        if (line.find(m.substr(0, bar)) != std::string::npos) return true;
        m = bar == std::string_view::npos ? std::string_view() : m.substr(bar + 1);
    }
    return false;
}
void trace_line(const std::string& line) {
    if (gfx::capture::line(line)) return;  // a capture's (F9), into its trace
    if (trace_wanted(line)) std::fputs(line.c_str(), stderr), g_trace_matched = true;
}

bool g_capture_wanted = false;  // a test run asks for a capture

// A test run (GBTGhoulies' 0.44): if the data folder has selftest.txt when
// the game starts, its lines are played, each "SECONDS what": `key NAME
// [held SECONDS]` holds a key (SDL's name, as in the settings file; a
// quarter of a second unless said), `capture` is F9, `quit` ends the run.
// Seconds count from the first frame, leaving out the frames a capture
// spans (each takes far longer than the game's step). The file is renamed
// selftest.ran first, so it runs once. It lets a build be tried on a
// player's machine, on their GPU, without them playing it: the log and the
// captures say what happened. (--press and --virtual-time are the
// repeatable kind, for a command line.)
struct TestStep {
    double at = 0;
    enum What : uint8_t { Down, Up, Capture, Quit } what = Down;
    std::string key;
};
void test_run(Device& d) {
    static std::vector<TestStep> steps;
    static size_t next = 0;
    static const auto began = std::chrono::steady_clock::now();
    static const bool loaded = [&] {
        if (d.config.settings_folder.empty()) return false;  // no data folder (a test program): not the working directory's
        const std::filesystem::path file = qilin::native_path(d.config.settings_folder) / "selftest.txt";
        std::ifstream in(file);
        if (!in) return false;
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            TestStep s;
            std::string what;
            if (!(words >> s.at >> what)) continue;
            if (what == "key") {
                double held = 0.25;
                std::string name, more;
                if (!(words >> name)) continue;
                // A name of two words ("Keypad 4", "Left Shift"), then perhaps the time held.
                while (words >> more) {
                    if (more == "held") words >> held;
                    else name += " " + more;
                }
                steps.push_back({s.at, TestStep::Down, name});
                steps.push_back({s.at + held, TestStep::Up, name});
            } else if (what == "capture") {
                steps.push_back({s.at, TestStep::Capture, {}});
            } else if (what == "quit") {
                steps.push_back({s.at, TestStep::Quit, {}});
            }
        }
        in.close();
        std::ranges::stable_sort(steps, {}, &TestStep::at);
        std::error_code ec;
        std::filesystem::rename(file, std::filesystem::path(file).replace_extension(".ran"), ec);
        qilin::log_out("qilin_run: a test run from %s: %zu steps\n", qilin::utf8_path(file).c_str(), steps.size());
        std::fflush(stdout);
        return true;
    }();
    if (!loaded) return;
    // The script's clock stands still through a capture: a captured frame
    // takes from hundreds of milliseconds to seconds, and on the wall clock
    // the steps after it would land while the game had barely moved.
    static auto last = began;
    static double now = 0;
    const auto tick = std::chrono::steady_clock::now();
    if (!gfx::capture::active()) now += std::chrono::duration<double>(tick - last).count();
    last = tick;
    for (; next < steps.size() && steps[next].at <= now; ++next) {
        const TestStep& s = steps[next];
        switch (s.what) {
            case TestStep::Down:
            case TestStep::Up:
                if (!platform::hold_key(s.key, s.what == TestStep::Down))
                    qilin::log_out("qilin_run: the test run names a key SDL doesn't know: %s\n", s.key.c_str());
                break;
            case TestStep::Capture: g_capture_wanted = true; break;
            case TestStep::Quit:
                std::fflush(stderr);
                qilin::log_out("qilin_run: the test run ended after %u frames\n", d.swaps);
                std::fflush(stdout);
                stop_run(d);
                break;
        }
    }
}

// F9 (the settings menu takes it): a capture of the next frames, begun at
// the Swap after it and ended kFrames later (gfx/capture.hpp), the menu
// showing where it went.
void capture_step(Device& d) {
    if (std::optional<std::string> done = gfx::capture::end_if_done(d.swaps)) {
        if (d.menu) d.menu->banner(*done);
        d.frame_began = {};  // its frames aren't long frames
        return;
    }
    // QILIN_CAPTURE=N: a capture as F9 makes one, from swap N (headless test runs, which have no menu).
    static const uint32_t scripted = [] {
        const char* e = std::getenv("QILIN_CAPTURE");
        return e && *e ? uint32_t(std::strtoul(e, nullptr, 10)) : 0u;
    }();
    const bool test_asked = std::exchange(g_capture_wanted, false) && !gfx::capture::active();
    const bool asked = (d.menu && d.menu->take_capture()) || (scripted && d.swaps == scripted) || test_asked;
    if (gfx::capture::active() || !asked) return;
    const platform::Settings* s = d.config.settings;
    const std::string header =
        strf("SimsponsRoadRage--QilinRecomp on %s; render scale %ux%u, aspect %u:%u, frame rate setting %d, vsync %d, smaa %d, fsr %d; "
             "draws numbered %u to %u, each shown in the frame numbered one more\n",
             d.renderer->device_name().c_str(), d.renderer->resolution_scale_x(), d.renderer->resolution_scale_y(), s ? s->aspect_w : 0u,
             s ? s->aspect_h : 0u, s ? int(s->frame_rate) : -1, s ? int(s->vsync) : -1, s ? int(s->smaa) : -1, s ? int(s->fsr) : -1, d.swaps,
             d.swaps + gfx::capture::kFrames - 1);
    const std::filesystem::path folder = qilin::native_path(d.config.settings_folder);
    if (gfx::capture::begin(folder, d.swaps, header, true)) {  // with the program's output
        const std::filesystem::path ini = platform::settings_file(folder);
        std::error_code ec;
        std::filesystem::copy_file(ini, gfx::capture::dir() / ini.filename(), ec);  // the settings as they are (none yet: nothing)
    }
}

// The race's map at a wide shape. The game draws it, flat and 3D, in a
// viewport of its own (45, 315, 125×125) that the picture's shape would
// stretch with the rest; any viewport inside a frame buffer less than half
// the frame across and down is taken as such an inset (split screens' views
// are a whole side long) and squeezed back to its shape, whole, about the
// screen's edge it's nearest, as the HUD's flat parts are placed (draw: the
// HUD setting), its clears with it. False where nothing is squeezed: 4:3,
// the HUD stretched, a full viewport, a texture target.
struct Squeeze {
    float k = 1.0f, about = 0.0f;  // screen x becomes about + (x - about) * k
    hud::Offset offset;
    int32_t x(int32_t v, bool up) const {
        const float s = about + (float(v) - about) * k + offset.x;
        return int32_t(up ? std::ceil(s) : std::floor(s));
    }
    int32_t y(int32_t v, bool up) const {
        return int32_t(up ? std::ceil(float(v) + offset.y) : std::floor(float(v) + offset.y));
    }
};
bool hit_and_run_aspect_override(const Device& d) {
    return is_hit_and_run_d3d() && d.config.native_aspect > 0 &&
           std::fabs(d.aspect - d.config.native_aspect) > 1e-3f;
}

bool hit_and_run_hud_viewport(rt::Context& c, const Device& d, uint32_t target_w, uint32_t target_h, hud::Rect* out) {
    if (!is_hit_and_run_d3d() || !(d.config.native_aspect > 0) || target_w != d.width || target_h != d.height) return false;
    const uint32_t vp = device_storage() + boot_fields().viewport;
    const uint32_t x = ld(c, vp), y = ld(c, vp + 4), w = ld(c, vp + 8), h = ld(c, vp + 12);
    // Gameplay's bottom-right minimap. Frontend and movie viewports are full size.
    if (!w || !h || 2 * w >= target_w || 2 * h >= target_h || x < target_w / 2 || y < target_h / 2) return false;
    *out = {float(x), float(x + w), float(y), float(y + h)};
    return true;
}

void note_hit_and_run_minimap(rt::Context& c, Device& d, uint32_t width, uint32_t height) {
    hud::Rect viewport;
    if (!d.race_now && hit_and_run_hud_viewport(c, d, width, height, &viewport)) {
        d.hud_minimap = viewport;
        d.flat_now.push_back(viewport);
        d.race_now = true;
    }
}

hud::Offset hit_and_run_hud_offset(const Device& d, const hud::Rect& r, uint32_t width, uint32_t height) {
    const auto* s = d.config.settings;
    if ((!d.race_before && !d.race_now) || !hud::usable(r, float(width), float(height))) return {};
    hud::Rect group = r;
    if (d.hud_minimap) {
        const auto& map = *d.hud_minimap;
        // The viewport and the overlapping frame sprites must use the
        // same bounds, regardless of which piece is drawn first.
        if (r[0] <= map[1] + 4 && r[1] >= map[0] - 4 && r[2] <= map[3] + 4 && r[3] >= map[2] - 4) group = map;
    }
    group = hud::text_line(hud::grown(group, d.flat_before, float(width), float(height)), d.flat_before, float(width), float(height));
    const float squeeze = d.config.native_aspect / d.aspect;
    const float share = hud::mission_corner_share(r, group, d.flat_before, float(width), float(height));
    if (share >= 0.0f) group = hud::mission_corner(float(width), float(height));
    hud::Offset offset;
    if (s && s->hud_placement == platform::Settings::HudPlacement::Custom)
        offset = hud::corner_inset(group, {}, float(width), float(height), squeeze, s->hud_inset_x, s->hud_inset_y);
    else
        offset = hud::native_margin_offset(group, float(width), float(height), squeeze);
    if (share >= 0.0f) offset.x *= share, offset.y *= share;
    return offset;
}

// The HUD placement "custom" (the settings menu's HUD section): Road Rage's
// race HUD in the corners moved to the insets asked for, each corner's
// pieces and the map together (hud::corner_placement).
bool road_rage_custom_hud(const Device& d) {
    return g_d3d_addresses == &kRoadRageD3d && d.config.settings &&
           d.config.settings->hud_placement == platform::Settings::HudPlacement::Custom;
}

// A Road Rage piece's custom placement in its player's view: `piece` is the
// line (or the board) that `drawn` is part of.
bool road_rage_corner(const Device& d, const hud::Rect& view, const hud::Rect& piece, const hud::Rect& drawn, float squeeze, hud::Placement* out,
                      bool map = false) {
    const platform::Settings& s = *d.config.settings;
    const bool whole = view[2] == 0 && view[0] == 0;
    const size_t steady = d.split() == hud::Split::None || (whole && view[1] == float(d.width) && view[3] == float(d.height)) ? 0 : whole ? 1 : 2;
    // The destination's picture isn't part of the corner it slides under: it
    // took the flag and the money down with it.
    const auto layout = hud::layout_of(drawn, d.flat_hud, d.flat_picture);
    if (steady == 0)
        return hud::corner_placement(piece, layout, view[1], view[3], squeeze, s.hud_inset_x, s.hud_inset_y, out, &d.steady_edges[0], d.vblanks, map);
    return hud::corner_placement_in(view, piece, layout, squeeze, s.hud_inset_x, s.hud_inset_y, out, &d.steady_edges[steady], d.vblanks, map);
}

// Where Road Rage is (road_rage_pages.hpp). The race's map alone doesn't tell:
// the game has a code that hides it, and the HUD went to the middle.
constexpr uint32_t kRoadRageContext = road_rage::kContext, kRoadRageFrontEnd = road_rage::kFrontEnd, kRoadRageInGame = road_rage::kInGame, kRoadRageRace = road_rage::kRace, kRoadRageLoading = road_rage::kLoading;
uint32_t road_rage_context(rt::Context& c) { return ld(c, early_device() ? road_rage_e3::kContext : kRoadRageContext); }
bool road_rage_front_end(rt::Context& c, const Device& d, uint32_t in_game) {
    if (d.race_now || d.race_before) return false;
    return !is_road_rage_d3d() || !(road_rage_context(c) & in_game);
}

// Its loading pages. Most of a race's loading is asked for a piece a frame too,
// so a page paced at 60 frames a second kept the disc waiting; what it took
// goes to the log.
bool road_rage_loading(rt::Context& c, Device& d) {
    if (!is_road_rage_d3d()) return false;
    const uint32_t draws = std::exchange(d.draws, 0);
    const bool loading = d.loading_page(road_rage_context(c), draws);
    if (loading) {
        if (!d.loading_frames++) d.loading_from = std::chrono::steady_clock::now();
    } else if (const uint32_t frames = std::exchange(d.loading_frames, 0)) {
        qilin::log_out("qilin_run: loading took %.2f s (%u frames)\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - d.loading_from).count(), frames);
    }
    return loading;
}

// The E3 2001 demo's front end, its title and its first pages are one
// composition with a soft blue frame painted around the 4:3 screen: a wider
// picture showed bits of scenery and bare sky past that frame. There the
// sides are black, and the pages keep the shape they were drawn for. So does
// the opening scene: its first view is a painted card, and the wipe at its end
// a hole in a black sheet, both as wide as a 4:3 screen and no wider.
void frame_demo_pages(rt::Context& c, Device& d) {
    const platform::Settings* s = d.config.settings;
    if (!early_device() || !s || s->hud == platform::Settings::Hud::Stretched || d.aspect <= 4.0f / 3.0f + 1e-3f) return;
    if (!d.frame_drew || !road_rage_front_end(c, d, kRoadRageInGame)) return;
    const uint32_t target = ld(c, device_storage() + boot_fields().render_target);
    if (target != d.frame_buffers[d.renderer->back_index()]) return;
    const uint32_t side = uint32_t(std::lround(0.5f * float(d.width) * (1 - (4.0f / 3.0f) / d.aspect)));
    if (!side || 2 * side >= d.width) return;
    const gfx::Rect beside[2] = {{0, 0, side, d.height}, {int32_t(d.width - side), 0, side, d.height}};
    constexpr float black[4] = {0, 0, 0, 1};
    d.renderer->clear(beside, 2, gfx::kClearColor, black, 1.0f, 0);
}

bool inset_squeeze(rt::Context& c, const Device& d, uint32_t target_w, uint32_t target_h, Squeeze* out) {
    if (is_hit_and_run_d3d()) {
        hud::Rect r;
        if (!hit_and_run_hud_viewport(c, d, target_w, target_h, &r)) return false;
        const bool custom = d.config.settings && d.config.settings->hud_placement == platform::Settings::HudPlacement::Custom;
        if (!hit_and_run_aspect_override(d) && !custom) return false;
        out->k = d.config.native_aspect / d.aspect;
        out->about = float(target_w) * 0.5f;
        out->offset = hit_and_run_hud_offset(d, r, target_w, target_h);
        return true;
    }
    const platform::Settings* hs = d.config.settings;
    if (!hs) return false;
    const bool squeezed = hs->hud != platform::Settings::Hud::Stretched && d.aspect > 4.0f / 3.0f + 1e-3f;
    const bool custom = road_rage_custom_hud(d);
    if (!squeezed && !custom) return false;
    const uint32_t viewport = device_storage() + boot_fields().viewport;
    const uint32_t vx = ld(c, viewport), vw = ld(c, viewport + 8);
    const uint32_t vy = ld(c, viewport + 4), vh = ld(c, viewport + 12);
    if (!vw || !vh || 2 * vw >= target_w || 2 * vh >= target_h) return false;
    const uint32_t target = ld(c, device_storage() + boot_fields().render_target);
    if (std::find(d.frame_buffers.begin(), d.frame_buffers.end(), target) == d.frame_buffers.end()) return false;
    const hud::Rect map = {float(vx), float(vx + vw), float(vy), float(vy + vh)};
    const hud::Rect view = hud::player_view(d.split(), map, float(target_w), float(target_h));
    out->k = squeezed ? (4.0f / 3.0f) / d.aspect : 1.0f;
    // Outside a race it is the rating screen's television (0x90050 sets its
    // viewport), which stands with the front end's other pieces, squeezed
    // about the middle.
    const bool front_end = road_rage_front_end(c, d, kRoadRageInGame);
    out->about = hud::squeeze_about(view, map[0], map[1], front_end || hs->hud == platform::Settings::Hud::Middle);
    if (front_end) return true;
    // Custom placement: the map at its corner's insets, with its frame and
    // icons (the flat pieces about it, last frame) as one group.
    hud::Placement p;
    if (custom && road_rage_corner(d, view, map, map, out->k, &p, true))
        out->about = p.about, out->offset = p.offset;
    return true;
}

// Vulkan attachment clears always write all four channels. Draw a triangle
// through the same color write mask as an ordinary draw for a partial clear.
void clear_color_channels(gfx::Renderer& renderer, std::span<const gfx::Rect> rects, uint8_t mask, const float rgba[4]) {
    static const auto vertex = [] {
        gfx::spv::Builder shader(gfx::spv::Stage::Vertex);
        const auto vec4 = shader.t_vec(4);
        const auto position = shader.input(vec4, 0), color = shader.input(vec4, 1);
        const auto dst = shader.builtin_var(gfx::spv::Storage::Output, vec4, gfx::spv::builtin::Position);
        const auto varying = shader.output(vec4, 0);
        shader.store(dst, shader.load(vec4, position));
        shader.store(varying, shader.load(vec4, color));
        return shader.finish({position, color, dst, varying});
    }();
    static const auto fragment = [] {
        gfx::spv::Builder shader(gfx::spv::Stage::Fragment);
        const auto vec4 = shader.t_vec(4);
        const auto color = shader.input(vec4, 0), dst = shader.output(vec4, 0);
        shader.store(dst, shader.load(vec4, color));
        return shader.finish({color, dst});
    }();
    static constexpr float triangle[] = {-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1};
    static constexpr float vs_uniforms[gfx::nv2a::kVsUniformVec4s * 4]{};
    static constexpr float fs_uniforms[gfx::nv2a::kFsUniformVec4s * 4]{};
    gfx::DrawCmd cmd;
    cmd.vs_key = 0x436C6561725F5653ull;
    cmd.fs_key = 0x436C6561725F4653ull;
    cmd.vs_code = &vertex;
    cmd.fs_code = &fragment;
    cmd.vs_uniforms = vs_uniforms;
    cmd.fs_uniforms = fs_uniforms;
    cmd.inputs = 3;
    cmd.constant_inputs = 2;
    cmd.attributes[0] = triangle;
    cmd.attributes[1] = rgba;
    cmd.vertex_count = 3;
    cmd.write_mask = mask;
    for (const gfx::Rect& rect : rects) {
        cmd.scissor = rect;
        renderer.draw(cmd);
    }
}

// HRESULT D3DDevice_Clear(DWORD Count, CONST D3DRECT*, DWORD Flags, D3DCOLOR,
//     float Z, DWORD Stencil): the render target and depth buffer within the
//     viewport, as the original (0x15C9B0) clears them: each rectangle given
//     (D3DRECT: x1, y1, x2, y2) clipped to the viewport, or with none, the
//     viewport itself; with no depth buffer, only the colour.
void clear_target(rt::Context& c, Device& d, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) {
    static constexpr const char* fn = "D3DDevice_Clear";
    if (flags & ~(kClearTarget | kClearZBuffer | kClearStencil)) unmodelled(fn, strf("flags %#x", flags));
    const BootFields& fields = boot_fields();
    const uint32_t dev = device_storage(), vp = dev + fields.viewport;
    if (!ld(c, dev + fields.render_depth)) flags &= ~(kClearZBuffer | kClearStencil);
    if (!flags) return;
    const int32_t vx1 = int32_t(ld(c, vp)), vy1 = int32_t(ld(c, vp + 4));
    const int32_t vx2 = vx1 + int32_t(ld(c, vp + 8)), vy2 = vy1 + int32_t(ld(c, vp + 12));
    std::vector<gfx::Rect> list;
    const uint32_t n = rects && count ? count : 1;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t x1 = vx1, y1 = vy1, x2 = vx2, y2 = vy2;
        if (rects && count) {
            x1 = std::max(vx1, int32_t(ld(c, rects + 16 * i))), y1 = std::max(vy1, int32_t(ld(c, rects + 16 * i + 4)));
            x2 = std::min(vx2, int32_t(ld(c, rects + 16 * i + 8))), y2 = std::min(vy2, int32_t(ld(c, rects + 16 * i + 12)));
        }
        if (x2 > x1 && y2 > y1) list.push_back({x1, y1, uint32_t(x2 - x1), uint32_t(y2 - y1)});
    }
    if (list.empty()) return;  // nothing inside the viewport: nothing to do
    uint32_t f = 0;
    const uint8_t mask = uint8_t((flags & kClearTarget) >> 4);
    if (mask == 0xF) f |= gfx::kClearColor, d.frame_cleared = true;
    if (flags & kClearZBuffer) f |= gfx::kClearDepth;
    if (flags & kClearStencil) f |= gfx::kClearStencil;
    const float rgba[4] = {float((color >> 16) & 0xFF) / 255.0f, float((color >> 8) & 0xFF) / 255.0f, float(color & 0xFF) / 255.0f,
                           float(color >> 24) / 255.0f};
    const auto [target_w, target_h] = apply_target(c, d, fn);
    note_hit_and_run_minimap(c, d, target_w, target_h);
    if (Squeeze sq; inset_squeeze(c, d, target_w, target_h, &sq))
        for (gfx::Rect& r : list) {
            const int32_t x1 = sq.x(r.x, false), x2 = sq.x(r.x + int32_t(r.w), true);
            const int32_t y1 = sq.y(r.y, false), y2 = sq.y(r.y + int32_t(r.h), true);
            r.x = x1, r.w = uint32_t(x2 - x1);
            r.y = y1, r.h = uint32_t(y2 - y1);
        }
    if (trace_draws(d))
        trace_line(strf("clear %u rt=%08X flags=%x color=%08X z=%g s=%u rects=%zu first=%d,%d %ux%u\n", d.swaps,
                        ld(c, ld(c, dev + fields.render_target) + 4), flags, color, double(z), stencil & 0xFF, list.size(), list[0].x,
                        list[0].y, list[0].w, list[0].h));
    if (f) d.renderer->clear(list.data(), uint32_t(list.size()), f, rgba, z, stencil & 0xFF);
    if (mask && mask != 0xF) clear_color_channels(*d.renderer, list, mask, rgba);
    if (mask) {
        const uint32_t surface = ld(c, dev + fields.render_target);
        if (!d.targets.empty())
            if (auto target = d.targets.find(ld(c, surface + 4)); target != d.targets.end()) target->second.guest_current = false;
        if (d.back_buffer_snapshot_valid && frame_buffer_index(c, d, surface) == int(d.renderer->back_index()))
            d.back_buffer_snapshot_valid = false;
    }
}

void clear(rt::Context& c) {
    clear_target(c, device("D3DDevice_Clear"), arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), std::bit_cast<float>(arg(c, 4)), arg(c, 5));
    ret(c, 0, 24);
}

// The volume as set, or none while another window has the focus with
// mute_unfocused on (followed at each Swap: mute_follows_focus).
void apply_volume(Device& d, const platform::Settings& s) {
    d.muted = s.mute_unfocused && d.config.window && d.config.input && !d.config.input->focused();
    set_output_volume(d.muted || s.muted ? 0.0f : float(s.volume) / 100.0f);
}
void mute_follows_focus(Device& d) {
    const platform::Settings* s = d.config.settings;
    if (s && d.config.window && d.config.input && (s->mute_unfocused || d.muted) && d.muted == d.config.input->focused()) apply_volume(d, *s);
}

// The settings in effect: the picture and texture filtering, the volume,
// the keyboard's keys, the controllers' buttons and rumble (the settings menu calls it as they change).
void apply_settings(Device& d, const platform::Settings& s) {
    gfx::Picture& p = d.picture;
    p.scaling = gfx::Picture::Scaling(uint8_t(s.scaling));
    p.smooth = s.smooth;
    p.fsr = s.fsr;
    p.sharpness = float(s.sharpness) / 100.0f;
    p.smaa = s.smaa;
    p.fsr3 = s.fsr3 != platform::Settings::Fsr3::Off;
    p.fsr3_ratio = platform::fsr3_ratio(s.fsr3);
    p.fsr3_fg = p.fsr3 && s.fsr3_fg;
    p.look = gfx::Picture::Look(uint8_t(s.look));
    p.scanlines = float(s.scanlines) / 100.0f;
    p.mask = float(s.mask) / 100.0f;
    p.brightness = float(s.brightness) / 100.0f, p.contrast = float(s.contrast) / 100.0f, p.gamma = float(s.gamma) / 100.0f;
    p.saturation = float(s.saturation) / 100.0f;
    p.colour_aid = gfx::Picture::ColourAid(uint8_t(s.colour_aid));
    p.vsync = s.vsync;
    p.low_latency = s.low_latency;
    // Virtual time paces frames by the console's vblanks only.
    d.frame_rate = host::clock::is_virtual() ? platform::Settings::FrameRate::Original : s.frame_rate;
    // Above 60 pictures a second the release's cars handle the same because of
    // game_hooks.cpp's corrections, which know that build's functions alone.
    if (early_device() && d.frame_rate > platform::Settings::FrameRate::Sixty) d.frame_rate = platform::Settings::FrameRate::Sixty;
    d.frame_rate_limit = s.frame_rate_limit;
    if (d.saves_power) d.frame_rate = platform::Settings::saving_rate(d.frame_rate, d.frame_rate_limit), p.fsr3_fg = false;
    platform::ask_picture_rate(platform::Settings::picture_rate(d.frame_rate, d.frame_rate_limit, p.fsr3_fg));
    if (d.config.window) d.config.window->request_even_refresh(s.match_refresh && s.vsync && s.frame_rate <= platform::Settings::FrameRate::Sixty);
    p.aspect = d.aspect ? d.aspect : 16.0f / 9.0f;  // a new shape comes with the game's next frame (update_aspect)
    show_picture(d);
    d.renderer->set_anisotropy(s.anisotropy);
    // Texture packs: textures/load and textures/dump in the data folder (none
    // without one: a test program), taken up at the next frame's end.
    if (!d.config.settings_folder.empty()) {
        const std::filesystem::path textures = qilin::native_path(d.config.settings_folder) / "textures";
        d.packs.configure(s.texture_packs ? textures / "load" : std::filesystem::path{}, s.dump_textures ? textures / "dump" : std::filesystem::path{});
    }
    apply_volume(d, s);
    set_night_mode(s.night_mode);
    set_output_sides(s.mono, float(s.balance) / 100.0f);
    platform::AudioOut::set_cushion(s.sound_latency);
    // The sound's device and layout as the menu changes them: they took
    // effect only at the next start. The first call only notes them: the
    // runtime has opened the sound by then, with --audio-channels where it
    // was given.
    if (const std::optional<Device::Sound> was = std::exchange(d.sound, Device::Sound{s.channels, s.sound_device})) {
        if (was->channels != s.channels) host::set_audio_channels(s.channels);
        if (was->device != s.sound_device) host::set_audio_device(s.sound_device);
    }
    if (platform::Input* in = d.config.input) {
        in->set_keys(s.keys);
        in->set_pad(s.pad);
        in->set_rumble(s.rumble);
        in->set_phone_rumble(s.phone_rumble);
        in->set_rumble_strength(s.rumble_strength);
        in->set_stick_deadzone(s.stick_deadzone);
        in->set_stick_sensitivity(s.stick_sensitivity);
        in->set_trigger_deadzone(s.trigger_deadzone);
        in->set_keyboard_steering(s.keyboard_steering);
        in->set_tilt_steering(s.tilt_steering);
        in->set_second_keys(s.second_keys);
        in->set_face_letters(s.face_letters);
        in->set_gas_latch(uint32_t(s.gas_latch));
        in->set_keyboard_port(s.keyboard_player - 1);
    }
}

// The shape the settings ask for (auto: the screen the window is on, looked
// at every 64 frames, so moving the window to another screen follows it),
// given to the game between frames: the frame it draws next is the first
// at the new shape, and is shown at it.
//
// The render resolution with it (auto: the size the picture is shown at,
// looked at as often), the renderer's images made again at it when it changes.
void update_aspect(rt::Context& c, Device& d, bool settings_changed) {
    const platform::Settings* s = d.config.settings;
    const bool rescaled = d.renderer->resolution_scale_x() != d.scale_x || d.renderer->resolution_scale_y() != d.scale_y;
    if (!s || (!settings_changed && !rescaled && !d.scale_wanted && d.aspect && d.swaps % 64)) return;
    const float screen = d.config.window ? d.config.window->screen_aspect() : 0.0f;
    const float aspect = d.config.boot_aspect ? d.config.boot_aspect : game_aspect_ratio(platform::aspect_ratio(*s, screen));
    if (set_field_of_view(s->field_of_view) && aspect == d.aspect) rewiden_cameras(c);
    if (aspect != d.aspect) {
        if (!d.config.boot_aspect) {
            set_game_aspect(mem(c), aspect, true);
            rewiden_cameras(c);
        }
        d.aspect = aspect;
        d.picture.aspect = aspect;
        show_picture(d);
    }
    uint32_t shown = 480;
    if (d.config.window) {
        uint32_t ww = 0, wh = 0;
        d.config.window->pixel_size(&ww, &wh);
        if (ww && wh) shown = s->scaling == platform::Settings::Scaling::Stretch ? wh : std::min(wh, uint32_t(float(ww) / aspect));
    }
    uint32_t sx = 1, sy = 1;
    platform::resolution_scale(*s, aspect, shown, &sx, &sy);
    const uint32_t from = !s->resolution && s->ease_resolution ? sy : 0;
    if (from != std::exchange(d.eased_from, from)) d.ease.restart();
    if (const uint32_t steps = std::min(d.ease.steps(), sy - 1); from && steps) {
        platform::Settings lower = *s;
        lower.resolution = sy - steps;
        platform::resolution_scale(lower, aspect, shown, &sx, &sy);
    }
    if (std::exchange(d.scale_wanted, false))
        qilin::log_out(d.ease.steps() && sy < d.scale_y ? "qilin_run: the graphics card was the limit for three seconds: the automatic resolution is now %ux%u\n"
                                                        : "qilin_run: a lower resolution didn't help: back to %ux%u\n", 640 * sx, 480 * sy);
    const auto& current = d.renderer->config();
    // More than the graphics card's images or memory hold: refused, or less
    // in use. Not asked for again (each time stopped the render thread) until
    // another is.
    const gfx::Renderer::Refusals refused = d.renderer->refusals();
    const bool settled = refused.scale_x ? sx == refused.scale_x && sy == refused.scale_y : sx == current.scale_x && sy == current.scale_y;
    if (!settled) d.renderer->set_resolution_scale(sx, sy);
    // Changed here, or by the renderer itself since the last look.
    if (current.scale_x == d.scale_x && current.scale_y == d.scale_y) return;
    d.scale_x = current.scale_x, d.scale_y = current.scale_y;
    d.back_buffer_snapshot_valid = false;
    for (auto& [data, target] : d.targets) target.guest_current = false;
    // Depth attachments are recreated at the new scale. Their packed
    // color copies may still hold values from the old attachments.
    d.device_depth.packed_drawn = ~0ull;
    for (auto& [data, depth] : d.depth_targets) depth.packed_drawn = ~0ull;
}

// The window's events (the settings menu's first); closing the window, or
// the menu's Quit, stops the runtime.
void pump_window(const Device& d) {
    platform::Window* w = d.config.window;
    if (!w || !host::sched::on_main_thread()) return;  // SDL's events belong to the first thread (macOS)
    if (ui::Menu* m = d.menu.get()) w->pump(d.config.input, [m](const SDL_Event& e) { return m->handle(e); });
    else w->pump(d.config.input);
    const bool asked = quit_asked();
    if (g_stop_asked || asked || w->quit_requested() || (d.menu && d.menu->quit_requested())) {
        // The window closed with the menu open: its changes are saved as
        // its own close saves them (they were lost).
        if (d.menu && d.menu->open()) d.menu->close_and_save();
        w->hide();  // (gone at once: what is still to be saved or written follows)
        std::fflush(stderr);
        if (!g_stop_asked) qilin::log_out(asked ? "qilin_run: the system asked the game to end, after %u frames\n" : "qilin_run: the window was closed after %u frames\n", d.swaps);
        std::fflush(stdout);
        host::shutdown_player();
        std::exit(0);
    }
}

// Idle hooks also run before the game creates a graphics device.
void pump_player_window() {
    if (g_device) return pump_window(*g_device);
    const auto& cfg = d3d_config();
    if (!sched::on_main_thread()) return;
    if (cfg.window) cfg.window->pump(cfg.input);
    if (quit_asked() || (cfg.window && cfg.window->quit_requested())) {
        if (cfg.window) cfg.window->hide();
        shutdown_player();
        std::exit(0);
    }
}

// A pause in a loop that holds the game still (under the settings menu, or
// on iPadOS parked in the background). The window's events (the menu's keys,
// the window's closing, the app's coming and going) are read by the host's
// first thread (run.cpp's last loop), which needs the guest's processor to do
// it; this game draws from another thread (the title's main thread, which
// XAPI's start-up creates). So the pause is the guest's kind, which hands the
// processor on: a host sleep here would keep it, and the events would never
// be read again (the menu could not be closed, nor the window). As Barbie
// Horse Adventures' (its iPad port's fix).
void guest_pause(std::chrono::milliseconds t) { host::sched::sleep_until(host::clock::now() + t); }

#if defined(QILIN_IOS)
// iPadOS allows no GPU work in the background (platform::Window's
// in_background, from SDL's "will enter background" to "did enter
// foreground"). parked_now: whether the app is there, having let what was
// submitted finish the first time it's asked (the renderer's park), and said
// so to the window (whose "did enter background" waits for it).
bool parked_now(Device& d) {
    platform::Window* w = d.config.window;
    if (!w) return false;
    static bool parked = false;
    if (w->in_background()) {
        if (!parked) {
            d.renderer->park(true);
            if (d.menu) d.menu->keep();
            parked = true;
            w->set_parked(true);
        }
        return true;
    }
    if (parked) {
        parked = false;
        d.renderer->park(false);
        w->set_parked(false);
    }
    return false;
}

// At a frame's end (Swap): in the background the game stands still here
// until the app is in front again, its sound paused and the time it was away
// taken off its clocks (its vblanks, the time-stamp counter and KeTickCount,
// the sound's), as the settings menu does. The window's images are made
// again at the next present (the renderer's park).
void park_in_background(Device& d) {
    if (!parked_now(d)) return;
    if (d.config.input) d.config.input->pause_rumble(true);  // (taken up again on return, as after the menu)
    const auto paused = host::clock::now();
    host::game_clock_pause(true);
    pause_audio(true);
    while (parked_now(d)) {
        pump_window(d);
        guest_pause(std::chrono::milliseconds(20));
    }
    if (d.config.input) d.config.input->pause_rumble(false);
    pause_audio(false);
    vblanks_held(d, paused);
    host::game_clock_pause(false);
    d.last_shown = {};
    d.frame_began = {};
    if (d.menu) d.menu->restart_frame_times();
}
#else
// Android (Window::set_away): SDL holds the pumping thread, and so the whole
// game, while the app is in the background, and pauses the sound device; but
// the clocks went on. A game back after a call found the minutes gone from
// its tick count and time-stamp counter at once, its sounds played out, and
// the controller had gone on rumbling meanwhile (the window's loss of focus
// is only read after the return). So the time away is taken off, as for the
// settings menu, which may be open: then its own pause covers this one.
void app_away(bool away) {
    if (!g_device) return;
    Device& d = *g_device;
    static bool gone = false, clocks = false;
    static host::clock::Clock::time_point since;
    if (away == std::exchange(gone, away)) return;
    if (!away) gfx::surface_replaced();  // (GameActivity says so of every new one; asked of the old one it would show nothing)
    if (d.config.input) d.config.input->pause_rumble(away);
    if (away) {
        if (d.menu) d.menu->keep();
        clocks = !d.menu_pause;
        if (!clocks) return;
        since = host::clock::now();
        host::game_clock_pause(true);
        pause_audio(true);
    } else if (clocks) {
        pause_audio(false);
        vblanks_held(d, since);
        host::game_clock_pause(false);
        d.last_shown = {};
        d.frame_began = {};
        if (d.menu) d.menu->restart_frame_times();
    }
}
#endif

// Long frames are logged (stderr, which the player kit keeps in run.log),
// with where their time went: the game's own work up to Swap (and, within
// it, reading files, pipelines the GPU's compiler made for its draws and
// textures made or written), and presenting and pacing. A stutter report
// then says which it was. Long is over 50 ms, or over 10 ms and two and a
// half times what frames have been taking (a dropped frame at a high
// refresh rate); at most 40 of the second kind a second, and 2000 a run.
// (GBTGhoulies' log, its 0.47.)
void long_frames(Device& d, std::chrono::steady_clock::time_point present_from) {
    const auto now = std::chrono::steady_clock::now();
    const auto capture = std::exchange(d.frame_capture, std::chrono::steady_clock::duration{});
    const gfx::Renderer::Costs costs = d.renderer->take_costs();
    const double read_ms = double(host::take_file_read_ns()) / 1e6;
    static double usual = 0;  // ms, a running average
    static uint32_t logged = 0, this_second = 0;
    static auto second = now;
    if (now - second >= std::chrono::seconds(1)) second = now, this_second = 0;
    if (d.frame_began != std::chrono::steady_clock::time_point{}) {
        auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(t).count(); };
        const double total = ms(now - d.frame_began);
        // What held the frames back, for the frame rate counter.
        if (d.config.window) {
            using Rate = platform::Settings::FrameRate;
            const double hz = double(d.config.window->refresh_rate());
            double target = d.frame_rate == Rate::Original ? double(kVblankHz) / std::max(d.interval, 1u) : d.frame_rate == Rate::Sixty ? 60.0 : d.picture.vsync || d.frame_rate == Rate::Display ? hz : 0.0;
            if (d.frame_rate == Rate::Limit && d.frame_rate_limit) target = target > 0 ? std::min(target, double(d.frame_rate_limit)) : double(d.frame_rate_limit);
            const platform::Settings* const s = d.config.settings;
            if (d.loading || !s || s->resolution || !s->ease_resolution || host::clock::is_virtual()) {
                d.ease.interrupted();
            } else if (d.ease.frame(total, costs.card_wait_ms, d.paced_ms, target, d.scale_y)) {
                d.scale_wanted = true;
            }
            if (d.loading) d.held_back.restart();
            else d.held_back.frame(total, costs.card_wait_ms, d.paced_ms, target);
        }
        // (Not in virtual time, where frames take what the host takes to make them.)
        const bool dropped = !host::clock::is_virtual() && usual > 0 && total > 10 && total > usual * 2.5 && this_second < 40 && logged < 2000;
        if ((total > 50 && total > usual * 1.5) || dropped) {
            ++logged, ++this_second;
            qilin::log_error("qilin: frame %u took %.1f ms (usually %.1f): the game %.1f ms (reading files %.1f ms; %u pipelines made for draws, %.1f "
                         "ms; %u textures made or written, %.1f ms), presenting %.1f ms, capturing %.1f ms; ended at %.3f s on the steady clock\n",
                         d.swaps, total, usual, ms(present_from - d.frame_began - capture), read_ms, costs.pipelines, costs.pipeline_ms, costs.textures,
                         costs.texture_ms, ms(now - present_from), ms(capture), std::chrono::duration<double>(now.time_since_epoch()).count());
        }
        usual = usual > 0 ? usual + (std::min(total, usual * 4) - usual) * 0.05 : total;
        // A capture's frames (the one that opened it on) are the capture's
        // cost, not the game's: the profile (QILIN_PROFILE) keeps them apart.
        static bool capture_was_open = false;
        const bool capture_open = gfx::capture::active();
        profiler::frame(total, ms(present_from - d.frame_began - capture), capture_was_open || capture_open);
        capture_was_open = capture_open;
    }
    d.frame_began = now;
}

// ------------------------------------------------- the graphics device lost
// Its driver updated or reset under the game, or the card pulled out
// (docs/graphics.md, "A lost device"): the game stands still, here between two
// frames, until there is a renderer again. What the lost one had of the
// game's is made from the console's memory as it's drawn next: its textures
// and vertices (with the copies of those in the graphics card's own memory)
// are forgotten here. What the game drew into textures is gone; those keep
// their places, black, until it draws them again. (GBTGhoulies'.)
void forget_vertex_run(Device& d, Device::VertexRun& r);  // (with stream_from_arena)
void forget_graphics(Device& d) {
    for (auto& [key, r] : d.vertex_runs) forget_vertex_run(d, r);
    d.vertex_runs.clear();
    d.vertex_runs_front.clear(), d.last_run = nullptr;
    for (auto& [key, t] : d.textures)
        if (t.id) d.renderer->destroy_texture(t.id);
    d.textures.clear();
    d.textures_front.clear(), d.kept_textures.fill({});
    for (auto it = d.targets.begin(); it != d.targets.end();) {
        // One whose texels the memory has too starts from those.
        if (it->second.guest_current) d.renderer->destroy_texture(it->second.texture.id), it = d.targets.erase(it);
        else ++it;
    }
    for (auto& [data, t] : d.depth_targets) t.packed_drawn = ~0ull;
    d.device_depth.packed_drawn = ~0ull, d.back_buffer_snapshot_valid = false;
    d.scene.had = false;  // (FSR 3 begins without a frame before)
}
void graphics_anew(Device& d) {
    if (!d.renderer->lost()) return;
    const std::string why = d.renderer->lost_why(), card = d.renderer->device_name();
    // The window went to another card's screen: that card is there already, and
    // no fault of a card's is counted, however often the window is moved.
    const bool moved = d.renderer->lost_elsewhere();
    qilin::log_error("qilin: %s\n", why.c_str());
    if (!moved && !d.losses.goes_on(std::chrono::steady_clock::now())) {
        qilin::log_error("qilin: the third time in two minutes: the run ends\n");
        gfx::stop_run(why);
    }
    qilin::log_error(moved ? "qilin: the game stands still until another graphics card draws it\n"
                           : "qilin: the graphics device was lost: the game stands still until there is one again\n");
    // As under the settings menu: the time is taken off the game's clock and the sound's.
    const bool under_menu = d.menu && d.menu->open();  // (they stand still already)
    const auto paused = host::clock::now();
    if (!under_menu) {
        if (d.config.input) d.config.input->pause_rumble(true);
        pause_audio(true);
        host::game_clock_pause(true);
    }
    const auto from = std::chrono::steady_clock::now();
    if (d.menu) d.menu->let_go();
    forget_graphics(d);
    // A driver being installed takes its card away for up to a minute, and
    // another one is there meanwhile: the same one is waited for first.
    constexpr int kSameCard = 10, kTries = 90;
    std::string error;
    int tries = 1;
    while (!d.renderer->renew(moved || tries > kSameCard, &error)) {
        if (tries == 1 || tries == kSameCard) qilin::log_error("qilin: not yet: %s\n", error.c_str());
        if (++tries > kTries) {
            qilin::log_error("qilin: no graphics device for %d tries: %s\n", kTries, error.c_str());
            gfx::stop_run(why);
        }
        for (int k = 0; k < 20; ++k) {  // (the window answers meanwhile, and can be closed)
            pump_window(d);
            guest_pause(std::chrono::milliseconds(50));
        }
    }
    const bool another = d.renderer->device_name() != card;
    qilin::log_error("qilin: drawing goes on with %s after %.1f s (tries: %d)\n", d.renderer->device_name().c_str(),
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count(), tries);
    // What another card takes may differ, and what was set meanwhile.
    if (d.config.settings) apply_settings(d, *d.config.settings);
    // Told once a whole frame is there again to show it over.
    d.card_back = !another ? Device::CardBack::Same : moved ? Device::CardBack::Moved : Device::CardBack::Another, d.card_back_from = d.frames_shown + 2;
    if (!under_menu) {
        pause_audio(false);
        vblanks_held(d, paused);  // (in virtual time, the pauses' time)
        host::game_clock_pause(false);
        if (d.config.input) d.config.input->pause_rumble(false);
        d.last_shown = {}, d.frame_began = {};
    }
}
// The menu's own part, once the window has images again.
void menu_anew(Device& d) {
    if (d.menu && d.menu->let_go_of()) (void)d.menu->take_up();
    if (d.card_back == Device::CardBack::No || !d.menu || d.menu->let_go_of() || (d.frames_shown < d.card_back_from && !d.menu->open())) return;
    const auto back = std::exchange(d.card_back, Device::CardBack::No);
    if (back == Device::CardBack::Moved) d.menu->card_changed();
    else d.menu->card_back(back == Device::CardBack::Another);
}

// DWORD D3DDevice_Swap(DWORD Flags): shows the frame at the vblank the
// presentation interval asks for and returns the swap count (the device's
// +0x2C38, which the original keeps). As the original (0x1652F0): flags 0
// is D3DSWAP_COPY | D3DSWAP_FINISH (5). COPY writes the separate front
// buffer on a copy-swap device. FINISH presents it, or flips the images
// on a flipping device. The
// game ends each frame with Swap(0) and BlockUntilIdle (0x1382A0).
void next_fsr3_frame(Device& d);  // FSR 3's scene, at a Swap (with issue_draw)

// `flags`: D3DDevice_Swap's (0: the whole of it). Returns the swaps so far.
uint32_t swap_display(rt::Context& c, uint32_t flags) {
    Device& d = device("D3DDevice_Swap");
    if (d.frame_buffers.empty()) return d.swaps;
    if (!flags) flags = 5u;
    if (flags & ~7u) unmodelled("D3DDevice_Swap", strf("flags %#x", flags));
    const bool newer = g_d3d_addresses->newer_device;
    const bool packed_display = supplied_sample_back(d);
    const bool copy_swap = d.copy_swap || packed_display;
    const uint32_t swap_count_offset = boot_fields().swap_count;
    if (copy_swap && (flags & 3u)) {
        if (d.supplied_depth_hash || !d.cpu_frames.empty()) flush_cpu_frames(c, d);
        if (packed_display && d.frame_buffers.size() == 3) {
            const uint32_t front = d.renderer->front_index();
            d.renderer->rotate_packed_display();
            const uint32_t next = d.renderer->front_index();
            const uint32_t a = d.frame_buffers[front], b = d.frame_buffers[next];
            for (uint32_t offset : {4u, 8u}) {
                const uint32_t value = ld(c, a + offset);
                st(c, a + offset, ld(c, b + offset));
                st(c, b + offset, value);
            }
            std::swap(d.frame_buffers[front], d.frame_buffers[next]);
        }
        if (flags & 1u) {
            d.renderer->copy_back_to_front();
        }
        st(c, device_storage() + swap_count_offset, ++d.swaps);
    }
    if (g_d3d_addresses == &kDarkSummitD3d) {
        // Dark Summit's timed two-surface copy path queues the display swap
        // during COPY/ROTATE (0x169165). The remaining cases queue it on FINISH.
        const uint32_t submit = copy_swap && d.interval && d.frame_buffers.size() < 3 ? 3u : 4u;
        if (flags & submit) submit_dark_display_swap(c, d);
    }
    if (!(flags & 4u)) return d.swaps;
#if defined(QILIN_IOS)
    park_in_background(d);
#endif
    graphics_anew(d);
    menu_anew(d);
    // The surface objects by role, as the device's array holds them: the
    // back buffer, the front buffer, the next (with two back buffers).
    const uint32_t n_fb = uint32_t(d.frame_buffers.size()), was_back = d.renderer->back_index();
    std::array<uint32_t, 3> roles = {d.frame_buffers[was_back], d.frame_buffers[d.renderer->front_index()]};
    if (!copy_swap && n_fb > 2) roles[2] = d.frame_buffers[(was_back + 1) % n_fb];
    if (d.supplied_depth_hash || !d.cpu_frames.empty()) flush_cpu_frames(c, d);
    d.cpu_frames.clear();  // a lock lasts until the next Swap
    d.supplied_depth_hash.reset();
    if (std::string note = saves::unread_saves().take_note(); !note.empty()) {  // a save another program holds
        std::fprintf(stderr, "qilin: %s\n", note.c_str());
        if (d.menu) d.menu->banner(std::move(note));
    }
    if (d.menu && !d.config.first_notice.empty()) d.menu->banner(std::exchange(d.config.first_notice, {}));
    if (d.menu) d.menu->tick();  // what's drawn over this frame (the hint, the frame rate counter)
    const auto present_from = std::chrono::steady_clock::now();
    next_fsr3_frame(d);
    frame_demo_pages(c, d);
    show_movie_shape(d);
    // A loading screen's steps come faster than a display shows them: the
    // picture is shown sixty times a second at most, never waited for.
    const bool road_rage_loads = road_rage_loading(c, d);
    d.loading = d.frame_rate != platform::Settings::FrameRate::Original && (hit_and_run_loading(c) || road_rage_loads);
    const bool shown = !d.loading || present_from - d.loading_shown >= std::chrono::milliseconds(17);
    if (shown) d.loading_shown = present_from;
    d.renderer->present(!copy_swap, shown);
    d.back_buffer_snapshot_valid = false;
    // The flip as this build's Swap does it (0x1651A0): the surface objects
    // keep their roles and the memory moves, each object's Data and the
    // field after it (+4, +8) going one place along the array, the back
    // buffer's to the front buffer, the last's to the back buffer. A title
    // that keeps the back buffer's surface (as the render target, say)
    // keeps drawing into the back buffer. The
    // objects follow the renderer's images: frame_buffers[i] stays the
    // object over image i's memory.
    if (!copy_swap) {
        const rt::Mem m = mem(c);
        const uint32_t last4 = rt::ld32(m, roles[n_fb - 1] + 4, 0), last8 = rt::ld32(m, roles[n_fb - 1] + 8, 0);
        for (size_t k = n_fb - 1; k > 0; --k) {
            rt::st32(m, roles[k] + 4, rt::ld32(m, roles[k - 1] + 4, 0), 0);
            rt::st32(m, roles[k] + 8, rt::ld32(m, roles[k - 1] + 8, 0), 0);
        }
        rt::st32(m, roles[0] + 4, last4, 0);
        rt::st32(m, roles[0] + 8, last8, 0);
        const uint32_t back = d.renderer->back_index();
        d.frame_buffers[back] = roles[0];
        d.frame_buffers[d.renderer->front_index()] = roles[1];
        if (n_fb > 2) d.frame_buffers[(back + 1) % n_fb] = roles[2];
    }
    if (!shown) {
    } else if (d.menu && d.config.settings && d.config.settings->performance_overlay) {
        const auto now = std::chrono::steady_clock::now();
        if (d.last_shown.time_since_epoch().count()) {
            using Rate = platform::Settings::FrameRate;
            const char* rate = d.frame_rate == Rate::Original ? "the game's own (vsync, 60 at most)"
                               : d.frame_rate == Rate::Sixty  ? "60"
                               : d.frame_rate == Rate::Display ? "the display's"
                               : d.frame_rate == Rate::Limit   ? "your own"
                                                               : "unlimited";
            const float hz = d.config.window ? d.config.window->refresh_rate() : 0.0f;
            std::vector<std::string> details;
            if (const auto held = d.held_back.answer(); held != ui::HeldBack::Nothing) details.push_back(ui::held_back_text(held));
            details.push_back(hz > 0 ? strf("target: %s  (display %.0f Hz)", rate, double(hz)) : strf("target: %s", rate));
            details.push_back(ui::drawn_text(d.renderer->resolution_scale_x(), d.renderer->resolution_scale_y(), d.eased_from && d.renderer->resolution_scale_y() < d.eased_from));
            details.push_back(strf("vsync %s%s", d.picture.vsync ? "on" : "off", d.picture.vsync && d.picture.low_latency ? ", low latency" : ""));
            d.menu->frame_shown(std::chrono::duration<double, std::milli>(now - d.last_shown).count(), std::move(details));
        }
        d.last_shown = now;
    } else {
        d.last_shown = {};
    }
    if (!copy_swap) st(c, device_storage() + swap_count_offset, ++d.swaps);
    if (newer) {
        const uint32_t dirty = g_d3d_addresses->dirty_flags;
        st(c, dirty, ld(c, dirty) | 0xFF1000u);
    }
    test_run(d);
    capture_step(d);
    if (d.menu && d.menu->take_reload_textures()) d.packs.reload();
    d.packs.update();  // (texture packs: the settings' changes, and the replacements read since)
    d.pack_bytes = 0;
    mute_follows_focus(d);
    if (d.config.input) d.config.input->steering_wanted(is_road_rage_d3d() && road_rage_context(c) == kRoadRageRace);
    if (d.config.input) d.config.input->keep_rumbling();  // (SDL ends a rumble after 65 s; the game's lasts until changed)
    // The settings menu, once the window has shown a frame (it draws with the window's images).
    if (!d.menu && d.config.window && d.config.settings) {
        auto m = std::make_unique<ui::Menu>(*d.config.window, *d.renderer, *d.config.settings, qilin::native_path(d.config.settings_folder),
                                            [&d](const platform::Settings& s) {
                                                apply_settings(d, s);
                                                d.settings_changed = true;
                                            }, d.config.game_title, d.config.boot_aspect != 0,
                                            is_hit_and_run_d3d() || g_d3d_addresses == &kRoadRageD3d, d.config.input);
        if (m->ok()) d.menu = std::move(m);
    }
    if (const uint64_t slept = host::times_slept(); std::exchange(d.slept_seen, slept) != slept && d.menu) d.menu->computer_slept();
    if (const bool saves = d.config.window && platform::spares_power(d.config.window->saves_power() || d.config.window->hot(), d.config.window->on_battery(), d.config.settings && d.config.settings->battery_sixty); d.config.settings && std::exchange(d.saves_power, saves) != saves)
        apply_settings(d, *d.config.settings);
    // The menu open: the game stands still under it. Its frame is shown again
    // with the menu over it until it closes; the time it was open is taken off
    // the game's clock (its vblanks) and the sound's, so nothing jumps.
    if (d.menu && d.menu->open()) {
        // The motors rest under the menu and take up the game's rumble after
        // (stopped, it stayed off until the game set it again).
        if (d.config.input) d.config.input->pause_rumble(true);
        const auto paused = host::clock::now();
        host::game_clock_pause(true);  // the time-stamp counter and KeTickCount
        pause_audio(true);
        d.menu_pause = true;
        if (d.config.window) d.config.window->set_waiting(true);
        while (d.menu->open()) {
            pump_window(d);
#if defined(QILIN_IOS)
            if (parked_now(d)) {
                guest_pause(std::chrono::milliseconds(20));
                continue;
            }
#endif
            graphics_anew(d);
            menu_anew(d);
            if (d.menu->wants_frame()) {
                d.menu->tick();
                d.renderer->present_again();
            }
            guest_pause(std::chrono::milliseconds(15));  // the events' thread takes its turn (guest_pause)
        }
        d.menu_pause = false;
        if (d.config.window) d.config.window->set_waiting(false);
        if (d.config.input) {
            d.config.input->pause_rumble(false);
            d.config.input->hold_until_released();  // the press that closed the menu isn't also the game's
        }
        pause_audio(false);
        vblanks_held(d, paused);  // (in virtual time, the pauses' time)
        host::game_clock_pause(false);
        d.last_shown = {};
        d.menu->restart_frame_times();
        d.held_back.restart();
        d.ease.interrupted();
        d.frame_began = {};
    }
    scripted_settings(d);
    update_aspect(c, d, std::exchange(d.settings_changed, false));
    d.card_before = std::exchange(d.card_now, std::nullopt);
    d.flat_earlier.swap(d.flat_before);
    d.flat_before.swap(d.flat_now);
    d.flat_now.clear();
    if (road_rage_custom_hud(d)) hud::split_framed_pictures(d.flat_before, float(d.height), &d.flat_hud, &d.flat_picture);
    d.wide_before.swap(d.wide_now);
    d.wide_now.clear();
    d.race_before = std::exchange(d.race_now, false);
    d.race_hud_before = std::exchange(d.race_hud_now, false);
    d.split_before = std::exchange(d.split_now, hud::Split::None);
    measure_swap_rate(d);
    if (d.swaps % 64 == 0) sweep_vertex_runs(d, swaps_for(d, 120));  // runs not drawn for 2 seconds (at 60 a second) leave the vertex arena
    if (d.swaps % 128 == 0) sweep_textures(d);
    if (d.config.window && d.config.window->take_low_memory()) give_memory_back(d);
    if (d.swaps % 16 == 0)  // a run not drawn again within 16 frames starts over as new
        std::erase_if(d.run_candidates, [&](const auto& kv) { return d.swaps - kv.second > 16; });
    // (The render target stays: the back buffer's object is still the back buffer.)
    const auto pacing_from = std::chrono::steady_clock::now();
    frame_pacing(c, d);
    d.paced_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pacing_from).count();
    service_vblank(c, d);
    long_frames(d, present_from);
    // QILIN_FPS=1: frames per second, and the game's clock between frames
    // (GetTickCount's milliseconds from one Swap to the next, what its frame
    // loop steps by: docs/graphics.md), once a second.
    static const bool fps = std::getenv("QILIN_FPS") != nullptr;
    if (fps) {
        static auto since = std::chrono::steady_clock::now();
        static uint32_t from = d.swaps, last_tick = 0, step_min = UINT32_MAX, step_max = 0;
        const uint32_t tick = sched::tick_count(), step = tick - last_tick;
        if (last_tick) step_min = std::min(step_min, step), step_max = std::max(step_max, step);
        last_tick = tick;
        const auto now = std::chrono::steady_clock::now();
        if (now - since >= std::chrono::seconds(1)) {
            const double s = std::chrono::duration<double>(now - since).count();
            qilin::log_error("qilin: %.1f frames a second, the game's clock %u-%u ms a frame\n", (d.swaps - from) / s,
                         step_min == UINT32_MAX ? 0u : step_min, step_max);
            since = now, from = d.swaps, step_min = UINT32_MAX, step_max = 0;
        }
    }
    // QILIN_DRAW_STATS=1: what the draws have bound so far, every 300 frames
    // (gfx::Renderer::Counts; docs/graphics.md, "Binding").
    static const bool draw_stats = std::getenv("QILIN_DRAW_STATS") != nullptr;
    if (draw_stats && d.swaps % 300 == 0) {
        static double cpu_from = 0;  // the game thread's CPU time per frame, its waits left out
        const double cpu = host::thread_cpu_ms();
        qilin::log_error("qilin: the game thread worked %.2f ms a frame over the last 300\n", (cpu - cpu_from) / 300);
        cpu_from = cpu;
        const gfx::Renderer::Counts k = d.renderer->counts();
        const double per = k.draws ? 100.0 / double(k.draws) : 0.0;
        qilin::log_error("qilin: frame %u: %llu draws; pipeline binds %.1f%%, descriptor-set binds %.1f%%, vertex-buffer binds in %.1f%% (%llu calls); "
                     "arena at most %u vertices (full %u times, %llu pressure sweeps), %u attribute planes; draws' own vertices in the arena %u times; "
                     "submissions for room %u; runs admitted to the arena %llu, drawn in one frame only %llu (%zu waiting)\n",
                     d.swaps, static_cast<unsigned long long>(k.draws), double(k.pipeline_binds) * per, double(k.set_binds) * per,
                     double(k.vertex_bind_draws) * per, static_cast<unsigned long long>(k.vertex_binds), k.arena_peak, d.arena_full,
                     static_cast<unsigned long long>(d.vertex_pressure_sweeps), k.planes,
                     k.own_in_arena, k.room_submissions, static_cast<unsigned long long>(d.runs_admitted),
                     static_cast<unsigned long long>(d.runs_turned_away), d.run_candidates.size());
    }
    deliver_frame(d);
    pump_audio(c);
    pump_window(d);
    return d.swaps;
}

void swap(rt::Context& c) { ret(c, swap_display(c, arg(c, 0)), 4); }
// HRESULT D3DDevice_Present(source, destination, window, region), the alpha
// kit's: all null in the game that uses it.
void present(rt::Context& c) {
    if (arg(c, 0) || arg(c, 1) || arg(c, 3)) unmodelled("D3DDevice_Present", "part of the picture");
    swap_display(c, 0);
    ret(c, 0, 16);
}

// ------------------------------------------------- copies between surfaces
// A surface's width and height: from its size field, or for a swizzled one
// with none, from the format's powers of two.
std::pair<uint32_t, uint32_t> surface_size(uint32_t format, uint32_t size) {
    if (size) return {(size & 0xFFF) + 1, ((size >> 12) & 0xFFF) + 1};
    return {1u << ((format >> 20) & 0xF), 1u << ((format >> 24) & 0xF)};
}

std::pair<uint32_t, uint32_t> surface_size(const rt::Context& c, uint32_t surf) {
    return surface_size(ld(c, surf + 12), ld(c, surf + 16));
}

// A surface's pixels and layout. The movie upload also reads RGB565 surfaces.
// Frame buffers are the renderer's images (read back from the GPU); any
// other surface is read from guest memory, swizzled or linear as its format says.
struct SurfacePixels {
    uint32_t width = 0, height = 0;
    bool linear = false;
    uint32_t pitch = 0;  // bytes per row, linear surfaces
    uint32_t data = 0;   // guest address of the pixels
    int frame_buffer = -1;
    bool rgb565 = false;
};
bool is_32bit(uint32_t fmt) { return fmt == kFmtA8R8G8B8 || fmt == kFmtX8R8G8B8 || fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8; }

SurfacePixels surface_pixels(const rt::Context& c, const Device& d, const char* fn, uint32_t surf) {
    SurfacePixels p;
    const uint32_t format = ld(c, surf + 12), fmt = (format >> 8) & 0xFF, size = ld(c, surf + 16);
    p.rgb565 = is_rgb565(fmt);
    if (!p.rgb565 && !is_32bit(fmt)) unmodelled(fn, strf("a surface of format %#x", fmt));
    std::tie(p.width, p.height) = surface_size(c, surf);
    p.linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8 || fmt == kFmtLinR5G6B5;
    if (p.linear != (size != 0)) unmodelled(fn, "a surface whose Size word doesn't match its format");
    p.pitch = p.linear ? ((size >> 24) + 1) * 64 : p.width * (p.rgb565 ? 2u : 4u);
    p.data = ld(c, surf + 4);
    p.frame_buffer = frame_buffer_index(c, d, surf);
    return p;
}

uint32_t pixel_offset(const SurfacePixels& p, uint32_t x, uint32_t y) {
    const uint32_t bpp = p.rgb565 ? 2u : 4u;
    return p.linear ? y * p.pitch + x * bpp : gfx::swizzle_offset(x, y, 0, p.width, p.height, 1) * bpp;
}

constexpr uint32_t rgb565_to_argb(uint16_t pixel) {
    const uint32_t r = pixel >> 11, g = (pixel >> 5) & 63u, b = pixel & 31u;
    return 0xFF000000u | ((r << 3) | (r >> 2)) << 16 | ((g << 2) | (g >> 4)) << 8 | ((b << 3) | (b >> 2));
}

// HRESULT D3DDevice_CopyRects(IDirect3DSurface8* pSourceSurface, CONST RECT*
//     pSourceRectsArray, UINT cRects, IDirect3DSurface8* pDestinationSurface,
//     CONST POINT* pDestPointsArray): copies rectangles of pixels, unscaled,
// between surfaces of one format (no rectangles: the whole source at 0, 0;
// no points: each rectangle to the same place). The game copies the frame
// it has drawn into textures this way (the book's pages show the screen
// they turn from). A frame buffer as the source is read back from the GPU,
// and a texture the GPU drew into is handed back to guest memory first;
// the destination is written in guest memory, where the texture is decoded
// from when it's next drawn (or a render target's image starts from when
// it's next drawn into). A frame buffer as the destination is written into
// the renderer's image.
void copy_rects(rt::Context& c) {
    static constexpr const char* fn = "D3DDevice_CopyRects";
    Device& d = device(fn);
    // (No rectangles said is one, list or none: the original, 0x15BD01.)
    const uint32_t src = arg(c, 0), rects = arg(c, 1), count = std::max(arg(c, 2), 1u), dst = arg(c, 3), points = arg(c, 4);
    const SurfacePixels from = surface_pixels(c, d, fn, src), to = surface_pixels(c, d, fn, dst);
    if (from.rgb565 != to.rgb565) return ret(c, 0x8876086C, 20);
    if (trace_draws(d))
        trace_line(strf("copy %u from=%08X %ux%u fb=%d to=%08X %ux%u count=%u\n", d.swaps, from.data, from.width, from.height, from.frame_buffer, to.data,
                        to.width, to.height, count));
    // (Before the list is sized by it: more rectangles than guest memory
    // holds were a bad_alloc, not a guest fault naming the call.)
    if (rects && uint64_t(count) * 16 > c.mem_size) unmodelled(fn, strf("%u rectangles", count));
    // A frame buffer's memory on the console holds the game's multisample
    // type's samples (twice as wide for its 0x1121), and that is how the game
    // addresses it: its movies are copied out twice as wide (Bink's
    // BINKCOPY2XW) and into the back buffer whole.
    // Crash has a sample-sized back surface and a separate pixel-sized
    // front surface. Its CopyRects coordinates address those raw surfaces.
    const bool supplied_samples = supplied_sample_back(d);
    const bool separate_resolve = supplied_samples || g_d3d_addresses == &kCrashD3d;
    const bool sampled_destination = to.frame_buffer >= 0 && (!separate_resolve || uint32_t(to.frame_buffer) == d.renderer->back_index());
    const uint32_t dst_samples_x = sampled_destination ? d.samples_x : 1, dst_samples_y = sampled_destination ? d.samples_y : 1;
    const uint32_t to_w = supplied_samples ? to.width : to.width * dst_samples_x, to_h = to.height * dst_samples_y;
    const uint32_t frame = uint32_t(from.frame_buffer);
    const bool sampled_source = separate_resolve && frame == d.renderer->back_index();
    const bool packed = d.renderer->config().packed_2x_back_buffer;
    const bool packed_source = sampled_source && packed;
    const uint32_t src_samples_x = sampled_source ? d.samples_x : 1, src_samples_y = sampled_source ? d.samples_y : 1;
    const uint32_t from_w = supplied_samples ? from.width : from.width * src_samples_x, from_h = from.height * src_samples_y;
    // The whole of a multisampled frame into a texture made to its size: its
    // pixels, each the mean of its samples (Hit & Run lays the last frame over
    // the next one). A part of it would be named in samples.
    if (from.frame_buffer >= 0 && !separate_resolve && (d.samples_x != 1 || d.samples_y != 1) &&
        (rects || to.frame_buffer >= 0 || to.width != from.width || to.height != from.height))
        unmodelled(fn, strf("%u rectangles out of a multisampled frame buffer (%ux%u to %ux%u)", rects ? count : 0u, from.width, from.height,
                            to.width, to.height));
    // The rectangles: source (left, top, right, bottom) and where each goes.
    struct Move {
        int32_t l, t, r, b, x, y;
    };
    const uint32_t move_count = rects ? count : 1;
    std::array<Move, 1> single;
    std::vector<Move> multiple;
    if (move_count > 1) multiple.resize(move_count);
    const std::span<Move> moves = move_count == 1 ? std::span<Move>{single} : std::span<Move>{multiple};
    bool aligned = true;
    for (uint32_t k = 0; k < move_count; ++k) {
        Move mv{0, 0, int32_t(from_w), int32_t(from_h), 0, 0};
        if (rects) {
            mv.l = int32_t(ld(c, rects + 16 * k)), mv.t = int32_t(ld(c, rects + 16 * k + 4));
            mv.r = int32_t(ld(c, rects + 16 * k + 8)), mv.b = int32_t(ld(c, rects + 16 * k + 12));
        }
        mv.x = mv.l, mv.y = mv.t;
        if (points) mv.x = int32_t(ld(c, points + 8 * k)), mv.y = int32_t(ld(c, points + 8 * k + 4));
        if (mv.l < 0 || mv.t < 0 || mv.r > int32_t(from_w) || mv.b > int32_t(from_h) || mv.l > mv.r || mv.t > mv.b || mv.x < 0 ||
            mv.y < 0 || int64_t(mv.x) + (mv.r - mv.l) > to_w || int64_t(mv.y) + (mv.b - mv.t) > to_h)
            unmodelled(fn, strf("a rectangle (%d,%d)-(%d,%d) to (%d,%d) outside a surface (%ux%u to %ux%u)", mv.l, mv.t, mv.r, mv.b, mv.x, mv.y,
                                from_w, from_h, to_w, to_h));
        if (sampled_source && !packed_source && (uint32_t(mv.l) % src_samples_x || uint32_t(mv.r) % src_samples_x || uint32_t(mv.t) % src_samples_y ||
                               uint32_t(mv.b) % src_samples_y)) aligned = false;
        moves[k] = mv;
    }
    // The frame into a texture (the page turns and the pause screen, every
    // frame they run): on the GPU, from the frame buffer's image into the
    // texture's, which is then sampled as a texture the GPU drew into. No
    // waiting for the GPU and nothing through guest memory; a CPU lock of
    // the texture hands it back (block_on_resource). A texture of more than
    // one level goes the CPU's way: only its first level would be the image.
    const uint32_t parent = ld(c, dst + 0x14);
    const uint32_t parent_levels = parent ? std::max(1u, ld(c, parent + 12) >> 16 & 0xF) : 1;
    if (from.frame_buffer >= 0 && !d.cpu_frames.empty()) flush_cpu_frames(c, d);
    if (from.frame_buffer >= 0 && to.frame_buffer >= 0) {
        if (!packed && (d.samples_x != 1 || d.samples_y != 1)) return ret(c, 0x8876086C, 20);
        const uint32_t dst_frame = uint32_t(to.frame_buffer);
        const bool raw_dst = packed && dst_frame == d.renderer->back_index();
        using CopyRegion = gfx::Renderer::CopyRegion;
        CopyRegion one;
        std::vector<CopyRegion> many;
        if (moves.size() > 1) many.resize(moves.size());
        const std::span<CopyRegion> regions = moves.size() == 1 ? std::span(&one, 1) : std::span(many);
        for (size_t n = 0; n < moves.size(); ++n) {
            const Move& move = moves[n];
            regions[n] = {uint32_t(move.l), uint32_t(move.t), uint32_t(move.r - move.l), uint32_t(move.b - move.t),
                          uint32_t(move.x), uint32_t(move.y)};
        }
        const bool copied = d.renderer->copy_between_frame_buffers(frame, dst_frame, regions);
        if (!copied) {
            const gfx::Image source = packed_source ? d.renderer->read_back_buffer_samples() : d.renderer->read_frame_buffer(frame);
            gfx::Image& part = d.frame_copy_pixels;
            for (const Move& move : moves) {
                if (source.rgba.empty()) break;  // no memory to read it back
                part.width = uint32_t(move.r - move.l);
                part.height = uint32_t(move.b - move.t);
                if (!part.width || !part.height) continue;
                const size_t row = size_t(part.width) * 4;
                part.rgba.resize(row * part.height);
                for (uint32_t y = 0; y < part.height; ++y)
                    std::memcpy(part.rgba.data() + y * row, source.rgba.data() + (size_t(uint32_t(move.t) + y) * source.width + uint32_t(move.l)) * 4, row);
                if (raw_dst) d.renderer->write_back_buffer_samples(uint32_t(move.x), uint32_t(move.y), part);
                else d.renderer->write_frame_buffer_rect(dst_frame, uint32_t(move.x), uint32_t(move.y), part);
            }
        }
        if (dst_frame == d.renderer->back_index()) d.back_buffer_snapshot_valid = false;
        if (dst_frame == d.renderer->front_index()) d.renderer->show_front();
        return ret(c, 0, 20);
    }
    if (!to.rgb565 && from.frame_buffer >= 0 && parent_levels == 1 && aligned && (frame == d.renderer->back_index() || frame == d.renderer->front_index())) {
        const uint32_t dst_fmt = (ld(c, dst + 12) >> 8) & 0xFF;
        Device::TargetTexture& t = texture_target(c, d, to.data, to.width, to.height, dst_fmt, to.pitch);
        using CopyRegion = gfx::Renderer::CopyRegion;
        CopyRegion one;
        std::vector<CopyRegion> many;
        if (moves.size() > 1) many.resize(moves.size());
        const std::span<CopyRegion> regions = moves.size() == 1 ? std::span(&one, 1) : std::span(many);
        for (size_t i = 0; i < moves.size(); ++i) {
            const Move& mv = moves[i];
            regions[i] = {uint32_t(mv.l), uint32_t(mv.t), uint32_t(mv.r - mv.l), uint32_t(mv.b - mv.t), uint32_t(mv.x), uint32_t(mv.y)};
        }
        d.renderer->copy_frame_to_target(frame, t.texture.id, regions, src_samples_x, src_samples_y);
        t.guest_current = false;
        ret(c, 0, 20);
        return;
    }
    // A surface into a frame buffer (the game's blit to the screen,
    // 0x138660, which the movie player uses for each frame): the pixels go
    // into the renderer's image, the whole of it when one rectangle covers
    // it, else each rectangle into its place, the rest of the frame left as
    // drawn (at a render resolution above the game's too: nothing is read
    // back and written again at the game's size). With multisampling each
    // pixel is the mean of its samples, as the console's filter at Swap
    // makes it (a box over the sample grid; the movies' doubled pixels come
    // out exactly). Rectangles must then cover whole pixels.
    if (to.frame_buffer >= 0) {
        if (!d.cpu_frames.empty()) flush_cpu_frames(c, d);
        hand_back_target(c, d, from.data);
        const uint32_t i = uint32_t(to.frame_buffer);
        const bool packed_destination = i == d.renderer->back_index() && packed;
        // Packed images accept each sample separately. Other devices still
        // map many sample positions onto one host pixel.
        const uint32_t sx = packed_destination ? 1 : dst_samples_x, sy = packed_destination ? 1 : dst_samples_y;
        for (const Move& mv : moves)
            if (mv.x % int32_t(sx) || mv.y % int32_t(sy) || (mv.r - mv.l) % int32_t(sx) || (mv.b - mv.t) % int32_t(sy))
                unmodelled(fn, "a copy into part of a multisampled pixel");
        if (to.width != d.width * ((supplied_samples && packed_destination) ? 2u : 1u) || to.height != d.height)
            unmodelled(fn, "a frame buffer whose image isn't the surface's size");
        const bool whole = moves.size() == 1 && moves[0].x == 0 && moves[0].y == 0 && uint32_t(moves[0].r - moves[0].l) == to_w &&
                           uint32_t(moves[0].b - moves[0].t) == to_h;
        const rt::Mem m = mem(c);
        // A rectangle's pixels, in the frame's (whole pixels, samples averaged).
        auto pixels = [&](const Move& mv, gfx::Image& im) {
            im.width = uint32_t(mv.r - mv.l) / sx, im.height = uint32_t(mv.b - mv.t) / sy;
            im.rgba.resize(size_t(im.width) * im.height * 4);
            // Bink writes linear rows. The one- and two-sample paths can
            // select the pixel format once and average each expanded channel
            // with the same upward rounding as the general path.
            if (from.linear && sy == 1 && (sx == 1 || sx == 2)) {
                auto rows = [&]<bool Rgb565, uint32_t Samples>() {
                    constexpr uint32_t bytes_per_pixel = Rgb565 ? 2 : 4;
                    const auto load = [&](uint32_t addr) {
                        if constexpr (Rgb565) return rgb565_to_argb(rt::ld16(m, addr, 0));
                        else return rt::ld32(m, addr, 0);
                    };
                    for (uint32_t y = 0; y < im.height; ++y) {
                        const uint32_t row = from.data + pixel_offset(from, uint32_t(mv.l), uint32_t(mv.t) + y);
                        uint8_t* out = im.rgba.data() + size_t(y) * im.width * 4;
                        for (uint32_t x = 0; x < im.width; ++x, out += 4) {
                            const uint32_t at = row + bytes_per_pixel * Samples * x;
                            uint32_t pixel = load(at);
                            if constexpr (Samples == 2) {
                                const uint32_t other = load(at + bytes_per_pixel);
                                pixel = (pixel | other) - (((pixel ^ other) & 0xFEFEFEFEu) >> 1);
                            }
                            out[0] = uint8_t(pixel >> 16);
                            out[1] = uint8_t(pixel >> 8);
                            out[2] = uint8_t(pixel);
                            out[3] = uint8_t(pixel >> 24);
                        }
                    }
                };
                if (from.rgb565) {
                    if (sx == 2) rows.template operator()<true, 2>();
                    else rows.template operator()<true, 1>();
                } else {
                    if (sx == 2) rows.template operator()<false, 2>();
                    else rows.template operator()<false, 1>();
                }
                return;
            }
            for (int32_t y = mv.t; y < mv.b; y += int32_t(sy))
                for (int32_t x = mv.l; x < mv.r; x += int32_t(sx)) {
                    uint32_t sum[4] = {};
                    for (uint32_t v = 0; v < sy; ++v)
                        for (uint32_t u = 0; u < sx; ++u) {
                            const uint32_t at = from.data + pixel_offset(from, uint32_t(x) + u, uint32_t(y) + v);
                            const uint32_t w = from.rgb565 ? rgb565_to_argb(rt::ld16(m, at, 0)) : rt::ld32(m, at, 0);
                            sum[0] += w >> 16 & 0xFF, sum[1] += w >> 8 & 0xFF, sum[2] += w & 0xFF, sum[3] += w >> 24;
                        }
                    const uint32_t n = sx * sy;
                    uint8_t* o = &im.rgba[(size_t(y - mv.t) / sy * im.width + size_t(x - mv.l) / sx) * 4];
                    for (int k = 0; k < 4; ++k) o[k] = uint8_t((sum[k] + n / 2) / n);
                }
        };
        gfx::Image& im = d.frame_copy_pixels;
        if (packed_destination) {
            for (const Move& mv : moves) {
                if (mv.r == mv.l || mv.b == mv.t) continue;
                pixels(mv, im);
                d.renderer->write_back_buffer_samples(uint32_t(mv.x), uint32_t(mv.y), im);
            }
        } else if (whole) {
            pixels(moves[0], im);
            d.renderer->write_frame_buffer(i, im);
        } else {
            for (const Move& mv : moves) {
                if (mv.r == mv.l || mv.b == mv.t) continue;
                pixels(mv, im);
                d.renderer->write_frame_buffer_rect(i, uint32_t(mv.x) / sx, uint32_t(mv.y) / sy, im);
            }
        }
        if (i == d.renderer->back_index()) d.back_buffer_snapshot_valid = false;
        if (i == d.renderer->back_index() && whole && from.frame_buffer < 0) d.frame_copied_whole = true;  // a movie's picture (show_movie_shape)
        if (i == d.renderer->front_index()) d.renderer->show_front();
        ret(c, 0, 20);
        return;
    }
    ++d.memory_epoch;  // the destination's memory changes
    const uint32_t bpp = to.rgb565 ? 2 : 4;
    track_write(d, to.data, to.linear ? uint64_t(to.pitch) * to.height : uint64_t(to.width) * to.height * bpp, false, false);
    // Textures the GPU drew into come back to guest memory first, so the
    // copy reads and writes what the console's memory would hold.
    hand_back_target(c, d, from.data);
    hand_back_target(c, d, to.data);

    const rt::Mem m = mem(c);
    // Plain linear surfaces can copy whole rows. Keep the per-pixel path
    // for swizzled layouts and for aliases of the same guest memory.
    if (from.frame_buffer < 0 && from.linear && to.linear) {
        const uint64_t from_end = uint64_t(from.data) + uint64_t(from.pitch) * from.height;
        const uint64_t to_end = uint64_t(to.data) + uint64_t(to.pitch) * to.height;
        const bool disjoint = from_end <= to.data || to_end <= from.data;
        if (disjoint && from_end <= c.mem_size && to_end <= c.mem_size && from.pitch >= from.width * bpp && to.pitch >= to.width * bpp) {
            for (const Move& mv : moves) {
                const uint32_t bytes = uint32_t(mv.r - mv.l) * bpp;
                if (!bytes) continue;
                uint32_t src_row = from.data + pixel_offset(from, uint32_t(mv.l), uint32_t(mv.t));
                uint32_t dst_row = to.data + pixel_offset(to, uint32_t(mv.x), uint32_t(mv.y));
                for (int32_t y = mv.t; y < mv.b; ++y) {
                    rt::traced(dst_row, bytes);
                    std::memcpy(m.base + dst_row, m.base + src_row, bytes);
                    src_row += from.pitch;
                    dst_row += to.pitch;
                }
            }
            ret(c, 0, 20);
            return;
        }
    }
    gfx::Image source;  // only for a frame buffer
    if (from.frame_buffer >= 0) {
        source = packed_source ? d.renderer->read_back_buffer_samples() : d.renderer->read_frame_buffer(frame);
        if (source.rgba.empty()) return ret(c, 0, 20);  // no memory to read it back
        if (source.width != (packed_source ? from_w : from.width) || source.height != (packed_source ? from_h : from.height))
            unmodelled(fn, "a frame buffer whose image isn't the surface's size");
    }
    auto read = [&](uint32_t x, uint32_t y) {
        if (from.frame_buffer < 0) {
            const uint32_t address = from.data + pixel_offset(from, x, y);
            return from.rgb565 ? uint32_t(rt::ld16(m, address, 0)) : rt::ld32(m, address, 0);
        }
        const size_t pixel = packed_source ? size_t(y) * source.width + x : size_t(y / src_samples_y) * source.width + x / src_samples_x;
        const uint8_t* rgba = source.rgba.data() + pixel * 4;
        if (from.rgb565) return uint32_t((rgba[0] >> 3) << 11 | (rgba[1] >> 2) << 5 | (rgba[2] >> 3));
        return uint32_t(rgba[2]) | uint32_t(rgba[1]) << 8 | uint32_t(rgba[0]) << 16 | uint32_t(rgba[3]) << 24;
    };
    for (const Move& mv : moves)
        for (int32_t y = mv.t; y < mv.b; ++y)
            for (int32_t x = mv.l; x < mv.r; ++x) {
                const uint32_t address = to.data + pixel_offset(to, uint32_t(mv.x + x - mv.l), uint32_t(mv.y + y - mv.t));
                const uint32_t value = read(uint32_t(x), uint32_t(y));
                if (to.rgb565) rt::st16(m, address, uint16_t(value), 0);
                else rt::st32(m, address, value, 0);
            }
    ret(c, 0, 20);
}

// ------------------------------------------------- the push-buffer sink
// The lifted D3D code writes GPU methods through the device's push pointer
// (+0) and limit (+4) as it goes. Nothing reads them: the renderer takes
// its state from D3D's when it draws. So the device's push buffer is a
// sink, and MakeSpace and its sized form (where the original waits for the
// GPU to make room) rewind it.
constexpr uint32_t kPushSinkBytes = 0x100000, kPushSinkLimit = 0x40000;
void init_push_sink(rt::Context& c, Device& d) {
    d.push_sink = contiguous(kPushSinkBytes, 0, kPhysicalLimit - 1, 0x1000, 4);
    if (!d.push_sink) rt::trap(0, "D3D: out of guest memory for the push-buffer sink");
    st(c, device_storage(), d.push_sink);
    st(c, device_storage() + 4, d.push_sink + kPushSinkLimit);
}
// PPUSH D3DDevice_MakeSpace(): room, when the push pointer has reached the limit.
void make_space(rt::Context& c) {
    const Device& d = device("D3DDevice_MakeSpace");
    st(c, device_storage(), d.push_sink);
    ret(c, d.push_sink, 0);
}
// PPUSH (0x15E2D0)(CDevice*, DWORD Count): room for Count dwords, past the
// limit by up to 0x200 bytes as the original allows.
uint32_t reserve_push_space(rt::Context& c, uint32_t dev, uint32_t dwords) {
    static constexpr const char* fn = "D3D push-buffer reservation";
    const Device& d = device(fn);
    if (dev != device_storage()) unmodelled(fn, strf("a device at %08X", dev));
    if (4ull * dwords > kPushSinkBytes - kPushSinkLimit - 0x200) unmodelled(fn, strf("%u dwords", dwords));
    uint32_t at = ld(c, dev);
    if (at + 4 * dwords >= ld(c, dev + 4) + 0x200) st(c, dev, at = d.push_sink);
    return at;
}

void make_requested_space(rt::Context& c) { ret(c, reserve_push_space(c, arg(c, 0), arg(c, 1)), 8); }
void make_requested_space_from_global(rt::Context& c) { ret(c, reserve_push_space(c, device_storage(), arg(c, 0)), 4); }

std::optional<uint32_t> reserve_pal_guest_push_space(rt::Context& c) {
    constexpr uint32_t kGuestPushMode = 0x04;
    const bool usa = g_d3d_addresses == &kHitAndRunUsaD3d;
    const uint32_t push_buffer = usa ? hit_and_run_usa::kD3dGuestPushBufferOffset : hit_and_run::kD3dGuestPushBufferOffset;
    const uint32_t push_bytes = usa ? hit_and_run_usa::kD3dGuestPushBytesOffset : hit_and_run::kD3dGuestPushBytesOffset;
    const uint32_t dev = device_storage();
    if (!(ld(c, dev + kDevFlags) & kGuestPushMode)) return std::nullopt;

    // PAL 0x223A1F–0x223A42 (USA 0x222783–0x2227A2) counts the bytes already written in this
    // segment, then starts again at the guest buffer's Data pointer. It
    // leaves the limit alone and ignores the two ring reservation sizes.
    constexpr const char* fn = "D3D push-buffer reservation";
    (void)device(fn);
    const uint32_t buffer = ld(c, dev + push_buffer);
    if (!buffer) unmodelled(fn, "recording without a PAL guest push buffer");
    const uint32_t begin = ld(c, buffer + 4);
    const uint32_t segment_bytes = ld(c, dev) - begin;
    st(c, dev + push_bytes, ld(c, dev + push_bytes) + segment_bytes);
    st(c, dev, begin);
    return begin;
}

void make_space_pal(rt::Context& c) {
    if (const auto at = reserve_pal_guest_push_space(c)) ret(c, *at, 0);
    else make_space(c);
}

void make_requested_space_pal(rt::Context& c) {
    if (const auto at = reserve_pal_guest_push_space(c)) {
        ret(c, *at, 8);
        return;
    }
    const uint64_t bytes = std::max(arg(c, 0), arg(c, 1));
    ret(c, reserve_push_space(c, device_storage(), uint32_t((bytes + 3) / 4)), 8);
}

// ------------------------------------------------- draws
struct DrawFields {
    uint32_t pixel_shader, vertex_shader, w_scale, z_scale, sample_scale;
    uint32_t transforms, screen_offset, material, back_material, textures, palettes;
    uint32_t vertex_program, enabled_lights;
};

constexpr DrawFields kLegacyDrawFields{
    kDevPixelShader, kDevVertexShader, kDevWScale, kDevZScale, kDevSampleScale,
    kDevTransforms, kDevScreenOffset, kDevMaterial, kDevBackMaterial, kDevTextures, kDevPalettes,
    kDevVsProgram, kDevEnabledLights,
};
constexpr DrawFields kNewerDrawFields{
    scarface::kD3dPixelShaderOffset, scarface::kD3dVertexShaderOffset,
    scarface::kD3dWScaleOffset, scarface::kD3dZScaleOffset, scarface::kD3dSampleScaleOffset,
    scarface::kD3dTransformsOffset, scarface::kD3dScreenOffset, scarface::kD3dMaterialOffset,
    scarface::kD3dBackMaterialOffset, scarface::kD3dTexturesOffset, scarface::kD3dPalettesOffset,
    scarface::kD3dVertexProgramOffset, scarface::kD3dEnabledLightsOffset,
};
constexpr DrawFields kHitAndRunDrawFields{
    hit_and_run::kD3dPixelShaderOffset, hit_and_run::kD3dVertexShaderOffset,
    hit_and_run::kD3dWScaleOffset, hit_and_run::kD3dZScaleOffset, hit_and_run::kD3dSampleScaleOffset,
    hit_and_run::kD3dTransformsOffset, hit_and_run::kD3dScreenOffset, hit_and_run::kD3dMaterialOffset,
    hit_and_run::kD3dBackMaterialOffset, hit_and_run::kD3dTexturesOffset, hit_and_run::kD3dPalettesOffset,
    hit_and_run::kD3dVertexProgramOffset, hit_and_run::kD3dEnabledLightsOffset,
};

constexpr DrawFields kHitAndRunUsaDrawFields{
    hit_and_run_usa::kD3dPixelShaderOffset, hit_and_run_usa::kD3dVertexShaderOffset,
    hit_and_run_usa::kD3dWScaleOffset, hit_and_run_usa::kD3dZScaleOffset, hit_and_run_usa::kD3dSampleScaleOffset,
    hit_and_run_usa::kD3dTransformsOffset, hit_and_run_usa::kD3dScreenOffset, hit_and_run_usa::kD3dMaterialOffset,
    hit_and_run_usa::kD3dBackMaterialOffset, hit_and_run_usa::kD3dTexturesOffset, hit_and_run_usa::kD3dPalettesOffset,
    hit_and_run_usa::kD3dVertexProgramOffset, hit_and_run_usa::kD3dEnabledLightsOffset,
};

// (Its screen offset isn't in the device: screen_offset.)
constexpr DrawFields kEarlyDrawFields{
    road_rage_e3::kD3dPixelShaderOffset, road_rage_e3::kD3dVertexShaderOffset,
    road_rage_e3::kD3dWScaleOffset, road_rage_e3::kD3dZScaleOffset, road_rage_e3::kD3dSampleScaleOffset,
    road_rage_e3::kD3dTransformsOffset, 0, road_rage_e3::kD3dMaterialOffset,
    road_rage_e3::kD3dBackMaterialOffset, road_rage_e3::kD3dTexturesOffset, road_rage_e3::kD3dPalettesOffset,
    road_rage_e3::kD3dVertexProgramOffset, road_rage_e3::kD3dEnabledLightsOffset,
};

const DrawFields& draw_fields() {
    if (early_device()) return kEarlyDrawFields;
    if (g_d3d_addresses == &kHitAndRunD3d) return kHitAndRunDrawFields;
    if (g_d3d_addresses == &kHitAndRunUsaD3d) return kHitAndRunUsaDrawFields;
    return g_d3d_addresses->newer_device ? kNewerDrawFields : kLegacyDrawFields;
}

uint32_t vertex_constant_shadow(const char* fn, uint32_t dev) {
    if (g_d3d_addresses == &kHitAndRunD3d) return hit_and_run::kD3dVertexConstantShadow;
    if (g_d3d_addresses == &kHitAndRunUsaD3d) return hit_and_run_usa::kD3dVertexConstantShadow;
    if (g_d3d_addresses == &kScarfaceD3d) return scarface::kD3dVertexConstantShadow;
    if (g_d3d_addresses == &kCrashD3d) return crash_d3d::kD3dVertexConstantShadow;
    if (g_d3d_addresses->newer_device) unmodelled(fn, "drawing without a verified vertex constant shadow");
    return dev + (early_device() ? road_rage_e3::kD3dVertexConstantsOffset : kDevVsConstants);
}

// The screen-space offset's x (0) or y (1). The alpha kit has only the
// pixel-centre bias in it, a constant of its code (0x5521B4).
float screen_offset(const rt::Context& c, uint32_t axis) {
    if (early_device()) return 17.0f / 32;
    return std::bit_cast<float>(ld(c, device_storage() + draw_fields().screen_offset + 4 * axis));
}

// The slot in the vertex program's memory the selected program starts at
// (the alpha kit has no word for it: the game never selects another).
uint32_t program_start(const rt::Context& c) {
    return early_device() ? 0 : ld(c, device_storage() + draw_fields().vertex_shader + 8);
}

// Where the state (as the later kit numbers them: kTs..., 0 the address
// modes on) of a texture stage is. The alpha kit has the stage's operations
// first, then the sampler's states; from the bump matrix on they agree.
uint32_t ts_slot(uint32_t stage, uint32_t state) {
    if (early_device() && state < 22) state = state < 12 ? state + 10 : state - 12;
    return g_d3d_addresses->texture_states + 4 * (32 * stage + state);
}

// Attribute n of a vertex shader object: where its {stream, offset, format}
// is. The alpha kit keeps a fixed-function format's texture coordinate sets
// apart (vertex_attributes puts them in place).
uint32_t attribute_slot(uint32_t vs, uint32_t n) { return vs + (early_device() ? road_rage_e3::kD3dShaderSlots : 0x14u) + 16 * n; }

// A shader object's sixteen attributes in order, four words each, as the
// state flush sends them.
using VertexAttributes = std::array<uint32_t, 64>;
VertexAttributes vertex_attributes(const rt::Context& c, uint32_t vs) {
    VertexAttributes out;
    rt::check(mem(c), attribute_slot(vs, 0), attribute_slot(0, early_device() ? road_rage_e3::kD3dShaderSets + 4 : 16) - attribute_slot(0, 0), 0);
    std::memcpy(out.data(), mem(c).base + attribute_slot(vs, 0), sizeof out);
    if (!early_device()) return out;
    const uint32_t flags = ld(c, vs + 4), sets = std::min(ld(c, vs + road_rage_e3::kD3dShaderSetCount), 4u);
    if (has_vertex_program(flags)) return out;
    for (uint32_t n = 0; n < 4; ++n) {
        // Pre-transformed vertices are routed here; the fixed-function
        // program routes the sets itself (TexcoordRoutes).
        const uint32_t set = flags & 2 ? ld(c, ts_slot(n, 28)) & 0xFFFF : n;  // D3DTSS_TEXCOORDINDEX
        uint32_t* to = &out[4 * (9 + n)];
        if (set < sets) std::memcpy(to, mem(c).base + attribute_slot(vs, road_rage_e3::kD3dShaderSets + set), 16);
        else to[2] = 2;  // disabled
    }
    return out;
}

// The XDK's fastcall NotInline variants write directly to the NV2A.
// Draws read the SDK's software shadow, so apply those writes there as well.
void scarface_write_vs_constants(rt::Context& c, uint32_t dwords) {
    const uint32_t first = c.ecx;
    constexpr uint32_t registers = gfx::nv2a::kVsConstants;
    if (first >= registers || dwords > (registers - first) * 4)
        unmodelled("D3DDevice_SetVertexShaderConstant", strf("%u words from hardware register %u", dwords, first));
    if (!dwords) return;
    const uint32_t bytes = dwords * 4;
    rt::check(mem(c), c.edx, bytes, 0);
    std::memmove(c.mem + scarface::kD3dVertexConstantShadow + first * 16, c.mem + c.edx, bytes);
}

void scarface_vs_constant_1(rt::Context& c) {
    scarface_write_vs_constants(c, 4);
    ret(c, c.eax, 0);
}

void scarface_vs_constant_n(rt::Context& c) {
    const uint32_t dwords = arg(c, 0);
    scarface_write_vs_constants(c, dwords);
    if (dwords >= 16) c.ftop = 0;  // the block-copy path enters MMX mode
    c.ftag = 0;  // the original finishes its upload with EMMS
    ret(c, c.eax, 4);
}

// A draw does what the original's state flush (CDevice_SetStateVB,
// 0x162850) does to D3D's own bookkeeping (the dirty flags it consumes: all
// but 0xC0000020; the base vertex index it last used at +0x20; the device's
// has-drawn flag 0x800 at +8), and records the draw for the renderer with a
// copy of the vertices it reads, so the game may reuse its buffers as soon
// as the call returns. The vertex arrays come from the shader object's
// attribute slots ({stream, offset, format} at +0x14 + 16 * slot, in the
// GPU's order: the table the flush reorders them by, 0x1F5F00, is the
// identity; format 2 is disabled) and D3D_g_Stream ({stride, offset,
// vertex buffer} each).
uint32_t attribute_bytes(uint32_t format) {
    const uint32_t type = format & 0xF, size = (format >> 4) & 0xF;
    switch (type) {
        case 0: case 4: return size;        // UB_D3D, UB_OGL
        case 1: case 5: return 2 * size;    // S1, S32K
        case 2: return size == 7 ? 12 : 4 * size;  // F; size 7 is "3W" (D3DVSDT_FLOAT2H): three floats
        case 6: return 4 * size;            // CMP (11:11:10)
        default: return 0;
    }
}

void consume_dirty_state(rt::Context& c, uint32_t base_vertex) {
    const uint32_t dirty = ld(c, g_d3d_addresses->dirty_flags);
    if (early_device()) return st(c, g_d3d_addresses->dirty_flags, dirty & ~0x7FFu);
    st(c, g_d3d_addresses->dirty_flags, dirty & 0xC0000020u);
    if (!(dirty & 0x40000000u) && ((dirty & 0x40u) || ld(c, device_storage() + kDevVertexBase) != base_vertex))
        st(c, device_storage() + kDevVertexBase, base_vertex);
}

void notice_once(Device& d, const std::string& what) {
    if (std::ranges::find(d.said, what) != d.said.end()) return;
    d.said.push_back(what);
    qilin::log_out("qilin_run: D3D: %s isn't drawn yet\n", what.c_str());
}


// The constant the projection starts at in a program whose first four
// writes of oPos are dp4 (or dph) oPos.x … oPos.w of one temporary (the
// eye position) with four constants in a row; else -1. (The writes after
// them are D3D's screen-space step, from r12, which oPos is.)
int camera_matrix_of(const gfx::vsh::Program& p) {
    int n = -1, seen = 0, temp = -1;
    gfx::vsh::Mac mac = gfx::vsh::Mac::Nop;
    for (const gfx::vsh::Instruction& in : p.code) {
        if (in.out_is_const || in.out_address != gfx::vsh::kPos || !in.out_mask) continue;
        if (seen == 15) break;
        const int i = std::countl_zero(uint8_t(in.out_mask << 4));  // x 0 … w 3
        const gfx::vsh::Operand& a = in.a;
        if (in.out_from_ilu || (in.mac != gfx::vsh::Mac::Dp4 && in.mac != gfx::vsh::Mac::Dph) || std::popcount(in.out_mask) != 1 || in.relative ||
            a.kind != gfx::vsh::Src::Temp || a.negate || a.swizzle[0] != 0 || a.swizzle[1] != 1 || a.swizzle[2] != 2 || a.swizzle[3] != 3 ||
            in.b.kind != gfx::vsh::Src::Const || in.b.negate)
            return -1;
        if (i == 0) n = in.constant, seen = 0, temp = a.index, mac = in.mac;
        if (n < 0 || in.constant != n + i || a.index != temp || in.mac != mac || (seen & (1 << i))) return -1;
        seen |= 1 << i;
    }
    return seen == 15 && n + 4 <= 192 ? n : -1;
}

// The constant a program's position matrix starts at, if its first four
// instructions are dp4 oPos.x … oPos.w of v0 with four constants in a row;
// else -1.
int position_matrix_of(const gfx::vsh::Program& p) {
    if (p.code.size() < 4) return -1;
    const int n = p.code[0].constant;
    for (int i = 0; i < 4; ++i) {
        const gfx::vsh::Instruction& in = p.code[size_t(i)];
        const gfx::vsh::Operand& a = in.a;
        if (in.mac != gfx::vsh::Mac::Dp4 || in.out_is_const || in.out_from_ilu || in.out_address != gfx::vsh::kPos ||
            in.out_mask != (8 >> i) || in.relative || in.constant != n + i || a.kind != gfx::vsh::Src::Input || a.index != 0 ||
            a.negate || a.swizzle[0] != 0 || a.swizzle[1] != 1 || a.swizzle[2] != 2 || a.swizzle[3] != 3 || in.b.kind != gfx::vsh::Src::Const)
            return -1;
    }
    return n;
}

// The runs of a program's constants (vec4s 0-191) its instructions read, as
// the renderer works out what a draw's vertex block must hold
// (VulkanRenderer::constants_read): all of them for a program indexing by
// a0.x, naming one past them, or not known.
std::vector<std::array<uint8_t, 2>> constant_runs(const gfx::vsh::Program* p) {
    std::array<bool, gfx::nv2a::kVsConstants> read{};
    bool all = !p;
    if (p)
        for (const gfx::vsh::Instruction& in : p->code) {
            if (in.a.kind != gfx::vsh::Src::Const && in.b.kind != gfx::vsh::Src::Const && in.c.kind != gfx::vsh::Src::Const) continue;
            if (in.relative || in.constant >= gfx::nv2a::kVsConstants) all = true;
            else read[in.constant] = true;
        }
    if (all) read.fill(true);
    std::vector<std::array<uint8_t, 2>> runs;
    for (uint32_t n = 0; n < gfx::nv2a::kVsConstants;) {
        if (!read[n]) {
            ++n;
            continue;
        }
        uint32_t end = n;
        while (end < gfx::nv2a::kVsConstants && read[end]) ++end;
        runs.push_back({uint8_t(n), uint8_t(end - n)});
        n = end;
    }
    return runs;
}

void convert_attribute(const uint8_t* p, uint32_t format, float* out) {
    const uint32_t type = format & 0xF, size = (format >> 4) & 0xF;
    out[0] = out[1] = out[2] = 0, out[3] = 1;
    switch (type) {
        case 0:  // UB_D3D: a D3DCOLOR (B, G, R, A in memory) reads as R, G, B, A
            if (size == 4) {
                out[0] = p[2] / 255.0f, out[1] = p[1] / 255.0f, out[2] = p[0] / 255.0f, out[3] = p[3] / 255.0f;
                break;
            }
            [[fallthrough]];
        case 4:  // UB_OGL
            for (uint32_t k = 0; k < size && k < 4; ++k) out[k] = p[k] / 255.0f;
            break;
        case 1:  // S1: signed normalized, (2s + 1) / 65535
            for (uint32_t k = 0; k < size && k < 4; ++k) {
                int16_t v;
                std::memcpy(&v, p + 2 * k, 2);
                out[k] = (2.0f * v + 1.0f) / 65535.0f;
            }
            break;
        case 5:  // S32K: signed, not normalized
            for (uint32_t k = 0; k < size && k < 4; ++k) {
                int16_t v;
                std::memcpy(&v, p + 2 * k, 2);
                out[k] = float(v);
            }
            break;
        case 2:  // F
            if (size == 7) {  // 3W, D3DVSDT_FLOAT2H: (x, y, 0, w) from three floats
                std::memcpy(&out[0], p, 8);
                std::memcpy(&out[3], p + 8, 4);
                break;
            }
            for (uint32_t k = 0; k < size && k < 4; ++k) std::memcpy(&out[k], p + 4 * k, 4);
            break;
        case 6: {  // CMP: 11, 11 and 10 signed bits, normalized
            uint32_t v;
            std::memcpy(&v, p, 4);
            auto sn = [](uint32_t bits, uint32_t n) {
                const int32_t s = int32_t(bits << (32 - n)) >> (32 - n);
                return (2.0f * float(s) + 1.0f) / float((1u << n) - 1);
            };
            out[0] = sn(v & 0x7FF, 11), out[1] = sn(v >> 11 & 0x7FF, 11), out[2] = sn(v >> 22, 10);
            break;
        }
        default: break;
    }
}

// A run of `count` attributes `stride` bytes apart, as convert_attribute
// converts each, with the format chosen once for the run.
// A byte over 255 as a float, each the same quotient as the division.
const std::array<float, 256> kUnorm8 = [] {
    std::array<float, 256> t{};
    for (uint32_t k = 0; k < 256; ++k) t[k] = float(k) / 255.0f;
    return t;
}();
// F with `size` floats: each vertex's copied with the size known at compile
// time (a copy of a run-time size was a call to memcpy for each vertex).
template <uint32_t size>
void copy_float_run(const uint8_t* p, uint32_t stride, uint32_t count, float* out) {
    for (uint32_t i = 0; i < count; ++i, p += stride, out += 4) {
        float v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        std::memcpy(v, p, 4 * size);
        std::memcpy(out, v, sizeof v);
    }
}
void convert_attribute_run(const uint8_t* p, uint32_t stride, uint32_t count, uint32_t format, float* out) {
    const uint32_t type = format & 0xF, size = (format >> 4) & 0xF;
    if (type == 2 && size >= 1 && size <= 4) {  // F: the common case, floats copied
        switch (size) {
            case 1: copy_float_run<1>(p, stride, count, out); break;
            case 2: copy_float_run<2>(p, stride, count, out); break;
            case 3: copy_float_run<3>(p, stride, count, out); break;
            default: copy_float_run<4>(p, stride, count, out); break;
        }
    } else if (type == 0 && size == 4) {  // UB_D3D colour
        for (uint32_t i = 0; i < count; ++i, p += stride, out += 4)
            out[0] = kUnorm8[p[2]], out[1] = kUnorm8[p[1]], out[2] = kUnorm8[p[0]], out[3] = kUnorm8[p[3]];
    } else {
        for (uint32_t i = 0; i < count; ++i, p += stride, out += 4) convert_attribute(p, format, out);
    }
}

// A draw's vertices and index sequence are built in one set of buffers per
// host thread, kept from draw to draw (a draw is several of them, many
// times a frame): neither allocated nor moved for each.
thread_local Vertices t_spare_vertices;
thread_local std::vector<uint32_t> t_spare_sequence;
Vertices& take_vertices() {
    Vertices& v = t_spare_vertices;
    v.count = v.mask = v.constant = 0;
    std::fill_n(v.arena, 16, gfx::DrawCmd::kNoArena);
    return v;
}
std::vector<uint32_t>& take_sequence(uint32_t n) {
    std::vector<uint32_t>& s = t_spare_sequence;
    s.resize(n);
    return s;
}

// The shader object's hardware attributes in order: slot n's {stream, offset, format}.
struct Slot {
    uint32_t stream, offset, format, bytes;
};

struct VertexStreamLayout {
    uint64_t hash = 0x9E3779B97F4A7C15ull;
    uint32_t first = UINT32_MAX, end = 0;
    uint32_t attributes = 0;
};

struct VertexDeclaration {
    std::array<Slot, 16> slots{};
    std::array<VertexStreamLayout, 16> streams{};
    uint32_t attributes = 0;
};

const VertexDeclaration& vertex_declaration(rt::Context& c, const char* fn) {
    const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader);
    // The same 256 bytes of slots as the last draw's (most draws): the same answer.
    thread_local VertexAttributes t_words;
    thread_local VertexDeclaration t_declaration;
    thread_local bool t_valid = false;
    const VertexAttributes words = vertex_attributes(c, vs);
    if (t_valid && t_words == words) return t_declaration;
    VertexDeclaration out;
    for (uint32_t n = 0; n < 16; ++n) {
        Slot& slot = out.slots[n];
        slot = {words[4 * n], words[4 * n + 1], words[4 * n + 2], 0};
        if (slot.format == 2) continue;
        slot.bytes = attribute_bytes(slot.format);
        if (!slot.bytes || slot.stream >= out.streams.size())
            unmodelled(fn, strf("vertex attribute %u: format %#x, stream %u", n, slot.format, slot.stream));
        auto& stream = out.streams[slot.stream];
        stream.hash = (stream.hash ^ (uint64_t(n) << 56 | uint64_t(slot.offset) << 24 | slot.format)) * 0xFF51AFD7ED558CCDull;
        stream.first = std::min(stream.first, slot.offset);
        stream.end = std::max(stream.end, slot.offset + slot.bytes);
        stream.attributes |= 1u << n;
        out.attributes |= 1u << n;
    }
    t_words = words;
    t_declaration = out, t_valid = true;
    return t_declaration;
}

// Draws of this many vertices or more keep their converted streams in the
// vertex arena; smaller ones cost less to convert than to look up.
constexpr uint32_t kArenaMinVertices = 16;
// A stream whose bytes change this many draws in a row is drawn the old
// way (converted for each draw, as its own vertices, no comparison) for a while.
constexpr uint32_t kUnstableChanges = 3, kUnstableSwaps = 300;
void forget_vertex_run(Device& d, Device::VertexRun& r) {
    if (r.vertices) d.renderer->arena_free(r.first, r.vertices);
    r.vertices = 0;
}

// Runs not drawn lately leave the arena (periodically, or under pressure).
void sweep_vertex_runs(Device& d, uint32_t idle) {
    for (auto it = d.vertex_runs.begin(); it != d.vertex_runs.end();) {
        if (d.swaps - it->second.used > idle) {
            forget_vertex_run(d, it->second);
            it = d.vertex_runs.erase(it);
            d.vertex_runs_front.clear(), d.last_run = nullptr;
        } else {
            ++it;
        }
    }
}

// One stream's attributes for a run of vertices from the vertex arena:
// as converted before if the guest's bytes are the same, else converted
// into it now. False to convert them for this draw only (a small draw, a
// stream that keeps changing, or no room).
constexpr uint32_t kSettledSwaps = 60;
bool stream_from_arena(rt::Context& c, Device& d, const VertexDeclaration& decl, uint32_t stream, uint32_t base, uint32_t stream_at,
                       uint32_t stride, uint32_t count, Vertices& v) {
    static const bool off = [] { const char* e = std::getenv("QILIN_NO_VERTEX_CACHE"); return e && *e == '1'; }();
    if (off || count < kArenaMinVertices) return false;
    const auto& layout = decl.streams[stream];
    const uint32_t src_at = stream_at + layout.first;
    const uint64_t span = uint64_t(stride) * (count - 1) + (layout.end - layout.first);
    if (uint64_t(src_at) + span > 0x100000000ull) return false;
    rt::check(mem(c), src_at, span, 0);
    const uint8_t* src = mem(c).base + src_at;
    const uint64_t key = (uint64_t(stream_at) << 32 | stride) * 0x9E3779B97F4A7C15ull ^ uint64_t(count) * 0xC2B2AE3D27D4EB4Full ^ layout.hash;
    // Admission: a run gets room in the arena only when it is drawn again in
    // a later frame than its first (GBTGhoulies: meshes made at a new
    // address every frame filled the arena with runs never drawn again, and
    // the scenery's draws were converted for their draw only, every frame).
    // Its first frame a run is converted for each draw, as a run without
    // room is.
    Device::VertexRun* run = d.vertex_runs_front.find(d.vertex_runs, key);
    if (!run) {
        const auto [candidate, inserted] = d.run_candidates.try_emplace(key, d.swaps);
        if (inserted || candidate->second == d.swaps) return ++d.runs_turned_away, false;
        d.run_candidates.erase(candidate);
        ++d.runs_admitted;
        run = &d.vertex_runs_front.get(d.vertex_runs, key);
    }
    Device::VertexRun& r = *run;
    const bool same_run = r.at == stream_at && r.stride == stride && r.count == count && r.layout == layout.hash && r.base == base;
    if (!same_run) {  // new, or another run under the same key: start over
        forget_vertex_run(d, r);
        r = Device::VertexRun{};
        r.at = stream_at, r.stride = stride, r.count = count, r.layout = layout.hash, r.base = base;
    }
    if (!r.buffer) r.buffer = &d.track.buffers[base];
    r.used = d.swaps;
    // A frame draws its runs in the last one's order: the one that came next
    // then is on its way from memory while the rest of this draw is made
    // (GBTGhoulies': a run was out of the cache by its turn).
    if (d.last_run && d.last_run != run) d.last_run->next = {key, run, r.buffer};
    d.last_run = run;
    if (r.next.run) {
        const auto* at = static_cast<const char*>(r.next.run);
        d.vertex_runs_front.prefetch(r.next.key), prefetch(at), prefetch(at + 64), prefetch(r.next.buffer);
    }
    if (r.unstable_until > d.swaps) return false;
    // Compared again only after a lock of its vertex buffer (what the CPU
    // writes, above). Where the tracking can't say, a run that hasn't changed
    // for kSettledSwaps is compared once a frame, at its first draw, and
    // again only after a lock (memory_epoch): the game draws the same floor
    // once more for each character's shadow, and comparing every draw was
    // 30 MB a frame in a fight.
    const Since since = buffer_since(d, *r.buffer, r.vertices ? r.seen : 0);
    const bool settled = r.vertices && d.swaps - r.changed >= kSettledSwaps && r.checked_swap == d.swaps && r.checked_epoch == d.memory_epoch;
    if (since == Since::Same && check_tracking() && std::memcmp(r.src.data(), src, size_t(span)) != 0)
        tracking_missed(d, "a vertex run", stream_at);
    if (since == Since::Same || (since == Since::EachFrame && settled) ||
        (r.vertices && r.src.size() == span && std::memcmp(r.src.data(), src, size_t(span)) == 0)) {
        r.changes = 0;
        r.checked_swap = d.swaps, r.checked_epoch = d.memory_epoch;
        r.seen = seen_now(d, since);
    } else {
        r.changed = d.swaps;
        if (r.vertices && ++r.changes >= kUnstableChanges) {  // changes every time: not worth keeping
            forget_vertex_run(d, r);
            r.src.clear();
            r.src.shrink_to_fit();
            r.changes = 0;
            r.unstable_until = d.swaps + kUnstableSwaps;
            return false;
        }
        // Converted afresh into new vertices (the old may still be read by
        // draws in flight), each attribute into its plane at the same index.
        forget_vertex_run(d, r);
        if (!d.renderer->arena_alloc(count, &r.first)) {
            // Dynamic meshes can fill the arena. Scanning every cached run
            // for every failed allocation then makes a frame quadratic in its
            // draws. Runs age only at Swap, so one pressure sweep per frame
            // finds everything this frame can evict. Frees are GPU-deferred:
            // retrying immediately cannot use their space. (GBTGhoulies 0.50.2.)
            if (d.vertex_pressure_sweep != d.swaps) {
                d.vertex_pressure_sweep = d.swaps;
                ++d.vertex_pressure_sweeps;
                sweep_vertex_runs(d, 2);
            }
            return ++d.arena_full, false;
        }
        r.vertices = count;
        for (uint32_t m = layout.attributes; m; m &= m - 1) {
            const uint32_t n = uint32_t(std::countr_zero(m));
            const Slot& slot = decl.slots[n];
            convert_attribute_run(mem(c).base + stream_at + slot.offset, stride, count, slot.format, d.renderer->arena_attribute(n, r.first));
        }
        r.src.assign(src, src + span);
        r.seen = seen_now(d, since);
    }
    v.mask |= layout.attributes;
    for (uint32_t m = layout.attributes; m; m &= m - 1) v.arena[std::countr_zero(m)] = r.first;
    return true;
}

struct UserVertexStream {
    uint32_t data, stride;
};

Vertices& vertex_arrays(rt::Context& c, const char* fn, uint32_t base, uint32_t first, uint32_t count,
                       const UserVertexStream* user_stream = nullptr) {
    if (!g_d3d_addresses->streams || !g_d3d_addresses->texture_states || !g_d3d_addresses->render_states)
        unmodelled(fn, "drawing without a verified stream and render-state layout");
    if (!user_stream && (ld(c, g_d3d_addresses->dirty_flags) & 0x40000000u))
        unmodelled(fn, "a draw from SetVertexShaderInput streams");
    Device& d = device(fn);
    if (c.fs_base != d.track.draw_thread && d.track.exact) {  // the tracking's premise: one thread draws
        d.track.exact = false;
        qilin::log_out("qilin_run: D3D: a draw from a second thread (%08X): every texture and vertex run is compared each frame from now on\n", c.fs_base);
    }
    Vertices& v = take_vertices();
    v.count = count;
    const VertexDeclaration& decl = vertex_declaration(c, fn);
    for (uint32_t remaining = decl.attributes; remaining;) {
        const uint32_t n = uint32_t(std::countr_zero(remaining));
        remaining &= remaining - 1;
        const Slot& slot = decl.slots[n];
        uint32_t stride, stream_at;
        if (user_stream) {
            // DrawVerticesUP reads each slot's byte offset from the one caller-owned stream.
            stride = user_stream->stride;
            stream_at = user_stream->data;
        } else {
            const uint32_t entry = g_d3d_addresses->streams + 12 * slot.stream;
            stride = ld(c, entry);
            const uint32_t vb = ld(c, entry + 8);
            if (!vb) unmodelled(fn, strf("vertex attribute %u reads stream %u, which has no buffer", n, slot.stream));
            const uint32_t data = ld(c, vb + 4);
            stream_at = data + ld(c, entry + 4) + stride * (base + first);
            if (stream_from_arena(c, d, decl, slot.stream, data, stream_at, stride, count, v)) {
                remaining &= ~decl.streams[slot.stream].attributes;
                continue;
            }
        }
        const uint64_t at = uint64_t(stream_at) + slot.offset;
        v.mask |= 1u << n;
        if (!count) {
            v.attr[n].clear();
            continue;
        }
        // The whole run, checked once (as the byte loads it replaces were),
        // then read in place; checked before the floats are sized by the
        // count (a count past guest memory was a bad_alloc, not a guest fault).
        const uint64_t span = uint64_t(stride) * (count - 1) + slot.bytes;
        if (at + span > 0x100000000ull) unmodelled(fn, strf("vertex attribute %u runs past 4 GB", n));
        rt::check(mem(c), uint32_t(at), span, 0);
        v.attr[n].resize(size_t(count) * 4);
        convert_attribute_run(mem(c).base + at, stride, count, slot.format, v.attr[n].data());
    }
    return v;
}

// These NV2A primitives map to a Vulkan topology directly.
std::optional<gfx::Primitive> native_primitive(uint32_t prim) {
    switch (prim) {
        case 1: return gfx::Primitive::Points;
        case 2: return gfx::Primitive::Lines;
        case 4: return gfx::Primitive::LineStrip;
        case 5: return gfx::Primitive::Triangles;
        case 6: return gfx::Primitive::TriangleStrip;
        default: return std::nullopt;
    }
}

// Loops, fans, quads, quad strips and polygons become indexed lists.
gfx::Primitive convert_primitive(const char* fn, uint32_t prim, std::vector<uint32_t>& seq, bool& indexed) {
    if (const auto native = native_primitive(prim)) return *native;
    // The converted list is built in a buffer kept from the last draw, which
    // takes the old sequence's buffer in turn: no allocation per draw.
    thread_local std::vector<uint32_t> t_converted;
    std::vector<uint32_t> out = std::move(t_converted);
    out.clear();
    const size_t n = seq.size();
    auto done = [&] {
        t_converted = std::move(seq);
        seq = std::move(out);
        indexed = true;
    };
    switch (prim) {
        case 3:
            for (size_t i = 0; i < n && n >= 2; ++i) out.push_back(seq[i]), out.push_back(seq[(i + 1) % n]);
            done();
            return gfx::Primitive::Lines;
        case 7: case 10:
            for (size_t i = 1; i + 1 < n; ++i) out.insert(out.end(), {seq[0], seq[i], seq[i + 1]});
            break;
        case 8:
            for (size_t i = 0; i + 3 < n; i += 4) out.insert(out.end(), {seq[i], seq[i + 1], seq[i + 2], seq[i], seq[i + 2], seq[i + 3]});
            break;
        case 9:
            for (size_t i = 0; i + 3 < n; i += 2)
                out.insert(out.end(), {seq[i], seq[i + 1], seq[i + 3], seq[i], seq[i + 3], seq[i + 2]});
            break;
        default: unmodelled(fn, strf("primitive type %u", prim));
    }
    done();
    return gfx::Primitive::Triangles;
}

// Four independent lanes over 32-byte blocks (a serial chain of multiplies
// is bound by their latency; the lanes overlap), folded into h, then the
// rest 8 bytes at a time.
uint64_t hash_bytes(const uint8_t* p, size_t n, uint64_t h = 0x9E3779B97F4A7C15ull) {
    size_t i = 0;
    if (n >= 64) {
        uint64_t lane[4] = {h, h ^ 0x632BE59BD9B4E019ull, h ^ 0x85EBCA77C2B2AE63ull, h ^ 0x27D4EB2F165667C5ull};
        for (; i + 32 <= n; i += 32)
            for (int k = 0; k < 4; ++k) {
                uint64_t w;
                std::memcpy(&w, p + i + 8 * k, 8);
                lane[k] = (lane[k] ^ w) * 0xFF51AFD7ED558CCDull;
                lane[k] ^= lane[k] >> 32;
            }
        for (int k = 0; k < 4; ++k) h = (h ^ lane[k]) * 0xC4CEB9FE1A85EC53ull, h ^= h >> 29;
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h ^ n;
}

// A byte over 255 as a float, from a table (the same values: GBTGhoulies
// found its 19 colours a draw, four divisions each, 1.6% of the game's thread).
const std::array<float, 256> kByteFloat = [] {
    std::array<float, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) t[i] = float(i) / 255.0f;
    return t;
}();
void color_to_float(uint32_t argb, float* out) {
    out[0] = kByteFloat[argb >> 16 & 0xFF], out[1] = kByteFloat[argb >> 8 & 0xFF], out[2] = kByteFloat[argb & 0xFF];
    out[3] = kByteFloat[argb >> 24];
}

gfx::BlendFactor blend_factor(const char* fn, uint32_t v) {
    switch (v) {
        case 0: return gfx::BlendFactor::Zero;
        case 1: return gfx::BlendFactor::One;
        case 0x300: return gfx::BlendFactor::SrcColor;
        case 0x301: return gfx::BlendFactor::OneMinusSrcColor;
        case 0x302: return gfx::BlendFactor::SrcAlpha;
        case 0x303: return gfx::BlendFactor::OneMinusSrcAlpha;
        case 0x304: return gfx::BlendFactor::DstAlpha;
        case 0x305: return gfx::BlendFactor::OneMinusDstAlpha;
        case 0x306: return gfx::BlendFactor::DstColor;
        case 0x307: return gfx::BlendFactor::OneMinusDstColor;
        case 0x308: return gfx::BlendFactor::SrcAlphaSaturate;
        case 0x8001: return gfx::BlendFactor::ConstantColor;
        case 0x8002: return gfx::BlendFactor::OneMinusConstantColor;
        case 0x8003: return gfx::BlendFactor::ConstantAlpha;
        case 0x8004: return gfx::BlendFactor::OneMinusConstantAlpha;
        default: unmodelled(fn, strf("blend factor %#x", v));
    }
}
gfx::BlendOp blend_op(const char* fn, uint32_t v) {
    switch (v) {
        case 0x8006: return gfx::BlendOp::Add;
        case 0x800A: return gfx::BlendOp::Subtract;
        case 0x800B: return gfx::BlendOp::ReverseSubtract;
        case 0x8007: return gfx::BlendOp::Min;
        case 0x8008: return gfx::BlendOp::Max;
        default: unmodelled(fn, strf("blend operation %#x", v));
    }
}
gfx::Compare compare(const char* fn, uint32_t v) {
    if (v < 0x200 || v > 0x207) unmodelled(fn, strf("compare function %#x", v));
    return gfx::Compare(v - 0x200);
}
gfx::StencilOp stencil_op(const char* fn, uint32_t v) {
    switch (v) {
        case 0x1E00: return gfx::StencilOp::Keep;
        case 0: return gfx::StencilOp::Zero;
        case 0x1E01: return gfx::StencilOp::Replace;
        case 0x1E02: return gfx::StencilOp::IncrementClamp;
        case 0x1E03: return gfx::StencilOp::DecrementClamp;
        case 0x150A: return gfx::StencilOp::Invert;
        case 0x8507: return gfx::StencilOp::IncrementWrap;
        case 0x8508: return gfx::StencilOp::DecrementWrap;
        default: unmodelled(fn, strf("stencil operation %#x", v));
    }
}

// D3D's render states this reads, in this build's numbering
// (D3D_g_RenderState's index: XDK 4034 has ten deferred states fewer than
// XDK 5659, and nineteen fewer before the complex ones; checked against the
// default values at 0x174608, the deferred states' dirty bits at 0x1B7798 and
// the complex states' setters at 0x17459C).
enum Rs : uint32_t {
    // The pixel shader's registers (0-56), as SetPixelShader copies them.
    kRsPsConstant0 = 10, kRsPsConstant1 = 18, kRsPsAlphaOutputs = 26, kRsPsRgbInputs = 34, kRsPsCompareMode = 42,
    kRsPsFinalC0 = 43, kRsPsFinalC1 = 44, kRsPsRgbOutputs = 45, kRsPsCombinerCount = 53, kRsPsDotMapping = 55, kRsPsInputTexture = 56,
    // The simple states (57-81).
    kRsZFunc = 57, kRsAlphaFunc = 58, kRsAlphaBlendEnable = 59, kRsAlphaTestEnable = 60, kRsAlphaRef = 61, kRsSrcBlend = 62,
    kRsDestBlend = 63, kRsZWriteEnable = 64, kRsColorWriteEnable = 67, kRsStencilZFail = 68, kRsStencilPass = 69, kRsStencilFunc = 70,
    kRsStencilRef = 71, kRsStencilMask = 72, kRsStencilWriteMask = 73, kRsBlendOp = 74, kRsBlendColor = 75,
    // The deferred states (82-116).
    kRsFogEnable = 82, kRsFogTableMode = 83, kRsFogStart = 84, kRsFogEnd = 85, kRsFogDensity = 86, kRsRangeFogEnable = 87,
    kRsLighting = 92, kRsSpecularEnable = 93, kRsLocalViewer = 94, kRsColorVertex = 95, kRsBackSpecularMaterialSource = 96,
    kRsBackDiffuseMaterialSource = 97, kRsBackAmbientMaterialSource = 98, kRsBackEmissiveMaterialSource = 99,
    kRsSpecularMaterialSource = 100, kRsDiffuseMaterialSource = 101, kRsAmbientMaterialSource = 102, kRsEmissiveMaterialSource = 103,
    kRsBackAmbient = 104, kRsAmbient = 105,
    // The point states (D3DRS_POINTSIZE on): size, minimum, sprites,
    // scaling, the attenuation's A, B and C, maximum.
    kRsPointSize = 106, kRsPointSizeMin = 107, kRsPointSpriteEnable = 108, kRsPointScaleEnable = 109, kRsPointScaleA = 110,
    kRsPointScaleB = 111, kRsPointScaleC = 112, kRsPointSizeMax = 113,
    // The complex states (117-145), each kept by its setter.
    kRsPsTextureModes = 117, kRsVertexBlend = 118, kRsFogColor = 119, kRsTwoSidedLighting = 122, kRsNormalizeNormals = 123,
    kRsZEnable = 124, kRsStencilEnable = 125, kRsStencilFail = 126, kRsFrontFace = 127, kRsCullMode = 128, kRsTextureFactor = 129,
    kRsZBias = 130, kRsMultiSampleMode = 135, kRsMultiSampleTargetMode = 136, kRsLineWidth = 138,
    // Read only to say so when they aren't at their defaults (the draw's notices).
    kRsFillMode = 120, kRsBackFillMode = 121, kRsLogicOp = 131,
};
constexpr uint32_t kRsCount = kRsLineWidth + 1;

uint32_t newer_render_state_index(uint32_t state) {
    // The newer XDK divides the simple, deferred and complex states at
    // 92 and 136. In the original layout those boundaries are 82 and 117.
    // The shared simple registers keep their indices and encodings.
    if (state >= kRsPsTextureModes) return state + 19;
    if (state >= kRsFogEnable) return state + 10;
    return state;
}

// The alpha kit's has no swap filter (116) and no multisample render-target
// mode (136), so what follows each is one lower.
uint32_t early_render_state_index(uint32_t state) {
    return state > 136 ? state - 2 : state > 116 ? state - 1 : state;
}

uint32_t rs_slot(uint32_t state) {
    if (early_device()) state = early_render_state_index(state);
    if (g_d3d_addresses->newer_device) state = newer_render_state_index(state);
    return g_d3d_addresses->render_states + 4 * state;
}

using RenderStates = uint32_t[kRsCount];

// The render states as a draw reads them: where the game keeps them, or
// (another device's order) put in ours in `states`.
const RenderStates& read_render_states(const rt::Context& c, RenderStates& states) {
    if (early_device()) {
        rt::check(mem(c), g_d3d_addresses->render_states, sizeof states, 0);
        for (uint32_t state = 0; state < kRsCount; ++state) states[state] = ld(c, rs_slot(state));
        states[116] = 0, states[136] = 0;
        return states;
    }
    if (!g_d3d_addresses->newer_device) {
        rt::check(mem(c), g_d3d_addresses->render_states, sizeof states, 0);
        return *reinterpret_cast<const RenderStates*>(c.mem + g_d3d_addresses->render_states);  // (words, as all of D3D's are)
    }
    const auto copy = [&](uint32_t first, uint32_t end) {
        std::memcpy(states + first, mem(c).base + rs_slot(first), (end - first) * sizeof(uint32_t));
    };
    copy(0, kRsFogEnable);
    copy(kRsFogEnable, kRsPsTextureModes);
    copy(kRsPsTextureModes, kRsCount);
    return states;
}

// A texture stage's texture, decoded and uploaded once (and again when its
// texels change; they're compared once a frame).
struct TextureHeader {
    uint32_t data, format, size;
};

// Kept out of the function that calls it, whose common way is then short:
// the compiler saved a dozen registers at every draw for a path few take.
#if defined(_MSC_VER)
#define QILIN_APART __declspec(noinline)
#else
#define QILIN_APART [[gnu::noinline]]
#endif

const Device::CachedTexture* target_texture(rt::Context& c, Device& d, const TextureHeader& tex);
const Device::CachedTexture* depth_texture(rt::Context& c, Device& d, const TextureHeader& tex);

// A texture header can point at the default back buffer's storage. Draws into
// that storage need a snapshot. Offscreen draws can sample the image directly.
const Device::CachedTexture* back_buffer_texture(rt::Context& c, Device& d, const TextureHeader& tex, uint32_t offscreen) {
    const auto& [data, format, size] = tex;
    if (((format >> 8) & 0xFF) != kFmtLinA8R8G8B8 || d.frame_buffers.empty() || ((format >> 16) & 0xF) > 1 ||
        ((format >> 4) & 0xF) != 2 || (format & 4u)) return nullptr;
    const bool raw_samples = supplied_sample_back(d);
    if (!raw_samples && (d.samples_x != 1 || d.samples_y != 1)) return nullptr;
    const uint32_t back = d.renderer->back_index();
    const uint32_t surface = d.frame_buffers[back];
    if (!data || data != ld(c, surface + 4)) return nullptr;
    if (((ld(c, surface + 12) >> 8) & 0xFF) != kFmtLinA8R8G8B8) return nullptr;
    const uint32_t samples = raw_samples ? d.samples_x : 1;
    const uint32_t width = d.width * samples;
    if (!size || size != ld(c, surface + 16) || surface_size(format, size) != std::pair{width, d.height}) return nullptr;

    if (offscreen && !d.renderer->config().packed_2x_back_buffer) {
        const uint32_t dst = ld(c, offscreen + 4);
        const auto target = d.targets.find(dst);
        if (target != d.targets.end()) {
            const auto& rt = target->second;
            const uint64_t dst_pitch = rt.pitch ? rt.pitch : uint64_t(rt.texture.width) * 4;
            const uint64_t dst_end = uint64_t(dst) + dst_pitch * rt.texture.height;
            const uint64_t back_end = uint64_t(data) + uint64_t((size >> 24) + 1) * 64 * d.height;
            if (dst && (dst_end <= data || back_end <= dst)) {
                auto& view = d.back_buffer_view;
                view.id = gfx::DrawCmd::kBackBufferTexture;
                view.linear = true;
                view.width = width;
                view.height = d.height;
                return &view;
            }
        }
    }
    Device::CachedTexture& snapshot = d.back_buffer_snapshot;
    if (!snapshot.id) {
        snapshot.id = d.renderer->create_render_target(width, d.height);
        snapshot.linear = true;
        snapshot.width = width;
        snapshot.height = d.height;
    }
    if (!d.back_buffer_snapshot_valid) {
        const gfx::Renderer::CopyRegion whole{0, 0, width, d.height, 0, 0};
        d.renderer->copy_frame_to_target(back, snapshot.id, std::span(&whole, 1), samples);
        d.back_buffer_snapshot_valid = true;
        if (trace_draws(d)) trace_line(strf("snapshot %u back=%08X %ux%u\n", d.swaps, data, width, d.height));
    }
    return &snapshot;
}

// Replacements given to the GPU between two Swaps, in bytes: past it the rest
// wait a frame, the game's own textures drawn meanwhile. A scene entered
// again has all of its replacements ready at once, and hundreds of megabytes
// copied within its first frame held that frame up.
constexpr size_t kPackBytesPerSwap = size_t{64} << 20;

// A palettized (P8) texture reads the stage's palette, which the device
// keeps at +0xC08 (SetPalette, lifted): 256
// A8R8G8B8 entries at most (D3DPalette's size code: 256 >> code), part of
// what the cached texture is made from.
Device::KeptTexture& kept_texture(Device& d, const TextureHeader& tex) {
    return d.kept_textures[KeyHash{}(uint64_t(tex.data) << 32 ^ uint64_t(tex.format) * 0x9E3779B1u ^ tex.size) & 255];
}
// The texture bound at the last draw with this header, while nothing can have
// made it another: none of its pages written since it was last found the same, no
// surface drawn into at its address, no texture pack at work on it. Most
// draws' answer; the rest is worked out by stage_texture.
const Device::CachedTexture* stage_texture_kept(Device& d, const TextureHeader& tex) {
    const Device::KeptTexture& k = kept_texture(d, tex);
    if (!k.texture || k.data != tex.data || k.format != tex.format || k.size != tex.size) return nullptr;
    Device::CachedTexture& e = *k.texture;
    if (!e.id || !e.seen || e.pack_generation != d.packs.generation() || !e.pack_waiting.empty() || d.targets.contains(tex.data) ||
        d.depth_targets.contains(tex.data) || texture_since(d, tex.data, k.bytes, e.seen) != Since::Same)
        return nullptr;
    e.seen = d.track.gen;  // (as it was then, it is now: no page to look at next time)
    e.used = d.swaps;
    return &e;
}

QILIN_APART const Device::CachedTexture* stage_texture(rt::Context& c, Device& d, const char* fn, const TextureHeader& tex, uint32_t stage, uint32_t offscreen) {
    if (const Device::CachedTexture* t = back_buffer_texture(c, d, tex, offscreen)) return t;
    if (const Device::CachedTexture* t = target_texture(c, d, tex)) return t;
    if (const Device::CachedTexture* t = depth_texture(c, d, tex)) return t;
    const auto& [data, format, size] = tex;
    // The layout is fully described by these two words. Consecutive draws
    // often share it even when they switch to a different texture.
    Device::StageTextureShape& layout = d.texture_shapes[stage];
    if (!layout.shape.width || layout.format != format || layout.size != size) {
        std::string why;
        if (!gfx::texture_shape(format, size, &layout.shape, &why)) unmodelled(fn, why);
        layout.format = format;
        layout.size = size;
    }
    const gfx::TextureShape& shape = layout.shape;
    if (size_t(data) + shape.bytes > c.mem_size) unmodelled(fn, strf("a texture past the end of memory (%08X)", data));
    const uint8_t* palette = nullptr;
    uint64_t palette_hash = 0;
    if (shape.palettized) {
        const uint32_t pal = ld(c, device_storage() + draw_fields().palettes + 4 * stage);
        if (!pal) unmodelled(fn, strf("a palettized texture on stage %u with no palette", stage));
        const uint32_t entries = 256u >> ((ld(c, pal) >> 30) & 3), pdata = ld(c, pal + 4);
        const size_t bytes = size_t(entries) * 4;
        if (uint64_t(pdata) + bytes > c.mem_size) unmodelled(fn, "a palette outside guest memory");
        auto& cached = d.stage_palettes[stage];
        if (cached.entries != entries || std::memcmp(cached.bytes.data(), c.mem + pdata, bytes) != 0) {
            std::memcpy(cached.bytes.data(), c.mem + pdata, bytes);
            std::memset(cached.bytes.data() + bytes, 0, cached.bytes.size() - bytes);
            cached.entries = entries;
            cached.hash = hash_bytes(cached.bytes.data(), cached.bytes.size()) | 1;
        }
        palette = cached.bytes.data();
        palette_hash = cached.hash;
    }
    const uint64_t key = (uint64_t(data) << 32 ^ uint64_t(format) * 0x9E3779B1u ^ size) + palette_hash * 31;
    Device::CachedTexture& e = d.textures_front.get(d.textures, key);
    e.used = d.swaps, e.data = data;
    // Kept for stage_texture_kept: not one with a palette (compared at every
    // draw), nor one that may be the back buffer or the depth buffer read as a
    // texture; nor while the tracking is checked, every draw's then compared.
    const bool keeps = !shape.palettized && (format >> 8 & 0xFF) != kFmtLinA8R8G8B8 && g_d3d_addresses != &kScarfaceD3d && !d.supplied_frames && !check_tracking();
    const auto settled = [&] {
        if (keeps) kept_texture(d, tex) = {data, format, size, uint32_t(shape.bytes), &e};
        return &e;
    };
    const uint8_t* texels = c.mem + data;
    const Since since = texture_since(d, data, shape.bytes, e.id ? e.seen : 0);
    const bool pack_room = d.pack_bytes < kPackBytesPerSwap;
    // Texture packs: decoded again when the packs have changed since it was
    // last (or it is a replacement and they're off now), or its replacement
    // has been read since and there's room for it this frame (texture_packs.hpp).
    const bool packs_again = e.id && ((e.pack_generation != d.packs.generation() && (d.packs.active() || e.pack_replaced)) ||
                                      (!e.pack_waiting.empty() && pack_room && d.packs.ready(e.pack_waiting)));
    const bool checked_this_frame = e.id && e.checked_swap == d.swaps && e.checked_epoch == d.memory_epoch;
    if (!packs_again && (since == Since::Same || (since == Since::EachFrame && checked_this_frame))) {
        if (since == Since::Same && check_tracking() && std::memcmp(e.texels.data(), texels, shape.bytes) != 0)
            tracking_missed(d, "a texture", data);
        if (since == Since::Same) e.seen = d.track.gen;  // (as it was then, it is now: no page to look at next time)
        return settled();
    }
    const bool same = !packs_again && e.id && e.texels.size() == shape.bytes && std::memcmp(e.texels.data(), texels, shape.bytes) == 0;
    if (!same) {
        // DXT blocks go to the GPU as they are where it samples BC1-3 (a
        // quarter or an eighth of the memory, and no decoding here).
        gfx::TextureData t = shape.compressed && shape.depth == 1 && d.renderer->takes_blocks()
                                 ? gfx::texture_blocks(shape, texels)
                                 : gfx::decode_texture(shape, texels, shape.palettized ? palette : nullptr);
        // Texture packs: a 2D texture the hardware addresses by normalised
        // coordinates (not a cube, volume or linear one), by the hash of its
        // texels, header words and palette: drawn as its replacement once
        // that is ready, else dumped (once) if dumping is on.
        e.pack_generation = d.packs.generation(), e.pack_waiting.clear(), e.pack_replaced = false, e.level_shift = 0;
        if (e.id && !packs_again) e.pack_churn = d.swaps - e.pack_changed <= 30 ? e.pack_churn + 1 : 0, e.pack_changed = d.swaps;
        if (d.packs.active() && t.faces == 1 && t.depth == 1 && !t.linear) {
            const std::string name =
                pack_name(t.width, t.height, pack_key(pack_bytes_hash(texels, shape.bytes), format, size,
                                                     palette ? pack_bytes_hash(palette, d.stage_palettes[stage].bytes.size()) : 0));
            if (d.packs.has(name)) {
                // (No room this frame: asked for all the same, so it's read meanwhile.)
                if (const PackImage* p = pack_room || !d.packs.ready(name) ? d.packs.replacement(name, t.levels > 1) : nullptr) {
                    // (Every level, one after the other, as TextureData lays them out.)
                    if (t.levels > 1 && p->levels > 1)
                        e.level_shift = int32_t(std::bit_width(std::max(p->width, p->height))) - int32_t(std::bit_width(std::max(t.width, t.height)));
                    t = gfx::TextureData{};
                    t.width = p->width, t.height = p->height, t.levels = p->levels;
                    t.rgba.resize(p->pixels.size() * 4);
                    std::memcpy(t.rgba.data(), p->pixels.data(), t.rgba.size());
                    e.pack_replaced = true;
                    d.pack_bytes += t.rgba.size();
                } else {
                    e.pack_waiting = name;
                }
            } else if (e.pack_churn < 3 && d.packs.want_dump(name)) {
                const gfx::TextureData im = t.blocks == gfx::Blocks::None ? gfx::TextureData{} : gfx::decode_texture(shape, texels);
                const std::vector<uint8_t>& rgba = t.blocks == gfx::Blocks::None ? t.rgba : im.rgba;
                std::vector<uint32_t> first(size_t(t.width) * t.height);
                std::memcpy(first.data(), rgba.data(), first.size() * 4);
                d.packs.dump(name, t.width, t.height, std::move(first));
            }
        }
        // Changed texels (a video frame, say) go into the image it has.
        if (!e.id || !d.renderer->update_texture(e.id, t)) {
            if (e.id) d.renderer->destroy_texture(e.id);
            e.id = d.renderer->create_texture(t);
        }
        // QILIN_DUMP_TEXTURES=<folder>: each texture's first face and level as
        // it's uploaded, decoded here, as <texel address>_<format>.pam.
        if (static const std::string dir = qilin::environment_utf8("QILIN_DUMP_TEXTURES"); !dir.empty() && e.texels.empty()) {
            const gfx::TextureData im = gfx::decode_texture(shape, texels, shape.palettized ? palette : nullptr);
            if (FILE* f = qilin::open_file(qilin::native_path(dir) / strf("%08X_%02X.pam", data, shape.color_format), "wb")) {
                std::fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", im.width, im.height);
                std::fwrite(im.rgba.data(), 1, size_t(im.width) * im.height * 4, f);
                std::fclose(f);
            }
        }
        e.texels.assign(texels, texels + shape.bytes);
        e.hud_alpha_known = false;
        e.dims = t.dims(), e.linear = t.linear, e.width = t.width, e.height = t.height, e.depth = t.depth;
    }
    e.checked_swap = d.swaps, e.checked_epoch = d.memory_epoch;
    e.seen = seen_now(d, since);
    return settled();
}

// Textures not drawn lately leave the GPU, and their copies of the texels
// the host's memory (they were kept for the whole session: every level's
// textures, and every step of an animated palette): after 10 seconds at 60
// frames a second those whose memory was freed or written since they were
// drawn, which are mostly gone for good, after two minutes any. One drawn
// again is decoded again.
constexpr uint32_t kStaleTextureSwaps = 600, kIdleTextureSwaps = 7200;
// The system is short of memory: the pictures kept only to be at hand go, and
// the textures nothing has drawn for a second (they are decoded again when
// something does). On a phone the game was ended instead.
void give_memory_back(Device& d) {
    d.packs.low_memory();
    const uint32_t recent = swaps_for(d, 60);
    const size_t gone = std::erase_if(d.textures, [&](const auto& entry) {
        const Device::CachedTexture& t = entry.second;
        if (d.swaps - t.used <= recent) return false;
        if (t.id) d.renderer->destroy_texture(t.id);
        return true;
    });
    if (gone) d.textures_front.clear(), d.kept_textures.fill({});
    qilin::log_out("qilin_run: the system is short of memory: %zu textures let go\n", gone);
}
void sweep_textures(Device& d) {
    const size_t erased = std::erase_if(d.textures, [&](const auto& entry) {
        const Device::CachedTexture& t = entry.second;
        const uint32_t idle = d.swaps - t.used;
        if (idle <= swaps_for(d, kStaleTextureSwaps)) return false;
        if (idle <= swaps_for(d, kIdleTextureSwaps) && (!d.track.exact || texture_since(d, t.data, t.texels.size(), t.seen) == Since::Same)) return false;
        if (t.id) d.renderer->destroy_texture(t.id);
        return true;
    });
    if (erased) d.textures_front.clear(), d.kept_textures.fill({});
}

const gfx::SamplerDesc& stage_sampler(const rt::Context& c, Device& d, const char* fn, uint32_t stage, bool linear, uint32_t levels,
                                      int32_t shift = 0) {
    auto& cache = d.stage_samplers[stage];
    const uint32_t base = ts_slot(stage, 0);  // (the nine sampler states follow one another in either kit)
    std::array<uint32_t, 9> states;
    rt::check(mem(c), base, sizeof states, 0);
    std::memcpy(states.data(), c.mem + base, sizeof states);
    const uint32_t border = ld(c, ts_slot(stage, 29));
    if (cache.valid && cache.states == states && cache.border == border && cache.levels == levels && cache.linear == linear && cache.shift == shift)
        return cache.descriptor;
    auto address = [&](uint32_t v) {
        switch (v) {
            case 1: return gfx::Address::Wrap;
            case 2: return gfx::Address::Mirror;
            case 3: case 5: return gfx::Address::Clamp;
            case 4: return gfx::Address::Border;
            default: unmodelled(fn, strf("texture address mode %u", v));
        }
    };
    auto filter = [](uint32_t v) { return v >= 2 ? gfx::Filter::Linear : gfx::Filter::Nearest; };
    gfx::SamplerDesc s;
    s.u = address(states[0]), s.v = address(states[1]), s.w = address(states[2]);
    if (linear) s.u = s.v = s.w = gfx::Address::Clamp;  // the hardware only clamps linear textures
    s.mag = filter(states[3]), s.min = filter(states[4]);
    s.mipmaps = states[5] != 0 && levels > 1;
    s.mip = filter(states[5]);
    // A texture pack's larger replacement goes down to the size the game's
    // own texture ends at: a 256x256 texture of three levels ends at 64x64,
    // and its 2048x2048 replacement ended at 512 (the game's three levels of
    // it), shimmering in the distance where the original was smooth.
    s.max_level = uint32_t(std::clamp(int32_t(levels ? levels - 1 : 0) + shift, 0, 15));
    // D3DTSS_MAXMIPLEVEL: the most detailed level sampled. On a larger
    // replacement the game's level 1 (half its size) is `shift` levels further
    // down the replacement's chain; level 0 stays the replacement's sharpest.
    const uint32_t most_detailed = states[7] && shift > 0 ? uint32_t(std::min<int64_t>(int64_t(states[7]) + shift, 15)) : states[7];
    s.min_level = s.mipmaps ? std::min(most_detailed, s.max_level) : 0;
    s.lod_bias = std::bit_cast<float>(states[6]);
    // D3DTEXF_ANISOTROPIC minification with its D3DTSS_MAXANISOTROPY: the
    // game's own, the least the renderer uses (the setting raises it). It was
    // dropped, so a texture the game filters anisotropically was blurred at
    // a glance with the setting at its default, as the console doesn't.
    s.anisotropy = states[4] == 3 ? std::clamp<uint32_t>(states[8], 1, 16) : 1;
    s.border = border;
    cache = {states, border, levels, linear, true, s, shift};
    return cache.descriptor;
}

// The derived state the original computes for the GPU, at draw time: the
// viewport's screen-space scale and offset (0x15AAC0, which the vertex
// program reads as c-38 and c-37), from the viewport, the multisample
// scale, the screen-space offset (less half a pixel with the device's
// flag 0x8000) and the depth scale.
float half_pixel_offset(const rt::Context& c, uint32_t dev) {
    if (early_device() || !(ld(c, dev + kDevFlags) & 0x8000)) return 0.0f;
    // The newer XDK also tests its raw pixel-centering state at slot 0x98.
    if (g_d3d_addresses->newer_device && !ld(c, g_d3d_addresses->render_states + 4 * 0x98)) return 0.0f;
    return 0.5f;
}

// The viewport as drawn: {x, y, width, height}, Hit & Run's 3D view filled to
// the frame (hud::filled_view).
std::array<uint32_t, 4> drawn_viewport(rt::Context& c, uint32_t dev) {
    const uint32_t vp = dev + boot_fields().viewport;
    const std::array<uint32_t, 4> v = {ld(c, vp), ld(c, vp + 4), ld(c, vp + 8), ld(c, vp + 12)};
    return is_hit_and_run_d3d() && g_device ? hud::filled_view(v, g_device->width, g_device->height) : v;
}

// The scale of the positions (the multisample one's part apart: multisample_scale.hpp).
std::array<float, 2> sample_scale(const rt::Context& c, uint32_t dev) {
    const std::array<float, 2> scale = {std::bit_cast<float>(ld(c, dev + draw_fields().sample_scale)),
                                        std::bit_cast<float>(ld(c, dev + draw_fields().sample_scale + 4))};
    if (g_d3d_addresses != &kScarfaceD3d) return scale;
    const bool back_buffer = ld(c, dev + scarface::kD3dRenderTargetOffset) == ld(c, dev + scarface::kD3dFrameBuffersOffset);
    return multisample::surface_scale(scale[0], scale[1], ld(c, dev + kDevFlags),
                                      ld(c, rs_slot(back_buffer ? kRsMultiSampleMode : kRsMultiSampleTargetMode)));
}

void viewport_constants(rt::Context& c, float scale[4], float offset[4]) {
    const uint32_t dev = device_storage();
    const auto view = drawn_viewport(c, dev);
    auto f = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    const auto [sx, sy] = sample_scale(c, dev);
    const float zscale = f(dev + draw_fields().z_scale);
    float ox = float(view[0]) * sx + screen_offset(c, 0);
    float oy = float(view[1]) * sy + screen_offset(c, 1);
    if (const float half = half_pixel_offset(c, dev)) ox -= half, oy -= half;
    // D3D's 17/32 is the half pixel and half a step of the GPU's 1/16-pixel
    // positions, which it truncates to: 0 lands on the first pixel's centre
    // and covers it. Untruncated, a picture from 0 left the first column and
    // row bare (Hit & Run's films, its copies of the scene). (3/64: a little
    // within the pixel's centre, for the rounding on the way to clip space.)
    else if (is_hit_and_run_d3d()) ox -= 3.0f / 64, oy -= 3.0f / 64;
    const float hw = float(view[2]) * sx * 0.5f, hh = float(view[3]) * sy * -0.5f;
    const float minz = f(dev + boot_fields().viewport + 16), maxz = f(dev + boot_fields().viewport + 20);
    scale[0] = hw, scale[1] = hh, scale[2] = (maxz - minz) * zscale, scale[3] = 0;
    offset[0] = hw + ox, offset[1] = -hh + oy, offset[2] = minz * zscale, offset[3] = 0;
}

// ---------------------------------------------------------------- render targets
uint64_t hash_bytes(const uint8_t* p, size_t n, uint64_t h);

// ---------------------------------------------------------------- CPU frames
// The Xbox's frame buffers are memory like any surface's: a title can lock
// one and read or write its pixels. Here the pixels are the renderer's
// images, so a lock (D3D_BlockOnResource) copies the image into guest
// memory, as the CPU would find it, and keeps a hash of it. Before the next
// draw or clear, at Swap, and while the title waits without drawing (the
// idle hook, at most every 16 ms), guest memory that changed is copied back
// into the image, and a changed front buffer is shown again. A frame buffer
// is watched until the Swap after its lock.
struct FrameMemory {
    uint32_t data, width, height, pitch, pixel_bytes;
    bool linear;

    uint32_t pixel(uint32_t x, uint32_t y) const {
        return data + (linear ? y * pitch + x * pixel_bytes : gfx::swizzle_offset(x, y, 0, width, height, 1) * pixel_bytes);
    }
};

FrameMemory frame_memory(const rt::Context& c, const Device& d, uint32_t index) {
    const uint32_t surf = d.frame_buffers[index], format = (ld(c, surf + 12) >> 8) & 0xFF;
    const uint32_t size = ld(c, surf + 16);
    const bool rgb565 = is_rgb565(format);
    const bool linear = d.supplied_frames ? size != 0 : format != kFmtR5G6B5;
    const auto [width, height] = d.supplied_frames ? surface_size(c, surf) : std::pair{d.width, d.height};
    const uint32_t pitch = linear ? ((size >> 24) + 1) * 64 : width * (rgb565 ? 2 : 4);
    const uint32_t data = ld(c, surf + 4), bytes = rgb565 ? 2u : 4u;
    // Checked as the other surface paths check theirs: rows past the end of
    // guest memory stop, named, instead of the CPU copies (hash, read, write
    // back) reaching host memory past it.
    const uint64_t extent = linear ? std::max(uint64_t(pitch) * height, uint64_t(pitch) * (height ? height - 1 : 0) + uint64_t(width) * bytes)
                                   : uint64_t(std::bit_ceil(width)) * std::bit_ceil(height) * bytes;
    if (uint64_t(data) + extent > c.mem_size)
        unmodelled("the frame buffer", strf("%ux%u at %08X, pitch %u, outside guest memory", width, height, data, pitch));
    return {data, width, height, pitch, bytes, linear};
}

FrameMemory supplied_depth_memory(const rt::Context& c, const Device& d) {
    const uint32_t fmt = (ld(c, d.depth + 12) >> 8) & 0xFF, size = ld(c, d.depth + 16);
    const bool short_depth = fmt == kFmtD16 || fmt == kFmtLinD16;
    const auto [width, height] = surface_size(c, d.depth);
    const uint32_t pitch = size ? ((size >> 24) + 1) * 64 : width * (short_depth ? 2 : 4);
    return {ld(c, d.depth + 4), width, height, pitch, short_depth ? 2u : 4u, size != 0};
}

bool cpu_supplied_depth_to_guest(rt::Context& c, Device& d) {
    if (!d.depth) return false;
    const FrameMemory frame = supplied_depth_memory(c, d);
    const uint32_t staging = d.renderer->create_render_target(frame.width, frame.height);
    if (!d.renderer->pack_depth(gfx::Renderer::kDeviceDepth, staging)) {
        d.renderer->destroy_texture(staging);
        return false;
    }
    const gfx::Image packed = d.renderer->read_render_target(staging);
    d.renderer->destroy_texture(staging);
    if (packed.width != frame.width || packed.height != frame.height) return false;  // no memory to read it back
    for (uint32_t y = 0; y < frame.height; ++y)
        for (uint32_t x = 0; x < frame.width; ++x) {
            const uint8_t* p = &packed.rgba[(size_t(y) * frame.width + x) * 4];
            const uint32_t depth = uint32_t(p[3]) << 16 | uint32_t(p[0]) << 8 | p[1];
            const uint32_t at = frame.pixel(x, y);
            if (frame.pixel_bytes == 2) rt::st16(mem(c), at, uint16_t((uint64_t(depth) * 65535 + 0x7FFFFF) / 0xFFFFFF), 0);
            else st(c, at, depth << 8 | p[2]);
        }
    d.supplied_depth_hash = hash_bytes(c.mem + frame.data, size_t(frame.pitch) * frame.height);
    return true;
}

void flush_supplied_depth(rt::Context& c, Device& d) {
    if (!d.supplied_depth_hash) return;
    const FrameMemory frame = supplied_depth_memory(c, d);
    const uint64_t hash = hash_bytes(c.mem + frame.data, size_t(frame.pitch) * frame.height);
    if (hash == *d.supplied_depth_hash) return;
    gfx::Image packed{frame.width, frame.height, std::vector<uint8_t>(size_t(frame.width) * frame.height * 4)};
    for (uint32_t y = 0; y < frame.height; ++y)
        for (uint32_t x = 0; x < frame.width; ++x) {
            const uint32_t at = frame.pixel(x, y);
            uint32_t word;
            if (frame.pixel_bytes == 2) {
                const uint32_t z = rt::ld16(mem(c), at, 0);
                word = (z << 8 | z >> 8) << 8;
            } else word = ld(c, at);
            uint8_t* p = &packed.rgba[(size_t(y) * frame.width + x) * 4];
            p[0] = uint8_t(word >> 16), p[1] = uint8_t(word >> 8), p[2] = uint8_t(word), p[3] = uint8_t(word >> 24);
        }
    const uint32_t staging = d.renderer->create_render_target(frame.width, frame.height);
    d.renderer->write_render_target(staging, packed);
    const bool copied = d.renderer->unpack_depth(staging, gfx::Renderer::kDeviceDepth);
    d.renderer->destroy_texture(staging);
    if (copied) d.supplied_depth_hash = hash;
}

uint64_t cpu_frame_hash(const rt::Context& c, const Device& d, uint32_t index) {
    const FrameMemory frame = frame_memory(c, d, index);
    return hash_bytes(c.mem + frame.data, size_t(frame.pitch) * frame.height);
}
void cpu_frame_to_guest(rt::Context& c, Device& d, uint32_t index) {
    const bool raw = supplied_sample_back(d) && index == d.renderer->back_index();
    const gfx::Image im = raw ? d.renderer->read_back_buffer_samples() : d.renderer->read_frame_buffer(index);
    const FrameMemory frame = frame_memory(c, d, index);
    // Within the frame's memory: the picture read back is no larger.
    for (uint32_t y = 0; y < std::min(im.height, frame.height); ++y)
        for (uint32_t x = 0; x < std::min(im.width, frame.width); ++x) {
            const uint8_t* p = &im.rgba[(size_t(y) * im.width + x) * 4];
            const uint32_t at = frame.pixel(x, y);
            if (frame.pixel_bytes == 2) {
                const uint16_t pixel = uint16_t((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | (p[2] >> 3));
                rt::st16(mem(c), at, pixel, 0);
            } else {
                uint8_t* q = c.mem + at;
                q[0] = p[2], q[1] = p[1], q[2] = p[0], q[3] = p[3];  // B, G, R, A in memory
            }
        }
    // A texture over the frame's memory sees the write (GBTGhoulies' 7a0fc4d).
    track_write(d, frame.data, uint64_t(frame.pitch) * frame.height, false, false);
    const uint64_t h = cpu_frame_hash(c, d, index);
    for (auto& f : d.cpu_frames)
        if (f.index == index) return void(f.hash = h);
    d.cpu_frames.push_back({index, h});
}

gfx::Image read_guest_frame(const rt::Context& c, const FrameMemory& frame) {
    gfx::Image im{frame.width, frame.height, std::vector<uint8_t>(size_t(frame.width) * frame.height * 4)};
    for (uint32_t y = 0; y < frame.height; ++y)
        for (uint32_t x = 0; x < frame.width; ++x) {
            uint8_t* p = &im.rgba[(size_t(y) * frame.width + x) * 4];
            const uint32_t at = frame.pixel(x, y);
            if (frame.pixel_bytes == 2) {
                const uint32_t pixel = rgb565_to_argb(rt::ld16(mem(c), at, 0));
                p[0] = uint8_t(pixel >> 16), p[1] = uint8_t(pixel >> 8), p[2] = uint8_t(pixel), p[3] = uint8_t(pixel >> 24);
            } else {
                const uint8_t* q = c.mem + at;
                p[0] = q[2], p[1] = q[1], p[2] = q[0], p[3] = q[3];
            }
        }
    return im;
}

void write_cpu_frame(Device& d, uint32_t index, const gfx::Image& pixels) {
    if (supplied_sample_back(d) && index == d.renderer->back_index()) d.renderer->write_back_buffer_samples(0, 0, pixels);
    else d.renderer->write_frame_buffer(index, pixels);
}

void upload_supplied_frames(rt::Context& c, Device& d) {
    for (uint32_t i = 0; i < d.frame_buffers.size(); ++i) {
        const FrameMemory frame = frame_memory(c, d, i);
        hand_back_target(c, d, frame.data);
        write_cpu_frame(d, i, read_guest_frame(c, frame));
    }
}

void return_supplied_frames(rt::Context& c, Device& d) {
    flush_cpu_frames(c, d);
    for (uint32_t i = 0; i < d.frame_buffers.size(); ++i) cpu_frame_to_guest(c, d, i);
    cpu_supplied_depth_to_guest(c, d);
    d.supplied_depth_hash.reset();
}

void flush_cpu_frames(rt::Context& c, Device& d) {
    flush_supplied_depth(c, d);
    for (auto& f : d.cpu_frames) {
        const uint64_t h = cpu_frame_hash(c, d, f.index);
        if (h == f.hash) continue;
        f.hash = h;
        write_cpu_frame(d, f.index, read_guest_frame(c, frame_memory(c, d, f.index)));
        if (f.index == d.renderer->back_index()) d.back_buffer_snapshot_valid = false;
        if (f.index == d.renderer->front_index()) d.renderer->show_front();
    }
}

// Points the renderer at the device's render target before a draw or clear,
// and returns its size: the back buffer, or a texture's surface (made a
// render target the first time). Drawing into the front buffer and other
// formats stop the runtime.
// A 32-bit texture's texels (A8R8G8B8 or X8R8G8B8, swizzled or linear)
// as an image, and back.
uint32_t texel_offset(uint32_t x, uint32_t y, uint32_t w, uint32_t h, bool linear, uint32_t pitch) {
    return linear ? y * pitch + x * 4 : gfx::swizzle_offset(x, y, 0, w, h, 1) * 4;
}
gfx::Image guest_image(const rt::Context& c, uint32_t data, uint32_t w, uint32_t h, bool linear, uint32_t pitch) {
    if (!SurfaceMemory{w, h, pitch, linear}.fits(data, c.mem_size))
        unmodelled("D3D surface upload", "a surface layout outside guest memory");
    gfx::Image im;
    im.width = w, im.height = h;
    im.rgba.resize(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* p = c.mem + data + texel_offset(x, y, w, h, linear, pitch);
            uint8_t* o = &im.rgba[(size_t(y) * w + x) * 4];
            o[0] = p[2], o[1] = p[1], o[2] = p[0], o[3] = p[3];
        }
    return im;
}
void image_to_guest(rt::Context& c, uint32_t data, bool linear, uint32_t pitch, const gfx::Image& im) {
    if (!SurfaceMemory{im.width, im.height, pitch, linear}.fits(data, c.mem_size))
        unmodelled("D3D surface readback", "a surface layout outside guest memory");
    for (uint32_t y = 0; y < im.height; ++y)
        for (uint32_t x = 0; x < im.width; ++x) {
            uint8_t* p = c.mem + data + texel_offset(x, y, im.width, im.height, linear, pitch);
            const uint8_t* i = &im.rgba[(size_t(y) * im.width + x) * 4];
            p[0] = i[2], p[1] = i[1], p[2] = i[0], p[3] = i[3];
        }
}

void read_target_to_guest(rt::Context& c, Device& d, uint32_t data, const Device::TargetTexture& t) {
    const gfx::Image pixels = d.renderer->read_render_target(t.texture.id);
    if (pixels.rgba.empty()) return;  // no memory to read it back: the game's copy stays as it was
    image_to_guest(c, data, t.texture.linear, t.pitch, pixels);
    // A cached sampling view may predate the render target. Record the
    // readback as a memory write without changing the resource's lock state.
    const SurfaceMemory layout{pixels.width, pixels.height, t.pitch, t.texture.linear};
    track_changed_pages(d.track, tracked_address(data), layout.bytes());
    ++d.memory_epoch;
}

// A texture the GPU drew into, handed back to guest memory so the CPU can use its texels.
void hand_back_target(rt::Context& c, Device& d, uint32_t data) {
    auto it = d.targets.find(data);
    if (it == d.targets.end()) return;
    const Device::TargetTexture& t = it->second;
    if (trace_draws(d)) trace_line(strf("handback %u rt=%08X\n", d.swaps, data));
    read_target_to_guest(c, d, data, t);
    d.renderer->destroy_texture(t.texture.id);
    d.targets.erase(it);
}

// The renderer's image for a texture's texels at `data` that the GPU draws
// or copies into (by the guest address of its texels), made the first
// time, and starting from (or taking again) what the guest's memory holds
// when the CPU has written it since: on the Xbox the GPU writes over the
// texture's memory.
uint64_t surface_hash(const rt::Context& c, uint32_t data, uint32_t w, uint32_t h, bool linear, uint32_t pitch) {
    const SurfaceMemory layout{w, h, pitch, linear};
    if (!layout.fits(data, c.mem_size)) unmodelled("D3D surface tracking", "a surface layout outside guest memory");
    uint64_t hash = 0x9E3779B97F4A7C15ull;
    layout.rows(c.mem + data, [&](const uint8_t* row, size_t bytes) { hash = hash_bytes(row, bytes, hash); });
    return hash;
}

uint64_t target_guest_hash(const rt::Context& c, uint32_t data, const Device::TargetTexture& t) {
    return surface_hash(c, data, t.texture.width, t.texture.height, t.texture.linear, t.pitch);
}

Device::TargetTexture& texture_target(rt::Context& c, Device& d, uint32_t data, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pitch) {
    Device::TargetTexture& t = d.targets[data];
    const bool linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    const bool recreate = !t.texture.id || t.texture.width != w || t.texture.height != h || t.format != fmt || (linear && t.pitch != pitch);
    if (recreate && t.texture.id) {
        // A new view of the same storage must start with the previous target's
        // bytes, unless the guest has already put new pixels there.
        if (!t.guest_current && target_guest_hash(c, data, t) == t.guest) read_target_to_guest(c, d, data, t);
        d.renderer->destroy_texture(t.texture.id);
    }
    // Compared again only after a write event over its memory (the tracking,
    // as for textures; GBTGhoulies' 259bbdd), not after every lock of
    // anything: a scene drawn into a full-size texture between the locks of
    // its moving meshes was hashed whole after each.
    const Since since = texture_since(d, data, SurfaceMemory{w, h, pitch, linear}.bytes(), recreate ? 0 : t.seen);
    const bool compare = recreate || surface_compared(d, since, t.checked_swap, t.checked_epoch);
    if (!compare && since == Since::Same && t.checked_swap != d.swaps && check_tracking() && surface_hash(c, data, w, h, linear, pitch) != t.guest)
        tracking_missed(d, "a drawn texture", data);
    const uint64_t guest = compare ? surface_hash(c, data, w, h, linear, pitch) : t.guest;
    if (recreate) {
        // Its memory was a depth surface: that's over (as apply_target, the other way round).
        if (auto old = d.depth_targets.find(data); old != d.depth_targets.end()) {
            if (trace_draws(d)) trace_line(strf("dropped %u depth=%08X now colour\n", d.swaps, data));
            d.renderer->destroy_texture(old->second.id);
            if (old->second.packed.id) d.renderer->destroy_texture(old->second.packed.id);
            d.depth_targets.erase(old);
        }
        t.texture = {};
        t.texture.id = d.renderer->create_render_target(w, h);
        t.texture.width = w, t.texture.height = h, t.texture.dims = 2;
        t.texture.linear = linear;
        t.format = fmt;
        t.pitch = pitch;
        t.guest = ~guest;  // so its image starts as the memory's texels (below)
    }
    // The texels the image starts from, or that the CPU wrote since the GPU
    // last drew: on the Xbox the GPU draws over the texture's memory.
    if (t.guest != guest) {
        if (trace_draws(d)) trace_line(strf("upload %u rt=%08X id=%u\n", d.swaps, data, t.texture.id));
        d.renderer->write_render_target(t.texture.id, guest_image(c, data, w, h, linear, pitch));
        t.guest_current = true;
    }
    t.guest = guest;
    if (compare) t.seen = seen_now(d, since);
    t.checked_swap = d.swaps, t.checked_epoch = d.memory_epoch;
    return t;
}

std::pair<uint32_t, uint32_t> apply_target(rt::Context& c, Device& d, const char* fn) {
    if (d.supplied_depth_hash || !d.cpu_frames.empty()) flush_cpu_frames(c, d);
    const BootFields& fields = boot_fields();
    const uint32_t dev = device_storage();
    const uint32_t target = ld(c, dev + fields.render_target), depth = ld(c, dev + fields.render_depth);
    const bool default_depth = depth == d.depth || (d.supplied_frames && same_surface_backing(c, depth, d.depth));
    if (d.device_depth.id && default_depth) ++d.device_depth.drawn;
    // The back buffer takes the depth surface asked for too (GBTGhoulies'
    // 0.49.0): none when the game set none, the device's own (whatever its
    // format), or another surface's, found below as for a texture.
    const int frame = frame_buffer_index(c, d, target);
    const bool back = frame == int(d.renderer->back_index());
    if (back && (!depth || default_depth)) {
        d.renderer->set_render_target(0, depth ? gfx::Renderer::kDeviceDepth : 0);
        return {d.width, d.height};
    }
    if (frame >= 0 && !back) unmodelled(fn, "drawing into the front buffer");
    const uint32_t format = ld(c, target + 12), fmt = (format >> 8) & 0xFF;
    if (!back && fmt != kFmtA8R8G8B8 && fmt != kFmtX8R8G8B8 && fmt != kFmtLinA8R8G8B8 && fmt != kFmtLinX8R8G8B8)
        unmodelled(fn, strf("rendering into a surface of format %#x", fmt));
    const auto [w, h] = back ? std::pair<uint32_t, uint32_t>{d.width, d.height} : surface_size(c, target);
    // The depth buffer with it, at least its size (as D3D requires): the
    // device's is the renderer's own; another D24S8 surface gets a depth
    // target of its own, made the first time, by the guest address of its
    // data. What a depth surface holds isn't in guest memory: a title that
    // reads or writes one with the CPU isn't modelled.
    uint32_t depth_id = 0;
    if (depth) {
        const auto [dw, dh] = surface_size(c, depth);
        const uint32_t dfmt = (ld(c, depth + 12) >> 8) & 0xFF;
        if (dw < w || dh < h || (dfmt != kFmtD24S8 && dfmt != kFmtLinD24S8))
            unmodelled(fn, strf("a depth buffer (%08X, %ux%u, format %#x) with %s as the render target (%ux%u)", depth, dw, dh, dfmt,
                                back ? "the back buffer" : "a texture", w, h));
        if (default_depth) {
            depth_id = gfx::Renderer::kDeviceDepth;
        } else {
            const uint32_t ddata = ld(c, depth + 4);
            Device::DepthTarget& dt = d.depth_targets[ddata];
            if (!dt.id || dt.width != dw || dt.height != dh) {
                if (dt.id) d.renderer->destroy_texture(dt.id);
                if (dt.packed.id) d.renderer->destroy_texture(dt.packed.id);
                dt = {};
                dt.id = d.renderer->create_depth_target(dw, dh), dt.width = dw, dt.height = dh;
                dt.checked_swap = ~0u;
            }
            const bool linear_depth = dfmt == kFmtLinD24S8;
            const uint32_t depth_pitch = ((ld(c, depth + 16) >> 24) + 1) * 64;
            if (dt.linear != linear_depth || dt.pitch != depth_pitch) dt.checked_swap = ~0u, dt.seen = 0;
            dt.linear = linear_depth;
            dt.pitch = depth_pitch;
            if (auto old = d.targets.find(ddata); old != d.targets.end()) {
                const Device::TargetTexture& source = old->second;
                // Scarface draws packed D24S8 words through a linear ARGB
                // surface header, then binds the same memory for depth.
                const uint32_t pitch = ((ld(c, depth + 16) >> 24) + 1) * 64;
                const bool scarface_alias = g_d3d_addresses == &kScarfaceD3d && dt.linear && source.format == kFmtLinA8R8G8B8 &&
                    source.texture.width == dw && source.texture.height == dh && source.pitch == pitch;
                if (scarface_alias) {
                    if (!d.renderer->unpack_depth(source.texture.id, dt.id))
                        unmodelled(fn, "importing a D24S8 surface from a linear ARGB alias");
                    if (trace_draws(d)) trace_line(strf("unpacked %u depth=%08X %ux%u\n", d.swaps, ddata, dw, dh));
                } else if (trace_draws(d)) {
                    trace_line(strf("dropped %u rt=%08X now depth\n", d.swaps, ddata));
                }
                d.renderer->destroy_texture(source.texture.id);
                d.targets.erase(old);
            }
            ++dt.drawn;
            const SurfaceMemory layout{dw, dh, dt.pitch, dt.linear};
            if (const Since since = texture_since(d, ddata, layout.bytes(), dt.seen); surface_compared(d, since, dt.checked_swap, dt.checked_epoch)) {
                if (layout.fits(ddata, c.mem_size)) dt.guest = surface_hash(c, ddata, dw, dh, dt.linear, dt.pitch);
                dt.checked_swap = d.swaps, dt.checked_epoch = d.memory_epoch;
                dt.seen = seen_now(d, since);
            }
            depth_id = dt.id;
        }
    }
    if (back) {
        d.renderer->set_render_target(0, depth_id);
        return {w, h};
    }
    const uint32_t data = ld(c, target + 4);
    if (size_t(data) + size_t(w) * h * 4 > c.mem_size) unmodelled(fn, strf("a render target past the end of memory (%08X)", data));
    const bool linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    const uint32_t pitch = linear ? ((ld(c, target + 16) >> 24) + 1) * 64 : w * 4;
    Device::TargetTexture& t = texture_target(c, d, data, w, h, fmt, pitch);
    d.renderer->set_render_target(t.texture.id, depth_id);
    return {w, h};
}

// A depth surface read as a 32-bit colour texture, or null. The renderer
// keeps a texture target's depth surface on the GPU (apply_target), not in
// guest memory; a draw that samples that memory as A8R8G8B8 (the game reads
// the depth of the scenes it renders into textures this way, through
// DOT_ZW, to write it into the depth and stencil buffer) gets the depth
// and stencil packed as the console's memory holds them, made again after
// the surface is drawn into. Memory the CPU wrote since (the surface freed
// and the memory reused) ends it.
const Device::CachedTexture* depth_texture(rt::Context& c, Device& d, const TextureHeader& tex) {
    const auto& [data, format, size] = tex;
    auto it = d.depth_targets.find(data);
    const bool implicit = it == d.depth_targets.end();
    if (implicit && ((g_d3d_addresses != &kScarfaceD3d && !d.supplied_frames) || !d.depth || d.samples_x != 1 || d.samples_y != 1 ||
                     data != ld(c, d.depth + 4)))
        return nullptr;
    Device::DepthTarget& dt = implicit ? d.device_depth : it->second;
    if (implicit && !dt.id) {
        const uint32_t depth_fmt = (ld(c, d.depth + 12) >> 8) & 0xFF;
        if (depth_fmt != kFmtD24S8 && depth_fmt != kFmtLinD24S8) return nullptr;
        dt.id = gfx::Renderer::kDeviceDepth;
        dt.width = d.width;
        dt.height = d.height;
        dt.linear = depth_fmt == kFmtLinD24S8;
    }
    const uint32_t fmt = (format >> 8) & 0xFF;
    const bool linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    if (!(linear || fmt == kFmtA8R8G8B8 || fmt == kFmtX8R8G8B8) || linear != dt.linear || ((format >> 16) & 0xF) > 1) return nullptr;
    const auto [w, h] = surface_size(format, size);
    if (w > dt.width || h > dt.height) return nullptr;
    const SurfaceMemory layout{dt.width, dt.height, dt.pitch, dt.linear};
    const Since since = implicit ? Since::Same : texture_since(d, data, layout.bytes(), dt.seen);
    if (surface_compared(d, since, dt.checked_swap, dt.checked_epoch)) {
        const bool cpu_wrote = !layout.fits(data, c.mem_size) ||
                               surface_hash(c, data, dt.width, dt.height, dt.linear, dt.pitch) != dt.guest;
        if (cpu_wrote) {  // the memory holds something else now
            if (trace_draws(d)) trace_line(strf("dropped %u depth=%08X\n", d.swaps, data));
            d.renderer->destroy_texture(dt.id);
            if (dt.packed.id) d.renderer->destroy_texture(dt.packed.id);
            d.depth_targets.erase(it);
            return nullptr;
        }
        dt.checked_swap = d.swaps, dt.checked_epoch = d.memory_epoch;
        dt.seen = seen_now(d, since);
    }
    if (!dt.packed.id || dt.packed.width != w || dt.packed.height != h) {
        if (dt.packed.id) d.renderer->destroy_texture(dt.packed.id);
        dt.packed = {};
        dt.packed.id = d.renderer->create_render_target(w, h);
        dt.packed.width = w, dt.packed.height = h, dt.packed.dims = 2;
        dt.packed_drawn = ~0ull;
    }
    dt.packed.linear = linear;
    if (dt.packed_drawn != dt.drawn) {
        if (!d.renderer->pack_depth(dt.id, dt.packed.id)) return nullptr;  // the device can't sample depth: the memory, as before
        if (trace_draws(d)) trace_line(strf("packed %u depth=%08X %ux%u\n", d.swaps, data, w, h));
        dt.packed_drawn = dt.drawn;
    }
    return &dt.packed;
}

// The renderer's image for a texture whose texels were last drawn by the
// GPU, or null (the guest memory is the texture).
const Device::CachedTexture* target_texture(rt::Context& c, Device& d, const TextureHeader& tex) {
    const auto& [data, format, size] = tex;
    auto it = d.targets.find(data);
    if (it == d.targets.end()) return nullptr;
    Device::TargetTexture& t = it->second;
    const uint32_t fmt = (format >> 8) & 0xFF;
    const auto [w, h] = surface_size(format, size);
    const uint32_t pitch = ((size >> 24) + 1) * 64;
    const bool same_shape = fmt == t.format && w == t.texture.width && h == t.texture.height &&
                            (!t.texture.linear || pitch == t.pitch) && ((format >> 16) & 0xF) <= 1;
    const Since since = texture_since(d, data, SurfaceMemory{t.texture.width, t.texture.height, t.pitch, t.texture.linear}.bytes(), t.seen);
    const bool compare = !same_shape || surface_compared(d, since, t.checked_swap, t.checked_epoch);
    if (!compare && since == Since::Same && t.checked_swap != d.swaps && check_tracking() && target_guest_hash(c, data, t) != t.guest)
        tracking_missed(d, "a drawn texture", data);
    if (compare && target_guest_hash(c, data, t) != t.guest) {
        if (trace_draws(d)) trace_line(strf("dropped %u rt=%08X after guest write\n", d.swaps, data));
        d.renderer->destroy_texture(t.texture.id);
        d.targets.erase(it);
        return nullptr;
    }
    if (!same_shape && !t.guest_current) {
        // Decode the alias through guest memory, keeping the attachment alive
        // in case the draw still has it selected as its render target.
        read_target_to_guest(c, d, data, t);
        t.guest = target_guest_hash(c, data, t);
        t.guest_current = true;
    }
    if (compare) t.seen = same_shape ? seen_now(d, since) : 0;  // (read back above: written since)
    t.checked_swap = d.swaps, t.checked_epoch = d.memory_epoch;
    return same_shape ? &t.texture : nullptr;
}

// ---------------------------------------------------------------- the fixed-function vertex pipeline
// The NV2A's fixed-function transform, for what the game uses of it, as an
// NV2A vertex program the renderer translates like any other: the position
// through the composite of the world, view and projection transforms (in
// c0-c3 here, columns of World × View × Projection), then to screen space
// as D3D does for programs (c-38, c-37), and the colours and texture
// coordinates passed through. Lighting, vertex blending, fog, texture
// coordinate generation and texture transforms stop the runtime until
// they're modelled. Pre-transformed (XYZRHW) vertices take the original's
// own passthrough program instead (passthrough_constants).
constexpr uint32_t kTsTextureTransformFlags = 21, kTsTexCoordIndex = 28;
// The bump-environment states, in the order D3D pushes them to the GPU's
// matrix (method 0x1B28 on: entry k from state 22 + k), then the luminance
// scale and offset (0x1B38, 0x1B3C).
constexpr uint32_t kTsBumpEnvMat00 = 22, kTsBumpEnvLScale = 26, kTsBumpEnvLOffset = 27;
constexpr uint32_t kTsView = 0, kTsProjection = 1, kTsTexture0 = 2, kTsWorld = 6;

// A texture transform (D3DTSS_TEXTURETRANSFORMFLAGS) as the program does it:
// 0 none, 1 D3DTTFF_COUNT2 or COUNT3, 2 projected COUNT3, 3 the full matrix
// for COUNT4. On three- or four-component input, the Xbox's full matrix
// path keeps the fourth column even without D3DTTFF_PROJECTED (0x161D7C).
uint32_t texture_transform_mode(const char* fn, uint32_t stage, uint32_t flags, uint32_t input_size) {
    const uint32_t count = flags & 0xFF;
    if (!flags) return 0;
    if (flags & ~0x1FFu || count < 1 || count > 4) unmodelled(fn, strf("texture transform flags %#x on stage %u", flags, stage));
    const bool projected = (flags & 0x100u) != 0;
    if (input_size == 1) unmodelled(fn, strf("a texture transform (flags %#x) of one-component coordinates on stage %u", flags, stage));
    if (!projected) {
        if (count == 4 && input_size >= 3) return 3;
        if (input_size == 4) unmodelled(fn, strf("a texture transform (flags %#x) of four-component coordinates on stage %u", flags, stage));
        if (count == 1 || count == 4) unmodelled(fn, strf("texture transform flags %#x on stage %u", flags, stage));
        return 1;
    }
    if (count < 3) unmodelled(fn, strf("projected texture transform flags %#x on stage %u", flags, stage));
    return count == 3 ? 2 : 3;
}
struct Lighting;

// ---------------------------------------------------------------- fixed-function lighting
// D3D 8's vertex lighting, in eye space, as the fixed-function program does
// it (fixed_function_program) with its constants (lighting_constants):
//   colour   = E + A × (Ga + Σ atten·spot·La) + D × Σ atten·spot·max(N·L, 0)·Ld
//   alpha    = D's alpha
//   specular = S × Σ atten·spot·Ls·(N·H)^P where N·L > 0 (D3DRS_SPECULARENABLE)
// E, A, D, S the emissive, ambient, diffuse and specular colour sources (the
// material's, or the vertex's diffuse or specular colour with
// D3DRS_COLORVERTEX, where the vertex has one), Ga D3DRS_AMBIENT, P the
// material's power, the sum over the enabled lights: directional, point and
// spot, attenuated by 1/(a0 + a1·d + a2·d²) and cut off beyond their range
// (not directional ones), spot lights by ((ρ − cos φ/2) / (cos θ/2 −
// cos φ/2))^falloff clamped to [0, 1]. H is the half vector between the
// direction to the light and to the viewer: with D3DRS_LOCALVIEWER the
// vertex's own (towards the eye), else (0, 0, −1), which is what this
// build's runtime writes for a directional light (0x1623F3: the direction
// to the light plus (0, 0, −1) at 0x175580, normalised; Microsoft's PC
// documentation writes +z). The GPU raises N·H to the power through a
// curve the runtime fits to P; here it is the power itself (LIT, clamped
// to ±128). Normals go
// through the inverse transpose of world × view, normalised with
// D3DRS_NORMALIZENORMALS; lights through the view. The results are clamped
// (the translator clamps its colour outputs).
//
// Two-sided lighting (D3DRS_TWOSIDEDLIGHTING) lights the back with the
// normal reversed, the back material (+0xF34), D3DRS_BACKAMBIENT and the
// back sources, into oB0 and oB1, which the pixel stage takes for
// triangles facing away (D3DRS_FRONTFACE's winding is the front: this
// build's SetRenderState_FrontFace writes it to the GPU as it is, 0x15A350).
// Vertex blending stops the runtime.
//
// The device keeps the material at +0xB70 (D3DMATERIAL8: diffuse, ambient,
// specular, emissive, power) and the back material after it at +0xBB4, the
// lights in an array of 0x90-byte records at [+0x508] (D3DLIGHT8 first), and
// the enabled ones in a list from +0x510, each record linking the next at
// +0x8C (the last enabled first), as this build's SetMaterial (0x15B490),
// SetLight (0x15C090), LightEnable (0x15C270) and its lighting set-up
// (0x1622B0, which gives the GPU the first eight) keep and read them.
constexpr uint32_t kLightPoint = 1, kLightSpot = 2, kLightDirectional = 3;
// The program's constants: c26-c28 the normal matrix's rows, c29 Ga, c30-c33
// the material's diffuse, ambient, emissive and specular, c34 (0, 1, 0, 0),
// c35 (front power, back power, 0, −1), c36 the back's Ga, c37-c40 the back
// material, and from c60 eight a light: position (or the direction to it),
// the direction to it for a spot, diffuse, ambient, specular, (a0, a1, a2,
// range), (cos φ/2, 1/(cos θ/2 − cos φ/2), falloff, 0), the half vector of a
// directional light without a local viewer.
constexpr uint8_t kCNormal = 26, kCAmbient = 29, kCMaterial = 30, kCZeroOne = 34, kCPower = 35, kCBackAmbient = 36, kCBackMaterial = 37,
                  kCLights = 60, kCPerLight = 8;

constexpr size_t kMaxActiveLights = 8;

struct ActiveLight {
    uint32_t record;
    uint8_t type;
};

struct Lighting {
    bool on = false, normalize = false, specular = false, local_viewer = false, two_sided = false;
    // Sources, front then back: 0 the material, 1 the vertex's diffuse (v3), 2 its specular (v4).
    uint8_t diffuse[2] = {}, ambient[2] = {}, emissive[2] = {}, specular_source[2] = {};
    std::array<ActiveLight, kMaxActiveLights> active{};
    size_t active_count = 0;

    std::span<const ActiveLight> lights() const { return {active.data(), active_count}; }
};

// The fixed-function program for a draw (its program only if `known`
// doesn't know its key), with the vertex format and lighting it was made
// for, which the draw's constants are made from too.
struct FixedFunction {
    gfx::vsh::Program program;
    uint64_t key = 0;
    uint32_t fvf = 0;
    TexcoordRoutes texcoords;
    Lighting lit;
};

std::array<uint32_t, kMaxActiveLights> enabled_light_records(const rt::Context& c) {
    std::array<uint32_t, kMaxActiveLights> records{};
    if (g_d3d_addresses->newer_device) {
        for (uint32_t i = 0; i < records.size(); ++i)
            records[i] = ld(c, device_storage() + draw_fields().enabled_lights + 4 * i);
    } else {
        uint32_t record = ld(c, device_storage() + draw_fields().enabled_lights);
        for (uint32_t& slot : records) {
            if (!record) break;
            slot = record;
            record = ld(c, record + 0x8C);
        }
    }
    return records;
}

Lighting lighting_of(const rt::Context& c, const char* fn, uint32_t fvf, const RenderStates& states) {
    auto rs = [&](uint32_t i) { return states[i]; };
    Lighting l;
    if (!rs(kRsLighting)) return l;
    l.on = true;
    l.specular = rs(kRsSpecularEnable) != 0;
    l.two_sided = rs(kRsTwoSidedLighting) != 0;
    l.normalize = rs(kRsNormalizeNormals) != 0;
    const bool colour_vertex = rs(kRsColorVertex) != 0;
    auto source = [&](uint32_t state) -> uint8_t {
        const uint32_t v = colour_vertex ? rs(state) : 0;
        if (v > 2) unmodelled(fn, strf("material source %u (render state %u)", v, state));
        if (v == 1 && !(fvf & 0x40u)) return 0;  // no diffuse colour in the vertex: the material's
        if (v == 2 && !(fvf & 0x80u)) return 0;  // no specular colour
        return uint8_t(v);
    };
    l.diffuse[0] = source(kRsDiffuseMaterialSource), l.ambient[0] = source(kRsAmbientMaterialSource);
    l.emissive[0] = source(kRsEmissiveMaterialSource), l.specular_source[0] = source(kRsSpecularMaterialSource);
    l.diffuse[1] = source(kRsBackDiffuseMaterialSource), l.ambient[1] = source(kRsBackAmbientMaterialSource);
    l.emissive[1] = source(kRsBackEmissiveMaterialSource), l.specular_source[1] = source(kRsBackSpecularMaterialSource);
    for (const uint32_t rec : enabled_light_records(c)) {
        if (!rec) continue;
        const uint32_t type = ld(c, rec);
        if (type < kLightPoint || type > kLightDirectional) unmodelled(fn, strf("light type %u", type));
        l.active[l.active_count++] = {rec, uint8_t(type)};
    }
    // The runtime sets the local viewer only with lights enabled (0x162308).
    l.local_viewer = rs(kRsLocalViewer) != 0 && l.active_count != 0;
    // Lights on vertices without normals (the race's FVF 0x142: position,
    // diffuse, one texture): the program reads the normal's register, which
    // nothing writes (D3D 4034 has no vertex-data methods in its set-up and
    // the game calls no SetVertexData), so it holds the GPU's reset value,
    // zero: no diffuse or specular term, the ambient and emissive alone.
    // That is what issue_draw gives an attribute neither the vertices nor a
    // register write supply.
    return l;
}

// The constants lighting_of's program reads (see above).
void lighting_constants(const rt::Context& c, const Lighting& l, const RenderStates& states, float* out) {
    auto f = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    auto set = [&](uint32_t reg, float x, float y, float z, float w) { out[4 * reg] = x, out[4 * reg + 1] = y, out[4 * reg + 2] = z, out[4 * reg + 3] = w; };
    auto matrix = [&](uint32_t state, double m[4][4]) {
        for (int k = 0; k < 16; ++k) m[k / 4][k % 4] = f(device_storage() + draw_fields().transforms + 64 * state + 4 * uint32_t(k));
    };
    const auto lights = l.lights();
    double v[4][4];
    if (!lights.empty()) {
        double w[4][4], wv[3][3] = {};
        matrix(kTsWorld, w), matrix(kTsView, v);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 4; ++k) wv[i][j] += w[i][k] * v[k][j];
        // n_eye[j] = Σ_i n[i]·inv[j][i], inv the inverse of world × view's 3×3 (row vectors).
        const double det = wv[0][0] * (wv[1][1] * wv[2][2] - wv[1][2] * wv[2][1]) - wv[0][1] * (wv[1][0] * wv[2][2] - wv[1][2] * wv[2][0]) +
                           wv[0][2] * (wv[1][0] * wv[2][1] - wv[1][1] * wv[2][0]);
        const double id = det != 0 ? 1.0 / det : 0.0;
        double inv[3][3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                const int a0 = (j + 1) % 3, a1 = (j + 2) % 3, b0 = (i + 1) % 3, b1 = (i + 2) % 3;
                inv[i][j] = (wv[a0][b0] * wv[a1][b1] - wv[a0][b1] * wv[a1][b0]) * id;  // the adjugate's cofactor, transposed
            }
        for (int j = 0; j < 3; ++j) set(uint32_t(kCNormal + j), float(inv[j][0]), float(inv[j][1]), float(inv[j][2]), 0.0f);
    }
    auto colour = [&](uint32_t reg, uint32_t state) {
        const uint32_t x = states[state];
        set(reg, float((x >> 16) & 0xFF) / 255.0f, float((x >> 8) & 0xFF) / 255.0f, float(x & 0xFF) / 255.0f, 0.0f);
    };
    colour(kCAmbient, kRsAmbient), colour(kCBackAmbient, kRsBackAmbient);
    // D3DMATERIAL8: diffuse, ambient, specular, emissive (four floats each), power.
    auto material = [&](uint32_t reg, uint32_t m) {
        set(reg, f(m), f(m + 4), f(m + 8), f(m + 12));                // diffuse
        set(reg + 1, f(m + 16), f(m + 20), f(m + 24), f(m + 28));     // ambient
        set(reg + 2, f(m + 48), f(m + 52), f(m + 56), f(m + 60));     // emissive
        set(reg + 3, f(m + 32), f(m + 36), f(m + 40), f(m + 44));     // specular
    };
    material(kCMaterial, device_storage() + draw_fields().material), material(kCBackMaterial, device_storage() + draw_fields().back_material);
    set(kCZeroOne, 0.0f, 1.0f, 0.0f, 0.0f);
    set(kCPower, f(device_storage() + draw_fields().material + 64), f(device_storage() + draw_fields().back_material + 64), 0.0f, -1.0f);
    for (size_t i = 0; i < lights.size(); ++i) {
        const auto [rec, type] = lights[i];
        const uint32_t b = uint32_t(kCLights + kCPerLight * i);
        // D3DLIGHT8: Type, Diffuse, Specular, Ambient, Position, Direction,
        // Range, Falloff, Attenuation0-2, Theta, Phi.
        const double px = f(rec + 0x34), py = f(rec + 0x38), pz = f(rec + 0x3C);
        const double dx = f(rec + 0x40), dy = f(rec + 0x44), dz = f(rec + 0x48);
        double pe[3], de[3];
        for (int j = 0; j < 3; ++j) {
            pe[j] = px * v[0][j] + py * v[1][j] + pz * v[2][j] + v[3][j];
            de[j] = dx * v[0][j] + dy * v[1][j] + dz * v[2][j];
        }
        const double dl = std::sqrt(de[0] * de[0] + de[1] * de[1] + de[2] * de[2]), dn = dl > 0 ? -1.0 / dl : 0.0;
        const double to_light[3] = {de[0] * dn, de[1] * dn, de[2] * dn};
        if (type == kLightDirectional) set(b, float(to_light[0]), float(to_light[1]), float(to_light[2]), 0.0f);
        else set(b, float(pe[0]), float(pe[1]), float(pe[2]), 1.0f);
        set(b + 1, float(to_light[0]), float(to_light[1]), float(to_light[2]), 0.0f);
        set(b + 2, f(rec + 4), f(rec + 8), f(rec + 12), f(rec + 16));
        set(b + 3, f(rec + 36), f(rec + 40), f(rec + 44), f(rec + 48));
        set(b + 4, f(rec + 20), f(rec + 24), f(rec + 28), f(rec + 32));
        set(b + 5, f(rec + 0x54), f(rec + 0x58), f(rec + 0x5C), f(rec + 0x4C));
        if (type == kLightSpot) {
            const double cos_inner = std::cos(0.5 * f(rec + 0x60)), cos_outer = std::cos(0.5 * f(rec + 0x64));
            const double span = cos_inner - cos_outer;
            set(b + 6, float(cos_outer), float(span > 1e-6 ? 1.0 / span : 1e6), f(rec + 0x50), 0.0f);
        }
        if (type == kLightDirectional && l.specular && !l.local_viewer) {
            // The half vector towards (0, 0, −1), as the runtime writes it.
            const double h[3] = {to_light[0], to_light[1], to_light[2] - 1.0};
            const double hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]), hn = hl > 0 ? 1.0 / hl : 0.0;
            set(b + 7, float(h[0] * hn), float(h[1] * hn), float(h[2] * hn), 0.0f);
        }
    }
}

// Appends lighting_of's lighting to a fixed-function program: oD0 and, with
// specular lighting, oD1 from the lights; with two-sided lighting oB0 and
// oB1 too (temporaries r0 and r2-r11, r1 for the ILU).
void lighting_program(gfx::vsh::Program& p, const Lighting& l) {
    using namespace gfx::vsh;
    struct Arg {
        Operand o;
        int c = -1;  // a constant's register, else -1
    };
    auto sw = [](Operand o, std::string_view swz) {  // "x", "xyz", "w"...: the last letter repeats
        const auto lane = [&](size_t k) {
            const char ch = swz[std::min(k, swz.size() - 1)];
            return uint8_t(ch == 'x' ? 0 : ch == 'y' ? 1 : ch == 'z' ? 2 : 3);
        };
        o.swizzle[0] = lane(0), o.swizzle[1] = lane(1), o.swizzle[2] = lane(2), o.swizzle[3] = lane(3);
        return o;
    };
    auto r = [&](uint8_t i, const char* swz = "xyzw") { Operand o; o.kind = gfx::vsh::Src::Temp; o.index = i; return Arg{sw(o, swz)}; };
    auto v = [&](uint8_t i, const char* swz = "xyzw") { Operand o; o.kind = gfx::vsh::Src::Input; o.index = i; return Arg{sw(o, swz)}; };
    auto k = [&](int reg, const char* swz = "xyzw") { Operand o; o.kind = gfx::vsh::Src::Const; return Arg{sw(o, swz), reg}; };
    auto neg = [](Arg a) { a.o.negate = !a.o.negate; return a; };
    auto mask = [](const char* m) {
        uint8_t b = 0;
        for (const char* q = m; *q; ++q) b |= uint8_t(*q == 'x' ? 8 : *q == 'y' ? 4 : *q == 'z' ? 2 : 1);
        return b;
    };
    // One MAC operation into a temporary (or, with out >= 0, an output); for
    // ADD the second operand given here goes in C, where ADD reads it (a + c).
    auto mac = [&](Mac op, uint8_t dst, const char* m, Arg a, Arg b = {}, Arg cc = {}, int out = -1) {
        if (op == Mac::Add) std::swap(b, cc);
        Instruction in;
        in.mac = op, in.a = a.o, in.b = b.o, in.c = cc.o;
        const int reg = a.c >= 0 ? a.c : b.c >= 0 ? b.c : cc.c;
        if ((a.c >= 0 && b.c >= 0 && a.c != b.c) || (cc.c >= 0 && reg != cc.c)) {  // one constant an instruction: a bug here
            qilin::log_error("qilin: the lighting program reads two constants in one instruction\n");
            std::abort();
        }
        if (reg >= 0) in.constant = uint8_t(reg);
        if (out >= 0) in.out_address = uint8_t(out), in.out_mask = mask(m);
        else in.temp = dst, in.mac_temp_mask = mask(m);
        p.code.push_back(in);
    };
    // One ILU operation (alone: it writes the instruction's temporary, r1 here).
    auto ilu = [&](Ilu op, const char* m, Arg a) {
        Instruction in;
        in.ilu = op, in.c = a.o, in.temp = 1, in.ilu_temp_mask = mask(m);
        if (a.c >= 0) in.constant = uint8_t(a.c);
        p.code.push_back(in);
    };
    const auto lights = l.lights();
    const bool positional = std::ranges::any_of(lights, [](const ActiveLight& light) { return light.type != kLightDirectional; });
    const bool specular = l.specular && !lights.empty();
    if (positional || (specular && l.local_viewer))
        for (uint8_t row = 0; row < 3; ++row) mac(Mac::Dp4, 5, row == 0 ? "x" : row == 1 ? "y" : "z", v(0), k(4 + row));  // r5: eye position
    if (!lights.empty()) {
        for (uint8_t row = 0; row < 3; ++row) mac(Mac::Dp3, 6, row == 0 ? "x" : row == 1 ? "y" : "z", v(2), k(kCNormal + row));  // r6: eye normal
        if (l.normalize) {
            mac(Mac::Dp3, 7, "x", r(6), r(6));
            ilu(Ilu::Rsq, "x", r(7, "x"));
            mac(Mac::Mul, 6, "xyz", r(6), r(1, "x"));
        }
    }
    if (specular && l.local_viewer) {  // r4: the direction to the eye, −r5 normalised
        mac(Mac::Dp3, 4, "w", r(5), r(5));
        ilu(Ilu::Rsq, "x", r(4, "w"));
        mac(Mac::Mul, 4, "xyz", neg(r(5)), r(1, "x"));
    }
    // N·H into r3.y, for the light whose direction to it is `to` (a unit vector).
    auto half = [&](size_t i, Arg to) {
        if (!l.local_viewer && lights[i].type == kLightDirectional) {
            mac(Mac::Dp3, 3, "y", r(6), k(kCLights + kCPerLight * int(i) + 7));
            return;
        }
        if (l.local_viewer) mac(Mac::Add, 3, "xyz", to, r(4));
        else mac(Mac::Add, 3, "xyz", to, k(kCPower, "zzw"));  // + (0, 0, −1)
        mac(Mac::Dp3, 3, "w", r(3), r(3));
        ilu(Ilu::Rsq, "x", r(3, "w"));
        mac(Mac::Dp3, 3, "y", r(6), r(3));
        mac(Mac::Mul, 3, "y", r(3, "y"), r(1, "x"));
    };
    // The specular power of N·H where N·L > 0: r1.z (r3: N·L, N·H, -, P).
    auto power = [&](int side, Arg n_dot_l) {
        mac(Mac::Mov, 3, "x", n_dot_l);
        mac(Mac::Mov, 3, "w", k(kCPower, side ? "y" : "x"));
        ilu(Ilu::Lit, "z", r(3));
    };
    // One side's colours: the normal in r6 faces it.
    auto side = [&](int sd) {
        auto source = [&](uint8_t which, int material) { return which == 0 ? k(material) : v(which == 1 ? 3 : 4); };
        const int m = sd ? kCBackMaterial : kCMaterial;
        const Arg D = source(l.diffuse[sd], m), A = source(l.ambient[sd], m + 1), E = source(l.emissive[sd], m + 2),
                  S = source(l.specular_source[sd], m + 3);
        mac(Mac::Mov, 7, "xyz", k(sd ? kCBackAmbient : kCAmbient));  // r7: the ambient sum, from Ga
        mac(Mac::Mov, 8, "xyz", k(kCZeroOne, "x"));                   // r8: the diffuse sum
        if (specular) mac(Mac::Mov, 2, "xyz", k(kCZeroOne, "x"));     // r2: the specular sum
        for (size_t i = 0; i < lights.size(); ++i) {
            const int b = kCLights + kCPerLight * int(i);
            if (lights[i].type == kLightDirectional) {
                mac(Mac::Dp3, 10, "x", r(6), k(b));                   // N·L
                if (specular) {
                    half(i, k(b));
                    power(sd, r(10, "x"));
                    mac(Mac::Mad, 2, "xyz", k(b + 4), r(1, "z"), r(2));  // + Ls·(N·H)^P
                }
                mac(Mac::Max, 10, "x", r(10, "x"), k(kCZeroOne, "x"));
                mac(Mac::Mad, 8, "xyz", k(b + 2), r(10, "x"), r(8));  // + Ld·max(N·L, 0)
                mac(Mac::Add, 7, "xyz", r(7), k(b + 3));              // + La
                continue;
            }
            mac(Mac::Add, 9, "xyz", k(b), neg(r(5)));            // r9: to the light
            mac(Mac::Dp3, 10, "yz", r(9), r(9));                 // d²
            ilu(Ilu::Rsq, "yw", r(10, "y"));                     // 1/d
            mac(Mac::Dst, 10, "xyzw", r(10), r(1));              // r10 = (1, d, d², 1/d)
            mac(Mac::Mul, 9, "xyz", r(9), r(1, "w"));            // L
            mac(Mac::Dp3, 11, "x", r(10), k(b + 5));             // a0 + a1·d + a2·d²
            ilu(Ilu::Rcp, "x", r(11, "x"));
            mac(Mac::Sge, 11, "y", k(b + 5, "w"), r(10, "y"));   // within the range
            mac(Mac::Mul, 11, "x", r(1, "x"), r(11, "y"));       // r11.x: the attenuation
            if (lights[i].type == kLightSpot) {
                mac(Mac::Dp3, 10, "y", r(9), k(b + 1));          // ρ
                mac(Mac::Add, 10, "y", r(10, "y"), neg(k(b + 6, "x")));
                mac(Mac::Mul, 10, "y", r(10, "y"), k(b + 6, "y"));
                mac(Mac::Max, 10, "y", r(10, "y"), k(kCZeroOne, "x"));
                mac(Mac::Min, 10, "y", r(10, "y"), k(kCZeroOne, "y"));
                mac(Mac::Mov, 10, "x", k(kCZeroOne, "y"));       // lit's x: 1
                mac(Mac::Mov, 10, "w", k(b + 6, "z"));           // its power: the falloff
                ilu(Ilu::Lit, "z", r(10));                       // r1.z = t^falloff
                mac(Mac::Mul, 11, "x", r(11, "x"), r(1, "z"));
            }
            mac(Mac::Dp3, 10, "x", r(6), r(9));                  // N·L
            if (specular) {
                half(i, r(9));
                power(sd, r(10, "x"));
                mac(Mac::Mul, 10, "z", r(1, "z"), r(11, "x"));
                mac(Mac::Mad, 2, "xyz", k(b + 4), r(10, "z"), r(2));
            }
            mac(Mac::Max, 10, "x", r(10, "x"), k(kCZeroOne, "x"));
            mac(Mac::Mul, 10, "x", r(10, "x"), r(11, "x"));
            mac(Mac::Mad, 8, "xyz", k(b + 2), r(10, "x"), r(8));
            mac(Mac::Mad, 7, "xyz", k(b + 3), r(11, "x"), r(7));
        }
        const uint8_t colour = sd ? kB0 : kD0, spec = sd ? kB1 : kD1;
        mac(Mac::Mul, 0, "xyz", A, r(7));
        if (!lights.empty()) mac(Mac::Mad, 0, "xyz", D, r(8), r(0));
        mac(Mac::Add, 0, "xyz", r(0), E, {}, colour);
        mac(Mac::Mov, 0, "w", Arg{sw(D.o, "w"), D.c}, {}, {}, colour);
        if (specular) {
            mac(Mac::Mul, 0, "xyz", S, r(2), {}, spec);
            mac(Mac::Mov, 0, "w", v(4, "w"), {}, {}, spec);  // the vertex's specular alpha (the fog's)
        }
    };
    side(0);
    if (l.two_sided) {
        if (!lights.empty()) mac(Mac::Mov, 6, "xyz", neg(r(6)));  // the back faces the other way
        side(1);
    }
}

// The fixed-function pipeline's vertices as an FVF. SetVertexShader with an
// FVF keeps it at +0x4FC (and makes D3D's shader object at 0x178780 from
// it, 0x15CDA0). A shader made from a declaration alone (CreateVertexShader
// with no program: the engine's, 0x13F310) is fixed-function too, its
// handle at +0x4FC; its vertices are what its attribute slots ({stream,
// offset, format} at +0x14 + 16·n; format 2 unused) say, which make the
// same FVF: the position (v0, three floats), the normal (v2, any of its formats), the diffuse
// and specular colours (v3, v4) and texture coordinates (v9 on, one to four
// floats each). Anything else in a declaration stops.
uint32_t vertex_format(const rt::Context& c, const char* fn) {
    const uint32_t handle = ld(c, device_storage() + draw_fields().vertex_shader + 4);
    if (!(handle & 1u)) return handle;
    const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader);
    const VertexAttributes attributes = vertex_attributes(c, vs);
    auto format = [&](uint32_t n) { return attributes[4 * n + 2]; };
    auto want = [&](uint32_t n, std::initializer_list<uint32_t> ok) {
        const uint32_t f = format(n);
        if (f != 2 && std::ranges::find(ok, f) == ok.end())
            unmodelled(fn, strf("a fixed-function declaration with attribute %u of format %#x", n, f));
        return f != 2;
    };
    uint32_t fvf = 0;
    if (!want(0, {0x32})) unmodelled(fn, "a fixed-function declaration without a position");
    fvf |= 0x2;  // D3DFVF_XYZ
    want(1, {});  // vertex-blend weights: none
    // The normal: three floats, or packed (D3DVSDT_NORMPACKED3, 0x16, the
    // GPU's 11:11:10, the front end's models) or three normalised shorts
    // (0x31); the vertices are read by the slots' formats, so any of them
    // makes D3DFVF_NORMAL.
    if (want(2, {0x32, 0x16, 0x31})) fvf |= 0x10;  // D3DFVF_NORMAL
    if (want(3, {0x40})) fvf |= 0x40;  // D3DFVF_DIFFUSE
    if (want(4, {0x40})) fvf |= 0x80;  // D3DFVF_SPECULAR
    for (uint32_t n = 5; n < 9; ++n) want(n, {});
    uint32_t sets = 0;
    for (uint32_t n = 9; n < 13 && format(n) != 2; ++n, ++sets) {
        want(n, {0x12, 0x22, 0x32, 0x42});
        constexpr uint32_t kCode[5] = {0, 3, 0, 1, 2};  // FVF size codes for 1-4 components
        fvf |= kCode[(format(n) >> 4) & 0xF] << (16 + 2 * sets);
    }
    for (uint32_t n = 9 + sets; n < 16; ++n) want(n, {});
    return fvf | sets << 8;
}

// `known(key)`: whether a program of that key is made already; then only
// the key is returned (the program was built afresh for every draw, its
// vector of instructions a twentieth of the race's time in the heap).
FixedFunction fixed_function_program(rt::Context& c, const char* fn, bool points, const RenderStates& states,
                                     const std::function<bool(uint64_t)>& known) {
    using namespace gfx::vsh;
    const uint32_t fvf = vertex_format(c, fn);
    auto rs = [&](uint32_t i) { return states[i]; };
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, ts_slot(stage, i)); };
    const uint32_t position = fvf & 0xE, texcount = (fvf >> 8) & 0xF;
    if (position != 0x2) unmodelled(fn, strf("the fixed-function pipeline with FVF %#x (positions other than D3DFVF_XYZ)", fvf));
    // Normals (D3DFVF_NORMAL) are read only by lighting and texture
    // coordinate generation, which stop below until they're modelled.
    if (fvf & ~0xFFFF0FF2u) unmodelled(fn, strf("FVF %#x", fvf));
    FixedFunction f;
    f.fvf = fvf;
    f.lit = lighting_of(c, fn, fvf, states);
    const Lighting& lit = f.lit;
    if (rs(kRsVertexBlend)) unmodelled(fn, "vertex blending (D3DRS_VERTEXBLEND)");
    std::array<uint32_t, 4> selected;
    for (uint32_t stage = 0; stage < 4; ++stage) selected[stage] = ts(stage, kTsTexCoordIndex);
    f.texcoords = TexcoordRoutes::make(texcount, selected);
    if (f.texcoords.invalid_stage < 4) {
        const uint32_t stage = f.texcoords.invalid_stage;
        unmodelled(fn, strf("stage %u's texture coordinates from set %#x", stage, selected[stage]));
    }
    uint64_t transforms = 0;  // 3 bits a stage: texture_transform_mode
    for (uint32_t n = 0; n < 4; ++n)
        if (f.texcoords.source[n] != TexcoordRoutes::absent)
            transforms |= uint64_t(texture_transform_mode(fn, n, ts(n, kTsTextureTransformFlags), f.texcoords.width(fvf, n))) << (3 * n);

    // The fog coordinate, as the original sets the fog unit's source: the
    // specular alpha without a table mode, else eye-space z (planar), or the
    // distance to the eye with D3DRS_RANGEFOGENABLE (radial); the model-view
    // transform's columns in c4-c7 (fixed_function_constants).
    const uint32_t fog_gen = rs(kRsFogEnable) ? (rs(kRsFogTableMode) == 0 ? 0u : rs(kRsRangeFogEnable) ? 1u : 2u) : 3u;

    const bool point_scale = points && rs(kRsPointScaleEnable);
    {  // the key: everything the program depends on
        uint32_t k[6 + kMaxActiveLights];
        const uint32_t head[6] = {fvf, fog_gen, uint32_t(points) | uint32_t(point_scale) << 1, uint32_t(transforms),
                                   uint32_t(transforms >> 32) | f.texcoords.key_delta(),
                                   uint32_t(lit.on) | uint32_t(lit.normalize) << 1 | uint32_t(lit.diffuse[0]) << 2 | uint32_t(lit.ambient[0]) << 4 |
                                       uint32_t(lit.emissive[0]) << 6 | uint32_t(lit.specular_source[0]) << 8 | uint32_t(lit.diffuse[1]) << 10 |
                                       uint32_t(lit.ambient[1]) << 12 | uint32_t(lit.emissive[1]) << 14 | uint32_t(lit.specular_source[1]) << 16 |
                                       uint32_t(lit.specular) << 18 | uint32_t(lit.local_viewer) << 19 | uint32_t(lit.two_sided) << 20};
        std::copy_n(head, 6, k);
        size_t n = 6;
        for (const ActiveLight& light : lit.lights()) k[n++] = light.type;
        f.key = (hash_bytes(reinterpret_cast<const uint8_t*>(k), n * 4) & 0x0FFFFFFFFFFFFFFFull) | 0xF000000000000000ull;
    }
    if (known && known(f.key)) return f;
    auto input = [](uint8_t i) { Operand o; o.kind = Src::Input; o.index = i; return o; };
    auto temp = [](uint8_t i) { Operand o; o.kind = Src::Temp; o.index = i; return o; };
    auto konst = [] { Operand o; o.kind = Src::Const; return o; };
    auto out = [](Instruction& in, uint8_t address, uint8_t mask) { in.out_address = address, in.out_mask = mask; };
    for (uint8_t row = 0; row < 4; ++row) {  // dp4 oPos.<row>, v0, c<row>
        Instruction in;
        in.mac = Mac::Dp4, in.a = input(0), in.b = konst(), in.constant = row;
        out(in, kPos, uint8_t(8 >> row));
        f.program.code.push_back(in);
    }
    {  // mul oPos.xyz, r12, c-38 + rcc r1.x, r12.w
        Instruction in;
        in.mac = Mac::Mul, in.a = temp(12), in.b = konst(), in.constant = 58;
        in.ilu = Ilu::Rcc, in.c = temp(12);
        for (auto& s : in.c.swizzle) s = 3;
        in.ilu_temp_mask = 8;
        out(in, kPos, 0xE);
        f.program.code.push_back(in);
    }
    {  // mad oPos.xyz, r12, r1.x, c-37
        Instruction in;
        in.mac = Mac::Mad, in.a = temp(12), in.b = temp(1), in.c = konst(), in.constant = 59;
        for (auto& s : in.b.swizzle) s = 0;
        out(in, kPos, 0xE);
        f.program.code.push_back(in);
    }
    auto mov = [&](uint8_t address, uint8_t from) {
        Instruction in;
        in.mac = Mac::Mov, in.a = input(from);
        out(in, address, 0xF);
        f.program.code.push_back(in);
    };
    if (lit.on) {
        lighting_program(f.program, lit);
    } else {
        mov(kD0, 3);  // the vertices' colours, or the registers' (absent_colour_registers)
        if (rs(kRsTwoSidedLighting)) mov(kB0, 3), mov(kB1, 4);  // unlit: the same both sides
    }
    if (!lit.on || !lit.specular || lit.lights().empty()) mov(kD1, 4);  // else the lights' specular
    if (lit.on && lit.two_sided && (!lit.specular || lit.lights().empty())) mov(kB1, 4);
    if (fog_gen == 0) {  // mov oFog.x, v4.w
        Instruction in;
        in.mac = Mac::Mov, in.a = input(4);
        for (auto& s : in.a.swizzle) s = 3;
        out(in, kFog, 8);
        f.program.code.push_back(in);
    } else if (fog_gen != 3) {
        for (uint8_t row = 0; row < 3; ++row) {  // dp4 r2.<row>, v0, c<4 + row>: the eye-space position
            Instruction in;
            in.mac = Mac::Dp4, in.a = input(0), in.b = konst(), in.constant = uint8_t(4 + row);
            in.temp = 2, in.mac_temp_mask = uint8_t(8 >> row);
            f.program.code.push_back(in);
        }
        Instruction in;
        if (fog_gen == 2) {  // mov oFog.x, r2.z
            in.mac = Mac::Mov, in.a = temp(2);
            for (auto& s : in.a.swizzle) s = 2;
        } else {  // dp3 r3.x, r2, r2 + rsq r1.x, r3.x, then mul oFog.x, r3.x, r1.x
            Instruction d;
            d.mac = Mac::Dp3, d.a = temp(2), d.b = temp(2);
            d.temp = 3, d.mac_temp_mask = 8;
            f.program.code.push_back(d);
            Instruction r;
            r.ilu = Ilu::Rsq, r.c = temp(3), r.temp = 1;  // the ILU alone: writes the instruction's temporary
            for (auto& s : r.c.swizzle) s = 0;
            r.ilu_temp_mask = 8;
            f.program.code.push_back(r);
            in.mac = Mac::Mul, in.a = temp(3), in.b = temp(1);
            for (auto& s : in.a.swizzle) s = 0;
            for (auto& s : in.b.swizzle) s = 0;
        }
        out(in, kFog, 8);
        f.program.code.push_back(in);
    }
    if (points) {
        // The point size (point_constants): D3DRS_POINTSIZE in pixels, or
        // with D3DRS_POINTSCALEENABLE the viewport height × the size ×
        // 1/sqrt(A + B·d + C·d²), d the distance to the eye; either way
        // clamped to D3DRS_POINTSIZE_MIN and _MAX, as the NV2A's point
        // parameters (LazySetPointParams, 0x1783E0) have it.
        Operand size = konst();
        for (auto& s : size.swizzle) s = 0;
        if (point_scale) {
            for (uint8_t row = 0; row < 3; ++row) {  // dp4 r2.<row>, v0, c<4 + row>
                Instruction in;
                in.mac = Mac::Dp4, in.a = input(0), in.b = konst(), in.constant = uint8_t(4 + row);
                in.temp = 2, in.mac_temp_mask = uint8_t(8 >> row);
                f.program.code.push_back(in);
            }
            Instruction d2;  // dp3 r3.x, r2, r2
            d2.mac = Mac::Dp3, d2.a = temp(2), d2.b = temp(2), d2.temp = 3, d2.mac_temp_mask = 8;
            f.program.code.push_back(d2);
            Instruction inv;  // rsq r1.x, r3.x
            inv.ilu = Ilu::Rsq, inv.c = temp(3), inv.temp = 1, inv.ilu_temp_mask = 8;
            for (auto& s : inv.c.swizzle) s = 0;
            f.program.code.push_back(inv);
            Instruction dist;  // mul r3.y, r3.x, r1.x: d
            dist.mac = Mac::Mul, dist.a = temp(3), dist.b = temp(1), dist.temp = 3, dist.mac_temp_mask = 4;
            for (auto& s : dist.a.swizzle) s = 0;
            for (auto& s : dist.b.swizzle) s = 0;
            f.program.code.push_back(dist);
            Instruction mov0;  // mov r3.z, c9.w (0)
            mov0.mac = Mac::Mov, mov0.a = konst(), mov0.constant = 9, mov0.temp = 3, mov0.mac_temp_mask = 2;
            for (auto& s : mov0.a.swizzle) s = 3;
            f.program.code.push_back(mov0);
            Instruction att;  // dph r4.x, r3.xyz, c8: C·d² + B·d + A
            att.mac = Mac::Dph, att.a = temp(3), att.b = konst(), att.constant = 8, att.temp = 4, att.mac_temp_mask = 8;
            f.program.code.push_back(att);
            Instruction root;  // rsq r1.y, r4.x
            root.ilu = Ilu::Rsq, root.c = temp(4), root.temp = 1, root.ilu_temp_mask = 4;
            for (auto& s : root.c.swizzle) s = 0;
            f.program.code.push_back(root);
            Instruction scaled;  // mul r4.y, r1.y, c9.x
            scaled.mac = Mac::Mul, scaled.a = temp(1), scaled.b = konst(), scaled.constant = 9, scaled.temp = 4, scaled.mac_temp_mask = 4;
            for (auto& s : scaled.a.swizzle) s = 1;
            for (auto& s : scaled.b.swizzle) s = 0;
            f.program.code.push_back(scaled);
            size = temp(4);
            for (auto& s : size.swizzle) s = 1;
        }
        Instruction lo;  // max r4.z, size, c9.y
        lo.mac = Mac::Max, lo.a = size, lo.b = konst(), lo.constant = 9, lo.temp = 4, lo.mac_temp_mask = 2;
        for (auto& s : lo.b.swizzle) s = 1;
        if (!point_scale) lo.a = lo.b, lo.a.swizzle[0] = lo.a.swizzle[1] = lo.a.swizzle[2] = lo.a.swizzle[3] = 0;
        f.program.code.push_back(lo);
        Instruction hi;  // min oPts.x, r4.z, c9.z
        hi.mac = Mac::Min, hi.a = temp(4), hi.b = konst(), hi.constant = 9;
        for (auto& s : hi.a.swizzle) s = 2;
        for (auto& s : hi.b.swizzle) s = 2;
        out(hi, kPts, 8);
        f.program.code.push_back(hi);
    }
    for (uint8_t n = 0; n < 4; ++n) {
        const uint8_t source = f.texcoords.source[n];
        if (source == TexcoordRoutes::absent) continue;
        if (!((transforms >> (3 * n)) & 7)) {
            mov(uint8_t(kT0 + n), uint8_t(9 + source));
            continue;
        }
        for (uint8_t row = 0; row < 4; ++row) {  // dp4 oT<n>.<row>, v<9+n>, c<10 + 4n + row> (texture_transform_constants)
            Instruction in;
            in.mac = Mac::Dp4, in.a = input(uint8_t(9 + source)), in.b = konst(), in.constant = uint8_t(10 + 4 * n + row);
            out(in, uint8_t(kT0 + n), uint8_t(8 >> row));
            f.program.code.push_back(in);
        }
    }
    f.program.code.back().final = true;
    f.program.header = 0x2078u | uint32_t(f.program.code.size()) << 16;
    return f;
}

// The constants the original loads with its passthrough program (0x15D690),
// into the GPU's c-96 and c-95: the multisample scale, the depth scale and
// the w scale (the depth scale times the device's +0x5C0 for w-buffering,
// else 1); the screen-space offset, less half a pixel with the device's
// flag 0x8000. They go into vsu's first two registers (c-96, c-95).
void passthrough_constants(const rt::Context& c, float* vsu) {
    const uint32_t dev = device_storage();
    auto f = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    const float wscale = ld(c, rs_slot(kRsZEnable)) == 2 ? f(dev + draw_fields().z_scale) * f(dev + draw_fields().w_scale) : 1.0f;
    const float half = half_pixel_offset(c, dev);
    const auto [sx, sy] = sample_scale(c, dev);
    const float c96[4] = {sx, sy, f(dev + draw_fields().z_scale), wscale};
    const float c95[4] = {screen_offset(c, 0) - half, screen_offset(c, 1) - half, 0.0f, 0.0f};
    std::copy_n(c96, 4, vsu), std::copy_n(c95, 4, vsu + 4);
}

// The composite the fixed-function program reads in c0-c3: the columns of
// World × View × Projection (D3D's row vectors: clip = v · W · V · P).
void composite_constants(const rt::Context& c, Device::CompositeConstants& cache, float* out) {
    constexpr size_t matrix_bytes = 16 * sizeof(float);
    const uint32_t transforms = device_storage() + draw_fields().transforms;
    rt::check(mem(c), transforms, (kTsWorld + 1) * matrix_bytes, 0);
    const uint8_t* world = c.mem + transforms + kTsWorld * matrix_bytes;
    const uint8_t* view = c.mem + transforms + kTsView * matrix_bytes;
    const uint8_t* projection = c.mem + transforms + kTsProjection * matrix_bytes;
    if (!cache.valid || std::memcmp(cache.world.data(), world, matrix_bytes) || std::memcmp(cache.view.data(), view, matrix_bytes) ||
        std::memcmp(cache.projection.data(), projection, matrix_bytes)) {
        std::memcpy(cache.world.data(), world, matrix_bytes);
        std::memcpy(cache.view.data(), view, matrix_bytes);
        std::memcpy(cache.projection.data(), projection, matrix_bytes);
        float wv[4][4] = {}, wvp[4][4] = {};
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                for (int k = 0; k < 4; ++k) wv[row][col] += cache.world[row * 4 + k] * cache.view[k * 4 + col];
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                for (int k = 0; k < 4; ++k) wvp[row][col] += wv[row][k] * cache.projection[k * 4 + col];
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row) {
                cache.uniforms[col * 4 + row] = wvp[row][col];
                cache.uniforms[16 + col * 4 + row] = wv[row][col];
            }
        cache.valid = true;
    }
    std::copy(cache.uniforms.begin(), cache.uniforms.end(), out);
}

// The texture transforms' constants for the program (c10 + 4n on, for
// stage n): the columns of the matrix (D3DTS_TEXTURE0 + n) that make each of
// oT's components from the coordinates as the vertex fetch gives them, the
// absent components 0 and the last 1. D3D extends coordinates with 1 and
// then 0s ((u, v) as (u, v, 1, 0), so a 2D transform's translation is its
// third row); the fetch extends with 0s and a final 1, so the matrix's rows
// are moved to match. Projected COUNT3 puts the third column in q, while
// COUNT4 keeps all four columns. For the other transforms q is 1.
void texture_transform_constants(const rt::Context& c, const FixedFunction& ff, float* out) {
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, ts_slot(stage, i)); };
    for (uint32_t n = 0; n < 4; ++n) {
        if (ff.texcoords.source[n] == TexcoordRoutes::absent) continue;
        const uint32_t flags = ts(n, kTsTextureTransformFlags);
        if (!flags) continue;
        float m[4][4];
        for (int k = 0; k < 16; ++k) m[k / 4][k % 4] = std::bit_cast<float>(ld(c, device_storage() + draw_fields().transforms + 64 * (kTsTexture0 + n) + 4 * uint32_t(k)));
        float rows[4][4] = {};  // the matrix by the fetch's components
        if (ff.texcoords.width(ff.fvf, n) == 2) {
            std::copy_n(m[0], 4, rows[0]);
            std::copy_n(m[1], 4, rows[1]);
            std::copy_n(m[2], 4, rows[3]);
        } else {
            std::memcpy(rows, m, sizeof m);
        }
        const uint32_t count = flags & 0xFF;
        const bool projected = flags & 0x100u;
        // Which matrix column each of oT's components takes (-1: 0, -2: 1).
        const int from[4] = {0, 1, count == 4 || (count == 3 && !projected) ? 2 : -1,
                             projected || count == 4 ? int(count) - 1 : -2};
        float* col = out + 4 * 4 * n;
        for (int k = 0; k < 4; ++k)
            for (int i = 0; i < 4; ++i) col[4 * k + i] = from[k] >= 0 ? rows[i][from[k]] : from[k] == -2 && i == 3 ? 1.0f : 0.0f;
    }
}

// The fog unit, as the original's flush (0x161980) sets it from the render
// states: the mode (0 when fog is off) and the two parameters, linear with
// (1, 1) on the vertices' own fog value without a table mode; linear from
// D3DRS_FOGSTART and FOGEND (1 / (end − start), 8192 when they're equal);
// exp and exp2 from D3DRS_FOGDENSITY times the constants in the image.
struct FogUnit {
    uint32_t mode = 0;
    float p0 = 0, p1 = 0;
};
FogUnit fog_unit(const rt::Context& c, const RenderStates& states) {
    auto rs = [&](uint32_t i) { return states[i]; };
    auto rf = [&](uint32_t i) { return std::bit_cast<float>(rs(i)); };
    auto img = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    if (!rs(kRsFogEnable)) return {};
    switch (rs(kRsFogTableMode)) {
        case 0: return {0x2601, 1.0f, 1.0f};
        case 3: {
            const float start = rf(kRsFogStart), end = rf(kRsFogEnd);
            const float scale = start == end ? img(g_d3d_addresses->fog_flat) : 1.0f / (end - start);
            return {0x2601, end * scale + 1.0f, -scale};
        }
        case 1: return {0x800, 1.5f, rf(kRsFogDensity) * img(g_d3d_addresses->fog_exp)};
        default: return {0x801, 1.5f, rf(kRsFogDensity) * img(g_d3d_addresses->fog_exp2)};
    }
}

// ---------------------------------------------------------------- the fixed-function pixel pipeline
// D3D's texture-stage operations, as register-combiner settings: a general
// combiner stage for each texture stage up to the first one disabled,
// "current" in r0 (the diffuse colour at stage 0), "temp" in r1, the
// texture factor in each stage's C0; the final combiner passes r0 through.
// Operations and arguments beyond these stop the runtime until they're
// modelled. (The original does this conversion in its state flush.)
constexpr uint32_t kTsColorOp = 12, kTsAlphaOp = 16, kTsResultArg = 20;
constexpr uint32_t kOne = 0x20;  // the zero register, inverted: 1

// The final combiner the original's fog flush (0x161980) sets when the
// texture stages run without a pixel shader, and when a pixel shader has no
// final combiner of its own (the device's +0x4EC is 0: both of the flush's
// paths, 0x161A5E and 0x161ACC, test the handle and then that flag): with
// fog, rgb = fog.a × r0 + (1 − fog.a) × fog colour; without, r0; r0 + the
// specular colour (V1R0_SUM) in place of r0 with D3DRS_SPECULARENABLE;
// alpha r0's, the sum clamped.
void default_final_combiner(const RenderStates& states, gfx::nv2a::CombinerSetup& cs) {
    const bool specular = states[kRsSpecularEnable] != 0;
    cs.final_abcd = states[kRsFogEnable] ? 0x130C0300u | (specular ? 0x20000u : 0u) : (specular ? 0x0Eu : 0x0Cu);
    cs.final_efgh = 0x1C80u;
}

void fixed_function_combiners(rt::Context& c, const char* fn, const RenderStates& states, gfx::nv2a::CombinerSetup& cs,
                              std::vector<float>& fsu) {
    auto rs = [&](uint32_t i) { return states[i]; };
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, ts_slot(stage, i)); };
    cs = {};
    uint32_t stages = 0, modes = 0;
    for (uint32_t stage = 0; stage < 4; ++stage) {
        const uint32_t colour_op = ts(stage, kTsColorOp);
        if (colour_op == 1) break;  // D3DTOP_DISABLE: this stage and all after it
        const uint32_t tex = ld(c, device_storage() + draw_fields().textures + 4 * stage);
        bool missing = false;  // an argument is the stage's texture, and it has none
        // An argument as a combiner input: the register, alpha replicated
        // (D3DTA_ALPHAREPLICATE, or the alpha portion), complemented.
        auto arg = [&](uint32_t a, bool alpha) -> uint32_t {
            uint32_t reg = 0;
            switch (a & 0xF) {
                case 0: reg = 4; break;                    // D3DTA_DIFFUSE
                case 1: reg = stage ? 12 : 4; break;      // D3DTA_CURRENT: the diffuse colour at stage 0
                case 2:  // D3DTA_TEXTURE (with none set: below)
                    reg = 8 + stage;
                    missing |= !tex;
                    break;
                case 3: reg = 1; break;                    // D3DTA_TFACTOR: C0
                case 4: reg = 5; break;                    // D3DTA_SPECULAR
                case 5: reg = 13; break;                   // D3DTA_TEMP: r1
                default: unmodelled(fn, strf("texture-stage argument %#x", a));
            }
            if (a & ~0x3Fu) unmodelled(fn, strf("texture-stage argument %#x", a));
            return reg | ((alpha || (a & 0x20)) ? 0x10u : 0u) | ((a & 0x10) ? 0x20u : 0u);
        };
        auto operation = [&](bool alpha, uint32_t& inputs, uint32_t& outputs) {
            missing = false;
            const uint32_t base = alpha ? kTsAlphaOp : kTsColorOp;
            uint32_t op = ts(stage, base);
            const uint32_t a1 = ts(stage, base + 2), a2 = ts(stage, base + 3);
            if (alpha && op == 1) op = 2, inputs = 0;  // alpha disabled with colour on: current's alpha
            const uint32_t result_arg = ts(stage, kTsResultArg);
            // The PAL flush at 0x229DBF selects r1 for TEMP and r0 for
            // CURRENT, including an unset (zero) result selector.
            const uint32_t result = result_arg == 5 ? 13u : 12u;
            if (result_arg != 0 && result_arg != 1 && result_arg != 5)
                unmodelled(fn, strf("stage %u's result argument %#x", stage, result_arg));
            auto ab = [&](uint32_t a, uint32_t b) { return a << 24 | b << 16; };
            switch (op) {
                case 2: inputs = ab(alpha && ts(stage, base) == 1 ? (stage ? 0x1Cu : 0x14u) : arg(a1, alpha), kOne); outputs = result << 4; break;  // SELECTARG1
                case 3: inputs = ab(arg(a2, alpha), kOne); outputs = result << 4; break;                      // SELECTARG2
                case 4: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4; break;           // MODULATE
                case 5: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4 | 2u << 15; break; // MODULATE2X
                case 6: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4 | 4u << 15; break; // MODULATE4X
                case 7: inputs = ab(arg(a1, alpha), kOne) | arg(a2, alpha) << 8 | kOne; outputs = result << 8; break;  // ADD
                case 8: case 9:  // ADDSIGNED / ADDSIGNED2X: bias the sum by -0.5 before scaling
                    inputs = ab(arg(a1, alpha), kOne) | arg(a2, alpha) << 8 | kOne;
                    outputs = result << 8 | (op == 8 ? 1u : 3u) << 15;
                    break;
                case 10: {  // SUBTRACT: the expanded zero register supplies -1
                    constexpr uint32_t kMinusOne = 0x40;
                    inputs = ab(arg(a1, alpha), kOne) | kMinusOne << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                case 11: {  // ADDSMOOTH: ARG1 + (1 - ARG1) × ARG2
                    const uint32_t first = arg(a1, alpha);
                    inputs = ab(first, kOne) | (first ^ 0x20u) << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                // The Xbox enum orders these by alpha source: DIFFUSE,
                // CURRENT, TEXTURE, then TFACTOR (selectors 0 through 3).
                case 12: case 13: case 14: case 15: {
                    const uint32_t weight = arg(op - 12, true);
                    inputs = ab(arg(a1, alpha), weight) | (weight ^ 0x20u) << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                case 16: {  // BLENDTEXTUREALPHAPM: premultiplied ARG1 + (1 - texture.a) × ARG2
                    const uint32_t inverse_texture_alpha = arg(2, true) ^ 0x20u;
                    inputs = ab(arg(a1, alpha), kOne) | inverse_texture_alpha << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                // PAL XDK's fixed-function combiner table at 0x22A288
                // emits these as AB + CD. The alpha pass uses the same
                // equations with the alpha component replicated throughout.
                case 18: case 20: {  // ARG1 + ARG2 × ARG1.a (20 complements ARG1.a)
                    const uint32_t weight = arg(a1, true) ^ (op == 20 ? 0x20u : 0u);
                    inputs = ab(arg(a1, alpha), kOne) | weight << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                case 19: case 21: {  // ARG1 × ARG2 + ARG1.a (21 complements ARG1 in the product)
                    const uint32_t first = arg(a1, alpha) ^ (op == 21 ? 0x20u : 0u);
                    inputs = ab(first, arg(a2, alpha)) | arg(a1, true) << 8 | kOne;
                    outputs = result << 8;
                    break;
                }
                case 22:  // Xbox DOTPRODUCT3: signed-expanded AB dot, with its blue result copied into alpha
                    if (alpha) unmodelled(fn, strf("stage %u's alpha-only DOTPRODUCT3", stage));
                    inputs = ab(arg(a1, false) | 0x40u, arg(a2, false) | 0x40u);
                    outputs = result << 4 | 0x82000u;
                    break;
                case 23:  // Xbox MULTIPLYADD: ARG0 + ARG1 × ARG2
                    inputs = ab(arg(ts(stage, base + 1), alpha), kOne) | arg(a1, alpha) << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                case 24: {  // Xbox LERP: ARG0 × ARG1 + (1 - ARG0) × ARG2
                    const uint32_t weight = arg(ts(stage, base + 1), alpha);
                    inputs = ab(weight, arg(a1, alpha)) | (weight ^ 0x20u) << 8 | arg(a2, alpha);
                    outputs = result << 8;
                    break;
                }
                default: unmodelled(fn, strf("stage %u's %s operation %u", stage, alpha ? "alpha" : "colour", op));
            }
            // A stage that reads a texture it hasn't got passes the current
            // colour (the diffuse at stage 0) through, its operation's
            // output kept, as the original's flush makes it (0x164220 gives
            // such an argument register -1, and 0x16468E, seeing A's byte
            // 0xFF, sets the inputs to current × 1). The texture unit itself
            // would read (0, 0, 0, 1): the front end's sky, a gradient drawn
            // with no texture, came out black.
            if (missing) inputs = ab((stage ? 12u : 4u) | (alpha ? 0x10u : 0u), kOne);
        };
        operation(false, cs.rgb_inputs[stage], cs.rgb_outputs[stage]);
        if (colour_op != 22) operation(true, cs.alpha_inputs[stage], cs.alpha_outputs[stage]);  // RGB DOTPRODUCT3 also writes alpha
        if (tex) {
            const uint32_t dims = (ld(c, tex + 12) >> 4) & 0xF, cube = ld(c, tex + 12) & 4;
            modes |= (cube ? 3u : dims == 3 ? 2u : 1u) << (5 * stage);  // CUBEMAP, PROJECT3D, PROJECT2D
        }
        ++stages;
    }
    if (!stages) {  // stage 0 disabled: the diffuse colour
        cs.rgb_inputs[0] = 4u << 24 | kOne << 16, cs.rgb_outputs[0] = 12u << 4;
        cs.alpha_inputs[0] = 0x14u << 24 | kOne << 16, cs.alpha_outputs[0] = 12u << 4;
        stages = 1;
    }
    cs.combiner_count = stages | 0x1000u;  // each stage its own C0 (all the texture factor)
    cs.texture_modes = modes;
    default_final_combiner(states, cs);  // as the original's flush sets it
    for (uint32_t i = 0; i < 8; ++i) color_to_float(rs(kRsTextureFactor), &fsu[(gfx::nv2a::kFsC0 + i) * 4]);
}

void absent_colour_registers(const rt::Context& c, Device& d, uint32_t vs) {
    const uint32_t flags = ld(c, vs + 4);
    auto put = [&](uint32_t reg, float value) {
        const float v[4] = {value, value, value, value};
        std::copy_n(v, 4, d.attribute_values[reg]);
        d.attributes_written |= 1u << reg;
    };
    if (!(flags & 0x400u)) put(3, 1.0f);
    if (!(flags & 0x800u)) put(4, 0.0f);
    if (!(flags & 0x1000u)) put(7, 1.0f);
    if (!(flags & 0x2000u)) put(8, 0.0f);
}

// The game's 3D and 2D (docs/graphics.md), told apart by the transform a
// draw's vertices are placed by: true for 2D laid out for the game's 4:3
// screen, false for a camera's 3D view.
//  - Pre-transformed vertices are screen pixels: 2D.
//  - An orthographic projection is 2D: Pure3D's type 2 (640×480 pixels) and
//    type 1 (the screen normalised: the GUI's sprites, the HUD's icons, the
//    race map).
//  - A perspective is a camera's view if it was built with an aspect a
//    camera was given (aspect.cpp: every camera SetFOV reaches is widened to
//    the picture), and 2D laid out in 3D if it was built for the game's 4:3
//    screen and no camera has that aspect: the GUI's text and signs through
//    its 90° perspective (0x102390, the display's 640/480) and the race
//    HUD's timer and money. At 4:3 the two are the same shape and nothing is
//    placed: a perspective is a view there, and in a texture.
// The fixed-function pipeline places by D3D's transforms, and its
// projection's aspect is _22/_11, as the projection builder (0x139F50) makes
// it from the camera's. A vertex program places by its own constants, which
// need not follow D3D's projection (one draws orthographic while D3D's
// projection is still a perspective): its position matrix is read instead,
// the aspect being its y row's length over its x row's, each without its
// part along the w row (an off-centre projection's), for a model placed
// without shear or uneven scaling. A program that doesn't place by one
// matrix (skinned models) is 3D. So is anything else, a projection of another
// form or a perspective of neither kind: drawn as the game gave it, and said
// once in the log. (It ended the game, at a matrix the console draws with.)
bool flat_layer(const rt::Context& c, const Device& d, bool passthrough, bool fixed_function, bool frame_buffer, const float* vsu) {
    if (passthrough) return true;
    FlatShape shape;
    float p[16] = {};
    if (fixed_function) {
        for (uint32_t k = 0; k < 16; ++k) p[k] = std::bit_cast<float>(ld(c, device_storage() + draw_fields().transforms + 64 * kTsProjection + 4 * k));
        shape = projection_shape(p);
    } else {
        const int* at = d.last_vs.position;  // (this draw's program's)
        if (!at || *at < 0) return false;
        std::copy_n(&vsu[size_t(*at) * 4], 16, p);
        shape = program_shape(p);
    }
    const float aspect = shape.aspect, horizontal_cotangent = shape.horizontal_cotangent;
    if (shape.form == FlatShape::Form::Other) {
        static bool said[2] = {};
        if (!std::exchange(said[fixed_function], true))
            qilin::log_error("qilin: a %s neither orthographic nor a perspective: such draws stay as the game gave them (swap %u; rows %g %g %g %g, %g %g %g %g, "
                             "%g %g %g %g, %g %g %g %g)\n",
                             fixed_function ? "projection" : "vertex program's matrix", d.swaps, double(p[0]), double(p[1]), double(p[2]), double(p[3]),
                             double(p[4]), double(p[5]), double(p[6]), double(p[7]), double(p[8]), double(p[9]), double(p[10]), double(p[11]),
                             double(p[12]), double(p[13]), double(p[14]), double(p[15]));
        return false;
    }
    if (shape.form == FlatShape::Form::Flat) return true;
    if (!frame_buffer) return false;
    if (is_hit_and_run_d3d()) {
        if (hud::gui_projection(horizontal_cotangent, aspect, ld(c, rs_slot(kRsZEnable)) != 0,
                                ld(c, rs_slot(kRsAlphaBlendEnable)) != 0)) return true;
        if (hit_and_run_camera_projection(horizontal_cotangent, aspect)) return false;
        const auto near = [aspect](float wanted) { return std::fabs(aspect - wanted) <= 1e-3f * wanted; };
        // Known native GUI projections only. An unrecognized world matrix
        // (skinning, shear or nonuniform scale) must retain its geometry.
        return std::fabs(horizontal_cotangent - 1.0f) <= 1e-3f &&
               (near(d.config.native_aspect) || near(float(d.width) / float(d.height)) || near(4.0f / 3.0f));
    }
    if (!(d.aspect > 4.0f / 3.0f + 1e-3f)) return false;
    const float screen_shape = float(d.width) / float(d.height);
    const bool camera = camera_aspect(aspect), screen = std::fabs(aspect - screen_shape) <= 1e-3f * screen_shape;
    // A camera can be widened to the screen's own 4:3 (two players side by
    // side, 16/15, on a 5:3 picture): the screen's is the one 90 degrees across.
    if (camera && screen) return std::fabs(horizontal_cotangent - 1.0f) <= 1e-3f;
    if (static bool said = false; !camera && !screen && !std::exchange(said, true))
        qilin::log_error("qilin: a %s perspective of aspect %g is neither a camera's nor the game's screen's: such draws stay as the game gave them (swap %u)\n",
                         fixed_function ? "fixed-function" : "vertex program's", double(aspect), d.swaps);
    return screen;
}

// Where a 2D draw lands in the frame buffer, across and down (the game's
// pixels): its vertices as given (pre-transformed, through c-96 and c-95) or
// through its position matrix and the viewport. Positions kept in the vertex
// arena are read from the guest's stream, from vertex `first` on. A draw laid
// out in 3D (the GUI's perspective) that reaches behind the eye goes past
// the screen's edges every way: it is across the whole frame (the front
// end's overhead wire), which stays as it is.
void flat_extent(const rt::Context& c, const Device& d, bool passthrough, const float* vsu, const Vertices& v,
                 uint32_t first, float* x0, float* x1, float* y0, float* y1, std::array<hud::Vertex, 4>* quad = nullptr) {
    // (Where it can't be told, too: placed by no one matrix, or no positions.)
    *x0 = *y0 = -INFINITY, *x1 = *y1 = INFINITY;
    const float* m = nullptr;
    if (!passthrough) {
        const int* at = d.last_vs.position;  // (this draw's program's)
        if (!at || *at < 0) return;
        m = &vsu[size_t(*at) * 4];  // the x row at m[0], the w row at m[12]
    }
    // (Told by the arena, not by v.attr[0], which keeps whatever the last
    // draw converted there: the draws' buffers are kept from draw to draw.)
    const bool in_arena = v.arena[0] != gfx::DrawCmd::kNoArena;
    if (!in_arena && (!(v.mask & 1) || v.attr[0].size() < ((v.constant & 1) ? 4 : size_t(v.count) * 4)))
        return;
    uint32_t stride = 0, at = 0, format = 0;
    if (in_arena) {  // as vertex_arrays reads attribute 0
        const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader), slot = attribute_slot(vs, 0);
        const uint32_t entry = g_d3d_addresses->streams + 12 * ld(c, slot);
        stride = ld(c, entry), format = ld(c, slot + 8);
        at = ld(c, ld(c, entry + 8) + 4) + ld(c, entry + 4) + stride * first + ld(c, slot + 4);
    }
    const float sx = passthrough ? vsu[0] : vsu[(96 - 38) * 4], ox = passthrough ? vsu[4] : vsu[(96 - 37) * 4];
    const float sy = passthrough ? vsu[1] : vsu[(96 - 38) * 4 + 1], oy = passthrough ? vsu[5] : vsu[(96 - 37) * 4 + 1];
    *x0 = *y0 = INFINITY, *x1 = *y1 = -INFINITY;
    for (uint32_t i = 0; i < v.count; ++i) {
        float q[4];
        const float* p = q;
        if (in_arena) rt::check(mem(c), at + stride * i, attribute_bytes(format), 0), convert_attribute(c.mem + at + stride * i, format, q);
        else p = &v.attr[0][(v.constant & 1) ? 0 : size_t(i) * 4];
        float x = p[0] * sx + ox, y = p[1] * sy + oy;
        if (m) {
            const float w = p[0] * m[12] + p[1] * m[13] + p[2] * m[14] + p[3] * m[15];
            if (!(w > 0)) {  // reaching behind the eye: past the screen's edges every way
                *x0 = *y0 = -INFINITY, *x1 = *y1 = INFINITY;
                return;
            }
            x = (p[0] * m[0] + p[1] * m[1] + p[2] * m[2] + p[3] * m[3]) * sx / w + ox;
            y = (p[0] * m[4] + p[1] * m[5] + p[2] * m[6] + p[3] * m[7]) * sy / w + oy;
        }
        *x0 = std::min(*x0, x), *x1 = std::max(*x1, x);
        *y0 = std::min(*y0, y), *y1 = std::max(*y1, y);
        if (quad && i < 4) (*quad)[i] = {x, y, v.attr[9][i * 4], v.attr[9][i * 4 + 1]};
    }
}

// The program memory's selected program as D3D's shadow of it holds it
// (LoadVertexShader and SetVertexShader, lifted, write it there): copied and
// hashed again only when its bytes differ.
const Device::VertexMicrocode& selected_microcode(rt::Context& c, Device& d, const char* fn) {
    const uint32_t dev = device_storage();
    const uint32_t start = program_start(c);
    if (start >= Device::kVertexSlots) unmodelled(fn, strf("a vertex program at slot %u", start));
    const uint32_t shadow = dev + draw_fields().vertex_program;
    if (uint64_t(shadow) + 16 * Device::kVertexSlots > c.mem_size) unmodelled(fn, "a vertex-program shadow outside guest memory");
    const uint32_t program_address = shadow + 16 * start, available = Device::kVertexSlots - start;
    auto& microcode = d.vertex_microcode;
    if (microcode.start != start ||
        std::memcmp(microcode.words.data() + 1, c.mem + program_address, size_t(microcode.slots) * 16) != 0) {
        uint32_t slots = 1;
        while (slots < available && !(ld(c, program_address + 16 * slots - 4) & 1)) ++slots;
        microcode.start = start;
        microcode.slots = slots;
        microcode.words[0] = 0x2078u | slots << 16;
        std::memcpy(microcode.words.data() + 1, c.mem + program_address, size_t(slots) * 16);
        microcode.hash = hash_bytes(reinterpret_cast<const uint8_t*>(microcode.words.data()), 4 + size_t(slots) * 16);
    }
    return microcode;
}

// The textures the stages sample, at every draw: each one's texture (made or
// updated as its memory has changed, stage_texture) and sampler.
struct StageBinding {
    const Device::CachedTexture* t[4] = {};
    uint32_t textures[4] = {};
    gfx::SamplerDesc samplers[4];
    uint8_t dims[4] = {};
    float scale[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};  // 1/size for linear textures, else 1
    // What the translation took from the textures: the same for another
    // draw's textures means the same translation.
    bool same_shape(const StageBinding& o) const {
        return std::memcmp(dims, o.dims, sizeof dims) == 0 && std::memcmp(scale, o.scale, sizeof scale) == 0;
    }
};
StageBinding bind_stage_textures(rt::Context& c, Device& d, const char* fn, uint32_t modes, uint32_t offscreen) {
    StageBinding b;
    const uint32_t dev = device_storage();
    // Every mode that samples its stage's texture: the projected ones,
    // the bump maps, the dependent reads and the dot-product lookups.
    constexpr uint32_t kSamples = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 6 | 1u << 7 | 1u << 9 | 1u << 11 | 1u << 12 | 1u << 13 | 1u << 14 | 1u << 15 | 1u << 16;
    for (uint32_t stage = 0; stage < 4; ++stage) {
        const uint32_t mode = modes >> (5 * stage) & 0x1F;
        const uint32_t tex = ld(c, dev + draw_fields().textures + 4 * stage);
        if (!tex || !(kSamples >> mode & 1)) continue;
        const TextureHeader header{ld(c, tex + 4), ld(c, tex + 12), ld(c, tex + 16)};
        const Device::CachedTexture* t = stage_texture_kept(d, header);
        if (!t) t = stage_texture(c, d, fn, header, stage, offscreen);
        b.t[stage] = t;
        b.dims[stage] = uint8_t(t->dims);
        b.textures[stage] = t->id;
        b.samplers[stage] = stage_sampler(c, d, fn, stage, t->linear, std::max(1u, header.format >> 16 & 0xF), t->level_shift);
        if (t->linear) {  // the hardware addresses linear textures in texels
            b.scale[stage][0] = 1.0f / float(t->width);
            b.scale[stage][1] = 1.0f / float(t->height);
            b.scale[stage][2] = 1.0f / float(t->depth);
        }
    }
    return b;
}

// A draw's state translated (translate_state): the vertex program chosen,
// the fixed-function program's format and lighting, the combiners and their
// uniforms, the fixed-function state, the textures bound. Not the vertex
// uniforms (made at every draw), nor anything of the vertices.
struct Translated {
    gfx::DrawCmd cmd;  // the state's fields (not the vertices, indices or uniforms)
    gfx::nv2a::CombinerSetup cs;
    std::vector<float> fsu;
    uint64_t fsu_id = 0;  // fsu's number (gfx::DrawCmd::fs_uniforms_id)
    FixedFunction ff;  // its program moved out
    bool passthrough = false, fixed_function = false;
    uint64_t vs_key = 0, fs_key = 0;
    Device::LastVs vs;
    const std::vector<uint32_t>* fs_code = nullptr;
    const gfx::nv2a::CombinerSetup* fs_made_from = nullptr;
    StageBinding binding;
};

// `offscreen`: what stage_texture takes for a texture drawn into (0 for the frame buffer).
void translate_state(rt::Context& c, Device& d, const char* fn, uint32_t prim, const Vertices& v, const RenderStates& rsv,
                     uint32_t offscreen, Translated& o) {
    const uint32_t dev = device_storage();
    gfx::DrawCmd& cmd = o.cmd;
    cmd = gfx::DrawCmd{};
    // The vertex program at the selected slot of the GPU's program memory,
    // or the fixed-function pipeline as one.
    const uint32_t vs_flags = ld(c, ld(c, dev + draw_fields().vertex_shader) + 4);
    const bool passthrough = vs_flags & 0x2;  // pre-transformed (XYZRHW) vertices
    const bool fixed_function = !has_vertex_program(vs_flags) && !passthrough;
    uint64_t vs_key = 0;
    std::optional<gfx::vsh::Program> prog;
    FixedFunction& ff = o.ff;  // the fixed-function program's key, format and lighting
    ff = FixedFunction{};
    auto vs_known = [&](uint64_t key) {
        if (d.last_vs.code && d.last_vs.key == key) return true;
        const auto it = d.shaders.find(key);
        return it != d.shaders.end() && !it->second.empty();
    };
    if (passthrough) {
        // The original's own program for these (0x15D690, in its state
        // flush): one of three in its image by the fog table mode, scaling by
        // c-96 and offsetting by c-95, which it loads with it (passthrough_constants).
        const uint32_t start = rsv[kRsFogTableMode] == 0 ? g_d3d_addresses->passthrough_no_fog :
                               (ld(c, device_flags()) & 0x2) ? g_d3d_addresses->passthrough_ortho : g_d3d_addresses->passthrough_perspective;
        if (!start) unmodelled(fn, "a passthrough vertex shader without verified microcode");
        const uint32_t dwords = early_device() ? road_rage_e3::kD3dPassthroughWords : start == g_d3d_addresses->passthrough_ortho ? 0x2Cu : 0x30u;
        vs_key = 0xF2F0000000000000ull ^ uint64_t(start) ^ (uint64_t(v.mask) << 40);
        if (!vs_known(vs_key)) {
            std::array<uint32_t, 1 + road_rage_e3::kD3dPassthroughWords> words;
            words[0] = 0x2078u | (dwords / 4) << 16;
            for (uint32_t i = 0; i < dwords; ++i) words[i + 1] = ld(c, start + 4 * i);
            std::string error;
            prog = gfx::vsh::decode(words.data(), 1 + dwords, &error);
            if (!prog) unmodelled(fn, "the passthrough program doesn't decode (" + error + ")");
        }
    } else if (fixed_function) {
        const uint64_t mask_bits = uint64_t(v.mask) << 40;
        ff = fixed_function_program(c, fn, prim == 1, rsv, [&](uint64_t key) { return vs_known(key ^ mask_bits); });
        vs_key = ff.key ^ mask_bits;
        if (!ff.program.code.empty()) prog = std::move(ff.program);  // else made already: d.vs_programs has it
    } else {
        // The program memory as D3D's shadow of it holds it (LoadVertexShader
        // and SetVertexShader, lifted, write it there).
        const Device::VertexMicrocode& microcode = selected_microcode(c, d, fn);
        vs_key = microcode.hash ^ (uint64_t(v.mask) << 40) ^ 1;
        if (!vs_known(vs_key)) {
            std::string error;
            prog = gfx::vsh::decode(microcode.words.data(), 1 + 4 * microcode.slots, &error);
            if (!prog) unmodelled(fn, "a vertex program that doesn't decode (" + error + ")");
        }
    }
    if (!d.last_vs.code || d.last_vs.key != vs_key) {
        if (prog && !passthrough) d.position_matrix[vs_key] = position_matrix_of(*prog), d.camera_matrix[vs_key] = camera_matrix_of(*prog);
        auto& code = d.shaders[vs_key];
        if (code.empty()) {
            try {
                code = d.renderer->vertex_shader(*prog, v.mask);
            } catch (const std::exception& e) {
                unmodelled(fn, e.what());
            }
            d.vs_programs[vs_key] = *prog;
        }
        const auto it = d.vs_programs.find(vs_key);
        const gfx::vsh::Program* program = it != d.vs_programs.end() ? &it->second : nullptr;
        const auto runs = d.constant_runs.try_emplace(vs_key);
        if (runs.second) runs.first->second = constant_runs(program);
        const auto position = d.position_matrix.find(vs_key);
        d.last_vs = {vs_key, &code, program, &runs.first->second, position != d.position_matrix.end() ? &position->second : nullptr};
    }
    o.vs = d.last_vs, o.vs_key = vs_key;

    // The register combiners as the render states hold them.
    gfx::nv2a::CombinerSetup& cs = o.cs;
    cs = {};
    for (uint32_t i = 0; i < 8; ++i) {
        cs.alpha_inputs[i] = rsv[i];
        cs.alpha_outputs[i] = rsv[kRsPsAlphaOutputs + i];
        cs.rgb_inputs[i] = rsv[kRsPsRgbInputs + i];
        cs.rgb_outputs[i] = rsv[kRsPsRgbOutputs + i];
    }
    cs.final_abcd = rsv[8], cs.final_efgh = rsv[9];
    cs.combiner_count = rsv[kRsPsCombinerCount];
    cs.texture_modes = rsv[kRsPsTextureModes];
    cs.input_texture = rsv[kRsPsInputTexture], cs.dot_mapping = rsv[kRsPsDotMapping], cs.compare_mode = rsv[kRsPsCompareMode];
    cs.alpha_func = rsv[kRsAlphaTestEnable] ? rsv[kRsAlphaFunc] : 0;

    std::vector<float>& fsu = o.fsu;
    fsu.assign(gfx::nv2a::kFsUniformVec4s * 4, 0.0f);
    const bool fixed_pixels = !ld(c, dev + draw_fields().pixel_shader);  // no pixel shader: the texture-stage operations
    if (fixed_pixels) {
        fixed_function_combiners(c, fn, rsv, cs, fsu);
        cs.alpha_func = rsv[kRsAlphaTestEnable] ? rsv[kRsAlphaFunc] : 0;
    } else if (!ld(c, dev + draw_fields().pixel_shader + 4)) {
        default_final_combiner(rsv, cs);  // as the original's flush: fog and specular for shaders without one
    }
    if (cs.alpha_func && is_hit_and_run_d3d() &&
        hud::plain_fade(cs.texture_modes, rsv[kRsAlphaBlendEnable] && rsv[kRsSrcBlend] == 0x302 && rsv[kRsDestBlend] == 0x303,
                        rsv[kRsZFunc] == 0x207, rsv[kRsZWriteEnable]))
        cs.alpha_func = 0;
    const FogUnit fog = fog_unit(c, rsv);
    cs.fog_mode = fog.mode;
    cs.point_sprite = prim == 1 && rsv[kRsPointSpriteEnable];
    // D3DTSS_ALPHAKILL (state 0xB, as the stage states' numbering above): a
    // texel of alpha 0 in such a stage isn't drawn (gfx/nv2a_ps.cpp).
    for (uint32_t stage = 0; stage < 4; ++stage)
        if (ld(c, ts_slot(stage, 0xB))) cs.alpha_kill |= 1u << stage;
    // States nothing here models, said once if a draw meets one away from
    // its default (as GBTGhoulies' 18ff9f9 does).
    for (const uint32_t fill : {rsv[kRsFillMode], rsv[kRsBackFillMode]})
        if (fill && fill != 0x1B02u) notice_once(d, "point or wireframe fill (D3DRS_FILLMODE, D3DRS_BACKFILLMODE: drawn solid)");
    if (rsv[kRsLogicOp]) notice_once(d, "a logic op (D3DRS_LOGICOP: blended as without)");
    for (uint32_t stage = 0; stage < 4; ++stage) {
        if (!(cs.texture_modes >> (5 * stage) & 0x1F)) continue;
        if (ld(c, ts_slot(stage, 0x9))) notice_once(d, "colour keys (D3DTSS_COLORKEYOP: texels kept)");
        if (ld(c, ts_slot(stage, 0xA))) notice_once(d, "signed texture channels (D3DTSS_COLORSIGN: read unsigned)");
    }
    // Two-sided lighting: the GPU colours triangles facing away with the
    // back colours, its front being D3DRS_FRONTFACE's winding on screen
    // (0x900 clockwise). The pipeline's front face is clockwise unless
    // D3DCULL_CW culls clockwise ones (see the cull mode below).
    // Unwritten back colours retain the vertex result defaults (0,0,0,1),
    // already supplied by the vertex translator, including masked writes.
    if (rsv[kRsTwoSidedLighting]) {
        const bool pipeline_front_cw = rsv[kRsCullMode] != 0x900, game_front_cw = rsv[kRsFrontFace] != 0x901;
        cs.two_sided = pipeline_front_cw == game_front_cw ? 1 : 2;
    }
    fsu[gfx::nv2a::kFsFogParams * 4 + 0] = fog.p0;
    fsu[gfx::nv2a::kFsFogParams * 4 + 1] = fog.p1;
    for (uint32_t stage = 0; stage < 4; ++stage) {
        const uint32_t mode = cs.texture_modes >> (5 * stage) & 0x1F;
        // The bump-environment matrix and luminance terms, from the table
        // entries of the stage D3D pushed them for: the stage itself under a
        // pixel shader, else the one before (as D3D's texture-state flush does).
        if (stage && (mode == 6 || mode == 7)) {
            const uint32_t from = fixed_pixels ? stage - 1 : stage;
            auto tsf = [&](uint32_t i) { return std::bit_cast<float>(ld(c, ts_slot(from, i))); };
            // The XDK numbers them MAT00, MAT01, MAT11, MAT10 (22-25, the
            // order D3D pushes them to the GPU); the shader takes M00, M01,
            // M10, M11 (GBTGhoulies' 18ff9f9, from its game's own setter).
            constexpr uint32_t kOrder[4] = {0, 1, 3, 2};
            for (uint32_t k = 0; k < 4; ++k) fsu[(gfx::nv2a::kFsBumpMat + stage) * 4 + k] = tsf(kTsBumpEnvMat00 + kOrder[k]);
            fsu[(gfx::nv2a::kFsBumpLum + stage) * 4 + 0] = tsf(kTsBumpEnvLScale);
            fsu[(gfx::nv2a::kFsBumpLum + stage) * 4 + 1] = tsf(kTsBumpEnvLOffset);
        }
    }
    // The stages' textures (bind_stage_textures): their dimensions in the
    // setup, the texel scales of linear ones in the uniforms.
    o.binding = bind_stage_textures(c, d, fn, cs.texture_modes, offscreen);
    for (uint32_t stage = 0; stage < 4; ++stage) {
        cs.texture_dims[stage] = o.binding.dims[stage];
        for (uint32_t k = 0; k < 3; ++k) fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + k] = o.binding.scale[stage][k];
    }
    const Device::RecentFs* fs = nullptr;
    for (const Device::RecentFs& r : d.recent_fs)
        if (r.code && r.setup == cs) {
            fs = &r;
            break;
        }
    if (!fs) {
        if (const char* why = gfx::nv2a::combiners_unsupported(cs)) {
            std::string formats;
            for (uint32_t stage = 0; stage < 4; ++stage)
                if (const uint32_t tex = ld(c, dev + draw_fields().textures + 4 * stage))
                    formats += strf(" t%u format %#x size %08X data %08X;", stage, ld(c, tex + 12), ld(c, tex + 16), ld(c, tex + 4));
            unmodelled(fn, std::string(why) + formats);
        }
        const uint64_t key = cs.hash() ^ 2;
        auto& code = d.shaders[key];
        if (code.empty()) code = d.renderer->fragment_shader(cs), d.fs_setups[key] = cs;
        const auto it = d.fs_setups.find(key);
        Device::RecentFs& r = d.recent_fs[d.recent_fs_next];
        d.recent_fs_next = (d.recent_fs_next + 1) % uint32_t(d.recent_fs.size());
        r.setup = cs, r.key = key, r.code = &code;
        r.made_from = it != d.fs_setups.end() ? &it->second : nullptr;
        fs = &r;
    }
    o.fs_key = fs->key, o.fs_code = fs->code, o.fs_made_from = fs->made_from;
    if (!fixed_pixels) {
        for (uint32_t i = 0; i < 8; ++i) {
            color_to_float(rsv[kRsPsConstant0 + i], &fsu[(gfx::nv2a::kFsC0 + i) * 4]);
            color_to_float(rsv[kRsPsConstant1 + i], &fsu[(gfx::nv2a::kFsC1 + i) * 4]);
        }
        color_to_float(rsv[kRsPsFinalC0], &fsu[gfx::nv2a::kFsFinalC0 * 4]);
        color_to_float(rsv[kRsPsFinalC1], &fsu[gfx::nv2a::kFsFinalC1 * 4]);
    }
    color_to_float(rsv[kRsFogColor], &fsu[gfx::nv2a::kFsFogColor * 4]);
    fsu[gfx::nv2a::kFsAlphaRef * 4] = float(rsv[kRsAlphaRef] & 0xFF);

    // Fixed-function state.
    cmd.blend = rsv[kRsAlphaBlendEnable];
    if (cmd.blend) {
        cmd.src_color = cmd.src_alpha = blend_factor(fn, rsv[kRsSrcBlend]);
        cmd.dst_color = cmd.dst_alpha = blend_factor(fn, rsv[kRsDestBlend]);
        cmd.color_op = cmd.alpha_op = blend_op(fn, rsv[kRsBlendOp]);
    }
    color_to_float(rsv[kRsBlendColor], cmd.blend_constant);
    const uint32_t cw = rsv[kRsColorWriteEnable];
    cmd.write_mask = uint8_t((cw >> 16 & 1) | (cw >> 8 & 1) << 1 | (cw & 1) << 2 | (cw >> 24 & 1) << 3);
    const uint32_t zenable = rsv[kRsZEnable];
    if (zenable == 2) notice_once(d, "w-buffering (D3DZB_USEW, drawn as z)");
    cmd.depth_test = zenable != 0;
    cmd.depth_write = zenable != 0 && rsv[kRsZWriteEnable];
    cmd.depth_compare = compare(fn, rsv[kRsZFunc]);
    cmd.stencil_test = rsv[kRsStencilEnable];
    if (cmd.stencil_test) {
        cmd.stencil_compare = compare(fn, rsv[kRsStencilFunc]);
        cmd.stencil_fail = stencil_op(fn, rsv[kRsStencilFail]);
        cmd.stencil_depth_fail = stencil_op(fn, rsv[kRsStencilZFail]);
        cmd.stencil_pass = stencil_op(fn, rsv[kRsStencilPass]);
        cmd.stencil_ref = uint8_t(rsv[kRsStencilRef]);
        cmd.stencil_read_mask = uint8_t(rsv[kRsStencilMask]);
        cmd.stencil_write_mask = uint8_t(rsv[kRsStencilWriteMask]);
    }
    const uint32_t cull = rsv[kRsCullMode];
    // D3D's cull modes name the winding culled as it appears on screen:
    // D3DCULL_CW culls clockwise triangles, D3DCULL_CCW counter-clockwise
    // ones (as the sister recomps found it).
    // D3DRS_ZBIAS, as SetRenderState_ZBias (0x15A520) gives the GPU: a
    // polygon offset of factor -ZBias/4 and units -ZBias (toward the eye
    // for a positive bias), for points, lines and fills alike.
    if (const int32_t zbias = int32_t(rsv[kRsZBias])) {
        cmd.depth_bias = -float(zbias);
        cmd.depth_slope = -float(zbias) * 0.25f;
    }
    // D3DRS_LINEWIDTH, as SetRenderState_LineWidth (0x15A430) gives the
    // GPU: the width times the supersampling scale, in eighths of a pixel
    // up to 63.875. The renderer draws at the guest's resolution, so the
    // width as set.
    if (prim >= 2 && prim <= 4) {
        cmd.line_width = std::clamp(std::bit_cast<float>(rsv[kRsLineWidth]), 0.0f, 63.875f);
        if (cmd.line_width > 1 && !d.renderer->wide_lines()) notice_once(d, "lines wider than a pixel (this GPU draws only thin lines)");
    }
    cmd.cull = cull == 0x900 ? gfx::Cull::Clockwise : cull == 0x901 ? gfx::Cull::CounterClockwise : gfx::Cull::None;
    // The viewport's rectangle bounds what's drawn.
    const auto view = drawn_viewport(c, dev);
    cmd.scissor.x = int32_t(view[0]), cmd.scissor.y = int32_t(view[1]);
    cmd.scissor.w = view[2], cmd.scissor.h = view[3];
    o.passthrough = passthrough, o.fixed_function = fixed_function;
    static std::atomic<uint64_t> blocks{0};  // (never one number twice, whichever the device or thread)
    o.fsu_id = blocks.fetch_add(1, std::memory_order_relaxed) + 1;
}

// Everything translate_state reads, compared whole: the render states and
// the texture-stage states (as the draw read them, and where they are), the
// device's shader, viewport and flags words, the vertex shader's flags and
// a fixed-function declaration's formats, which stages have a texture (not
// which, nor its format: the textures are bound at every draw, and what the
// translation took from them, their dimensions and linear ones' sizes, is
// compared then: StageBinding::same_shape), the enabled
// lights and their types, the selected program's hash, the primitive and
// the vertex inputs. An earlier draw's translation is this draw's when
// they're the same (StateCache).
struct StateWords {
    uint32_t vs[3], vs_flags, declaration[16], pixel_shader[2], flags, viewport[4], textures[4];
    uint32_t frame[2];  // the frame buffer's size, which the viewport as drawn goes by (drawn_viewport)
    uint32_t lights[kMaxActiveLights][2];
    uint32_t prim, mask;
    uint64_t program;
};
struct StateInputs {
    RenderStates render_states;
    uint8_t texture_states[4 * 32 * 4];
    StateWords words;
};
static_assert(std::is_trivially_copyable_v<StateWords> && sizeof(StateWords) % 8 == 0);
void state_words(rt::Context& c, Device& d, const char* fn, uint32_t prim, uint32_t mask, const RenderStates& rsv, StateWords& in) {
    std::memset(&in, 0, sizeof in);
    const uint32_t dev = device_storage();
    for (uint32_t k = 0; k < 2; ++k) in.vs[k] = ld(c, dev + draw_fields().vertex_shader + 4 * k);
    in.vs[2] = program_start(c);
    in.vs_flags = ld(c, in.vs[0] + 4);
    const bool passthrough = in.vs_flags & 0x2, fixed_function = !has_vertex_program(in.vs_flags) && !passthrough;
    if (fixed_function && (in.vs[1] & 1u))  // a declaration (vertex_format): its attributes' formats
        for (const VertexAttributes attributes = vertex_attributes(c, in.vs[0]); uint32_t& format : in.declaration)
            format = attributes[4 * size_t(&format - in.declaration) + 2];
    in.pixel_shader[0] = ld(c, dev + draw_fields().pixel_shader), in.pixel_shader[1] = ld(c, dev + draw_fields().pixel_shader + 4);
    in.flags = ld(c, device_flags());
    for (uint32_t k = 0; k < 4; ++k) in.viewport[k] = ld(c, dev + boot_fields().viewport + 4 * k);
    for (uint32_t stage = 0; stage < 4; ++stage)
        in.textures[stage] = ld(c, dev + draw_fields().textures + 4 * stage) != 0;
    if (fixed_function && rsv[kRsLighting]) {
        const auto records = enabled_light_records(c);
        for (size_t k = 0; k < records.size(); ++k)
            if (records[k]) in.lights[k][0] = records[k], in.lights[k][1] = ld(c, records[k]);
    }
    in.frame[0] = d.width, in.frame[1] = d.height;
    in.prim = prim, in.mask = mask;
    if (!passthrough && !fixed_function) in.program = selected_microcode(c, d, fn).hash;
}
// QILIN_CHECK_STATE_CACHE=1: each draw whose translation is an earlier
// draw's translated again too, any difference reported.
bool check_state_cache() {
    static const bool on = std::getenv("QILIN_CHECK_STATE_CACHE") != nullptr;
    return on;
}
// The translations of the last states drawn with: a frame goes from one
// material to the next and back, and in a race only two draws in five have
// the state of the draw just before. Found by a hash of the inputs, then
// compared whole, as the draw before's is.
struct StateCache {
    static constexpr size_t kSets = 32, kWays = 4;
    struct Entry {
        uint64_t hash = 0;  // of `in`
        StateInputs in;
        Translated tr;
        Entry* next = nullptr;  // the one that came after it the last time
    };
    uint64_t device = 0;             // the Device it is for (Device::serial): entries point into its shaders
    Entry* last = nullptr;           // the draw before's
    std::array<std::unique_ptr<Entry>, kSets * kWays> entries;
    std::array<uint8_t, kSets> next{};  // each set's entry to give up
    uint64_t hits = 0, misses = 0, again = 0, checked = 0, differed = 0;  // again: hits not the draw before's
};
StateCache& state_cache(const Device& d) {
    thread_local StateCache cache;
    if (cache.device != d.serial) {
        cache.last = nullptr, cache.device = d.serial;
        for (auto& e : cache.entries) e.reset();
    }
    return cache;
}
void compare_translations(const Device& d, const char* fn, StateCache& sc, const Translated& a, const Translated& fresh) {
    const gfx::DrawCmd &x = a.cmd, &y = fresh.cmd;
    std::string what;
    auto differs = [&](bool same, const char* name) { if (!same) what += std::string(what.empty() ? "" : ", ") + name; };
    differs(a.vs_key == fresh.vs_key && a.fs_key == fresh.fs_key && a.vs.code == fresh.vs.code && a.fs_code == fresh.fs_code &&
                a.vs.program == fresh.vs.program && a.vs.runs == fresh.vs.runs && a.fs_made_from == fresh.fs_made_from, "shaders");
    differs(a.cs == fresh.cs, "combiners");
    differs(a.fsu.size() == fresh.fsu.size() && std::memcmp(a.fsu.data(), fresh.fsu.data(), a.fsu.size() * 4) == 0, "pixel uniforms");
    differs(a.passthrough == fresh.passthrough && a.fixed_function == fresh.fixed_function, "vertex program kind");
    differs(a.ff.key == fresh.ff.key && a.ff.fvf == fresh.ff.fvf && a.ff.lit.on == fresh.ff.lit.on && a.ff.lit.active_count == fresh.ff.lit.active_count,
            "fixed-function program");
    differs(x.blend == y.blend && x.src_color == y.src_color && x.dst_color == y.dst_color && x.src_alpha == y.src_alpha && x.dst_alpha == y.dst_alpha &&
                x.color_op == y.color_op && x.alpha_op == y.alpha_op && x.write_mask == y.write_mask &&
                std::memcmp(x.blend_constant, y.blend_constant, sizeof x.blend_constant) == 0, "blending");
    differs(std::bit_cast<uint32_t>(x.depth_bias) == std::bit_cast<uint32_t>(y.depth_bias) &&
                std::bit_cast<uint32_t>(x.depth_slope) == std::bit_cast<uint32_t>(y.depth_slope) &&
                std::bit_cast<uint32_t>(x.line_width) == std::bit_cast<uint32_t>(y.line_width), "bias or line width");
    differs(x.depth_test == y.depth_test && x.depth_write == y.depth_write && x.depth_compare == y.depth_compare && x.stencil_test == y.stencil_test &&
                x.stencil_compare == y.stencil_compare && x.stencil_fail == y.stencil_fail && x.stencil_depth_fail == y.stencil_depth_fail &&
                x.stencil_pass == y.stencil_pass && x.stencil_ref == y.stencil_ref && x.stencil_read_mask == y.stencil_read_mask &&
                x.stencil_write_mask == y.stencil_write_mask, "depth or stencil");
    differs(x.cull == y.cull && x.scissor.x == y.scissor.x && x.scissor.y == y.scissor.y && x.scissor.w == y.scissor.w && x.scissor.h == y.scissor.h,
            "cull or scissor");
    bool textures = true;
    for (uint32_t k = 0; k < 4; ++k)
        textures = textures && a.binding.textures[k] == fresh.binding.textures[k] && a.binding.samplers[k] == fresh.binding.samplers[k] &&
                   a.binding.t[k] == fresh.binding.t[k];
    differs(textures, "textures or samplers");
    ++sc.checked;
    if (what.empty()) return;
    if (++sc.differed <= 20)
        qilin::log_error("qilin: state cache: draw %llu of frame %u (%s) kept a translation that differs in %s\n",
                     (unsigned long long)(sc.hits + sc.misses), d.swaps, fn, what.c_str());
}

// A draw, as the original's state flush leaves the GPU, into the renderer
// (`first`: the vertex its vertices start at, base vertex included).
// `raw`: an indexed draw's 16-bit indices where they are in guest memory,
// for primitives Vulkan draws as they are (seq is then unused).
struct RawIndices {
    const uint8_t* at = nullptr;
    uint32_t count = 0;
    int32_t base_vertex = 0;  // added to each
};
// FSR 3's scene ends (Renderer::end_scene): with the reprojection and the
// lens, from the projection most of this frame's 3D draws used and last frame's.
void end_fsr3_scene(Device& d) {
    d.scene.ended = true;
    const Device::Scene::Seen* now = nullptr;
    for (const auto& [key, seen] : d.scene.cameras)
        if (!now || seen.draws > now->draws) now = &seen;
    scene_motion::Camera cam;
    if (now && d.scene.had) cam = scene_motion::find_camera(d.scene.before, now->screen, now->clip, d.scene.width, d.scene.height);
    d.scene.had = now != nullptr;
    if (now) d.scene.before = now->screen;
    gfx::Renderer::SceneEnd e;
    e.camera = cam.found;
    e.cut = cam.cut;
    std::copy(cam.reproject.begin(), cam.reproject.end(), e.reproject);
    e.fov_y = cam.fov_y, e.near_plane = cam.near_plane, e.far_plane = cam.far_plane;
    static const bool trace = std::getenv("QILIN_FSR3_TRACE") != nullptr;
    if (trace)
        qilin::log_error("qilin: FSR 3 frame %u: %zu camera matrices, the most drawn %u times%s%s; fov %.1f, planes %.2f to %.0f; %u draws moved on their own\n",
                     d.swaps, d.scene.cameras.size(), now ? now->draws : 0u, cam.found ? "" : ", no motion", cam.cut ? ", a cut" : "",
                     double(cam.fov_y) * 57.29578, double(cam.near_plane), double(cam.far_plane), d.scene.moved);
    d.renderer->end_scene(e);
}

// FSR 3, at a Swap: the scene ended if the HUD didn't end it.
void next_fsr3_frame(Device& d) {
    if (d.picture.fsr3 && d.scene.drawn && !d.scene.ended) end_fsr3_scene(d);
    if (!d.scene.drawn) d.scene.had = false;
    d.scene.cameras.clear();
    d.scene.occurrences.clear();
    d.scene.moved = 0;
    if (d.swaps >= d.scene.swept + 600) {  // the draws not seen lately forgotten
        d.scene.swept = d.swaps;
        std::erase_if(d.scene.objects, [&](const auto& e) { return e.second.swap + 2 < d.swaps; });
    }
    d.scene.drawn = d.scene.ended = false;
}

void issue_draw(rt::Context& c, Device& d, const char* fn, uint32_t prim, Vertices& v, std::vector<uint32_t>& seq, bool indexed,
                uint32_t first, const RawIndices& raw = {}, bool immediate = false) {
    if (!early_device()) st(c, device_storage() + kDevFlags, ld(c, device_storage() + kDevFlags) | 0x800u);
    if (!v.count) return;
    d.frame_drew = true;
    ++d.draws;
    // An attribute the vertices don't have reads the GPU's register for it.
    // SetVertexShader with an FVF sets the colour ones its vertices lack: the diffuse and
    // back diffuse (v3, v7) white, the specular and back specular (v4, v8)
    // black (the shader object's flags 0x400, 0x800, 0x1000 and 0x2000
    // say which the vertices have). They stay so until set again.
    if (!immediate) {
        const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader);
        if (!has_vertex_program(ld(c, vs + 4))) absent_colour_registers(c, d, vs);
        for (uint32_t n = 0; n < 16; ++n) {
            if ((v.mask & (1u << n)) || !(d.attributes_written & (1u << n))) continue;
            v.mask |= 1u << n;
            static const bool off = [] { const char* e = std::getenv("QILIN_NO_VERTEX_CACHE"); return e && *e == '1'; }();
            if (off) {
                v.attr[n].resize(size_t(v.count) * 4);
                for (uint32_t i = 0; i < v.count; ++i) std::copy_n(d.attribute_values[n], 4, &v.attr[n][size_t(i) * 4]);
                continue;
            }
            v.attr[n].assign(d.attribute_values[n], d.attribute_values[n] + 4);  // one value, for every vertex
            v.constant |= 1u << n;
        }
    }
    const uint32_t dev = device_storage();
    RenderStates in_order;
    const RenderStates& rsv = read_render_states(c, in_order);

    // The back buffer, or a texture the game renders into.
    const auto [target_w, target_h] = apply_target(c, d, fn);
    const uint32_t drawn_into = ld(c, dev + boot_fields().render_target);
    const bool frame_buffer = frame_buffer_index(c, d, drawn_into) >= 0;
    note_hit_and_run_minimap(c, d, target_w, target_h);
    hud::Rect viewport{};
    if (frame_buffer && is_road_rage_d3d()) {
        const uint32_t vp = dev + boot_fields().viewport;
        const float vx = float(ld(c, vp)), vy = float(ld(c, vp + 4));
        viewport = {vx, vx + float(ld(c, vp + 8)), vy, vy + float(ld(c, vp + 12))};
        if (d.split_now == hud::Split::None) d.split_now = hud::split_of(viewport, float(target_w), float(target_h));
        // The page after a head-to-head: the last frame's split was the race's,
        // and with it its "Loading..." was placed at the side, as the HUD is,
        // for one frame.
        if (d.split_now == hud::Split::None && d.split_before != hud::Split::None &&
            (road_rage_context(c) & kRoadRageFrontEnd) && !(road_rage_context(c) & kRoadRageInGame))
            d.split_before = hud::Split::None, d.race_before = false;
    }

    // The draw's state, translated (translate_state): an earlier draw's
    // translation when all it is made from is as it was then (StateInputs;
    // a run of draws of one material, one car's parts, or a material come
    // back to), else made again, as GBTGhoulies' cbac697 has it. The textures
    // are bound at every draw: they are the same kind as before, but not
    // necessarily the same, and their memory is tracked on its own.
    const uint32_t offscreen = frame_buffer ? 0 : drawn_into;
    StateCache& sc = state_cache(d);
    StateWords words;
    state_words(c, d, fn, prim, v.mask, rsv, words);
    const uint32_t texture_states = g_d3d_addresses->texture_states;
    rt::check(mem(c), texture_states, sizeof(StateInputs::texture_states), 0);
    const uint8_t* stage_states = c.mem + texture_states;
    // Bound once: the same inputs have the same texture modes, so another
    // entry of these inputs is told by the textures' shapes alone.
    std::optional<StageBinding> bound;
    const auto matches = [&](StateCache::Entry& e) {
        if (std::memcmp(&e.in.words, &words, sizeof words) != 0 || std::memcmp(e.in.render_states, rsv, sizeof rsv) != 0 ||
            std::memcmp(e.in.texture_states, stage_states, sizeof e.in.texture_states) != 0)
            return false;
        if (!bound) bound = bind_stage_textures(c, d, fn, e.tr.cs.texture_modes, offscreen);
        if (!bound->same_shape(e.tr.binding)) return false;
        e.tr.binding = *bound;
        return true;
    };
    StateCache::Entry* const before = sc.last;
    bool hit = before && matches(*before);
    // A frame draws its materials in the last one's order: the one that came
    // next then is tried before anything is hashed.
    if (!hit && before && before->next && before->next != before && matches(*before->next)) hit = true, sc.last = before->next, ++sc.again;
    if (!hit) {
        uint64_t hash = hash_bytes(reinterpret_cast<const uint8_t*>(&words), sizeof words);
        hash = hash_bytes(reinterpret_cast<const uint8_t*>(rsv), sizeof rsv, hash);
        hash = hash_bytes(stage_states, sizeof(StateInputs::texture_states), hash);
        const size_t set = size_t(hash >> 32) % StateCache::kSets;
        for (size_t way = 0; way < StateCache::kWays && !hit; ++way) {
            StateCache::Entry* e = sc.entries[set * StateCache::kWays + way].get();
            hit = e && e != before && e->hash == hash && matches(*e);
            if (hit) sc.last = e, ++sc.again;
        }
        if (!hit) {
            auto& given_up = sc.entries[set * StateCache::kWays + sc.next[set]];
            sc.next[set] = uint8_t((sc.next[set] + 1) % StateCache::kWays);
            if (!given_up) given_up = std::make_unique<StateCache::Entry>();
            StateCache::Entry& e = *given_up;
            sc.last = nullptr;  // (until it's whole: a translation may stop the runtime)
            e.hash = hash;
            translate_state(c, d, fn, prim, v, rsv, offscreen, e.tr);
            std::memcpy(e.in.render_states, rsv, sizeof rsv);
            std::memcpy(e.in.texture_states, stage_states, sizeof e.in.texture_states);
            std::memcpy(&e.in.words, &words, sizeof words);
            sc.last = &e;
        }
        if (before) before->next = sc.last;
    }
    if (hit) {
        ++sc.hits;
        if (check_state_cache()) {
            Translated fresh;
            translate_state(c, d, fn, prim, v, rsv, offscreen, fresh);
            compare_translations(d, fn, sc, sc.last->tr, fresh);
        }
    } else {
        ++sc.misses;
    }
    static const bool stats = std::getenv("QILIN_DRAW_STATS") != nullptr;
    if (stats && (sc.hits + sc.misses) % 100000 == 0)
        qilin::log_error("qilin: state cache: %llu draws, %.1f%% translated as the one before, %.1f%% as an earlier one%s\n",
                     (unsigned long long)(sc.hits + sc.misses), 100.0 * double(sc.hits - sc.again) / double(sc.hits + sc.misses),
                     100.0 * double(sc.again) / double(sc.hits + sc.misses),
                     check_state_cache() ? strf(" (%llu checked, %llu differed)", (unsigned long long)sc.checked, (unsigned long long)sc.differed).c_str() : "");
    const Translated& tr = sc.last->tr;
    gfx::DrawCmd cmd = tr.cmd;
    for (uint32_t stage = 0; stage < 4; ++stage) cmd.textures[stage] = tr.binding.textures[stage], cmd.samplers[stage] = tr.binding.samplers[stage];
    const bool passthrough = tr.passthrough, fixed_function = tr.fixed_function;
    const uint64_t vs_key = tr.vs_key, fs_key = tr.fs_key;
    d.last_vs = tr.vs;
    const std::vector<uint32_t>& vs_code = *tr.vs.code;
    const std::vector<uint32_t>& fs_code = *tr.fs_code;
    const gfx::nv2a::CombinerSetup& cs = tr.cs;
    const FixedFunction& ff = tr.ff;
    const std::vector<float>& fsu = tr.fsu;
    const Device::CachedTexture* hud_texture = tr.binding.t[0];

    // Vertex constants, with the viewport's and the renderer's own.
    thread_local std::vector<float> vsu;
    vsu.resize(gfx::nv2a::kVsUniformVec4s * 4);
    // The program's: D3D's shadow of the constant registers (written by
    // SetVertexShaderConstant, lifted, as it gives them to the GPU); the
    // renderer's own after them start at zero. Only the vec4s the program
    // reads are copied (the renderer compares and draws with no others, and
    // the 3 KB a draw were a fifth of issue_draw's time); the rest keep
    // whatever an earlier draw left. Tracing copies them all (it logs some).
    const uint8_t* shadow = c.mem + vertex_constant_shadow(fn, dev);
    if (trace_draws(d)) {
        std::memcpy(vsu.data(), shadow, size_t(gfx::nv2a::kVsConstants) * 16);
    } else {
        for (const auto& [from, count] : *d.last_vs.runs)
            std::memcpy(&vsu[size_t(from) * 4], shadow + size_t(from) * 16, size_t(count) * 16);
    }
    std::fill(vsu.begin() + gfx::nv2a::kVsConstants * 4, vsu.end(), 0.0f);
    if (passthrough) passthrough_constants(c, vsu.data());  // c-96, c-95
    viewport_constants(c, &vsu[58 * 4], &vsu[59 * 4]);  // c-38, c-37
    if (fixed_function) {
        composite_constants(c, d.composite, vsu.data());  // c0-c3, and the model view in c4-c7
        texture_transform_constants(c, ff, &vsu[10 * 4]);
        if (ff.lit.on) lighting_constants(c, ff.lit, rsv, vsu.data());
    }
    if (prim == 1) {
        // The point size's constants (fixed_function_program): c8 the
        // attenuation (C, B, 0, A), c9 (viewport height × size, or the size,
        // minimum, maximum, 0); the screen uniform's w the size for programs
        // that don't write oPts.
        auto rf = [&](uint32_t i) { return std::bit_cast<float>(rsv[i]); };
        const float vh = float(ld(c, dev + boot_fields().viewport + 12));
        const float scale = rsv[kRsPointScaleEnable] ? vh : 1.0f;
        const float c8[4] = {rf(kRsPointScaleC), rf(kRsPointScaleB), 0.0f, rf(kRsPointScaleA)};
        const float c9[4] = {scale * rf(kRsPointSize), rf(kRsPointSizeMin), std::min(rf(kRsPointSizeMax), 63.875f), 0.0f};
        if (fixed_function) std::copy_n(c8, 4, &vsu[8 * 4]), std::copy_n(c9, 4, &vsu[9 * 4]);
        vsu[gfx::nv2a::kVsScreen * 4 + 3] = rf(kRsPointSize);
    }
    const float zscale = std::bit_cast<float>(ld(c, dev + draw_fields().z_scale));
    // ZBias's units are steps of the game's depth buffer (its depth scale:
    // 65535 for D16, 16777215 for D24S8); the renderer's depth buffer is
    // always 24 bits or float, where a unit is a 2^24th of the range. Over a
    // D16 buffer the bias was 256 times too small, and decals and projected
    // shadows fought the surfaces under them.
    if (cmd.depth_bias != 0 && zscale > 0 && std::isfinite(zscale)) cmd.depth_bias *= 16777216.0f / zscale;
    vsu[gfx::nv2a::kVsScreen * 4 + 0] = 2.0f / float(target_w);
    vsu[gfx::nv2a::kVsScreen * 4 + 1] = 2.0f / float(target_h);
    vsu[gfx::nv2a::kVsScreen * 4 + 2] = zscale > 0 ? 1.0f / zscale : 1.0f;
    vsu[gfx::nv2a::kVsPixels * 4] = float(d.renderer->resolution_scale_y());
    vsu[gfx::nv2a::kVsPixels * 4 + 1] = 1.0f;  // the HUD's squeeze across, and the x it's about (flat_overlay)
    vsu[gfx::nv2a::kVsPixels * 4 + 2] = 0.0f;
    Squeeze inset;  // the race's map, whole (inset_squeeze)
    const bool in_inset = (!g_d3d_addresses->newer_device || is_hit_and_run_d3d()) &&
                          inset_squeeze(c, d, target_w, target_h, &inset);
    if (in_inset) vsu[gfx::nv2a::kVsPixels * 4 + 1] = inset.k, vsu[gfx::nv2a::kVsPixels * 4 + 2] = inset.about;
    if (in_inset && fixed_function && is_hit_and_run_d3d() && std::fabs(inset.k - 1) > 1e-3f) {
        const auto& projection = d.composite.projection;
        const float x = projection[0], y = projection[5];
        // The map's square camera was widened like the main camera. Restore
        // its square projection before transforming the whole inset. This
        // also keeps the map's depth mask against its frame and viewport.
        if (projection[11] == 1 && projection[15] == 0 && y > 0 &&
            std::fabs(x - inset.k * y) <= 1e-3f * y &&
            hit_and_run_camera_projection(x, y / x))
            for (size_t i = 0; i < 4; ++i) vsu[i] /= inset.k;
    }
    if (in_inset && road_rage_custom_hud(d) && d.inset_noted != d.swaps) {
        // The map's viewport in the layout custom placement groups by, once a frame.
        const uint32_t vp = dev + boot_fields().viewport;
        const float vx = float(ld(c, vp)), vy = float(ld(c, vp + 4));
        d.flat_now.push_back({vx, vx + float(ld(c, vp + 8)), vy, vy + float(ld(c, vp + 12))});
        d.inset_noted = d.swaps;
    }

    // 2D or 3D, from the transform state (flat_layer). 2D is drawn with no
    // anisotropic filtering (the setting is for the 3D world's textures) and,
    // on a picture wider than 4:3, placed by the HUD setting below.
    const bool hit_and_run_wide = hit_and_run_aspect_override(d);
    const bool hit_and_run_hud = is_hit_and_run_d3d() && d.config.native_aspect > 0;
    // H&R composes the scene and its GUI in a full-size texture before a
    // final screen copy. Shape flat artwork where it is drawn, and leave
    // copies of those composed images alone.
    const bool display_target = frame_buffer || (hit_and_run_hud && target_w == d.width && target_h == d.height);
    const bool scene_copy = hit_and_run_hud && std::ranges::any_of(d.targets, [&](const auto& entry) {
        const auto& t = entry.second.texture;
        return t.id && t.id == cmd.textures[0] && t.width == d.width && t.height == d.height;
    });
    const bool native_flat = hit_and_run_hud && !scene_copy &&
                             flat_layer(c, d, passthrough, fixed_function, display_target, vsu.data());
    const bool flat = native_flat || (!g_d3d_addresses->newer_device &&
                         flat_layer(c, d, passthrough, fixed_function, frame_buffer, vsu.data()));
    if (hud::Rect map; !flat && display_target && hit_and_run_hud_viewport(c, d, target_w, target_h, &map) && !hud::dial_shown(d.flat_before, map))
        return;
    // Preserve H&R's native HUD/menu/movie proportions in the middle of the
    // wider view. The 3D cameras and culling use the enlarged aspect above.
    if (native_flat && display_target && hit_and_run_wide) {
        vsu[gfx::nv2a::kVsPixels * 4 + 1] = d.config.native_aspect / d.aspect;
        vsu[gfx::nv2a::kVsPixels * 4 + 2] = float(target_w) * 0.5f;
    }
    // The coin beside the count is a model under the console's flat
    // projection, whose height comes from the last camera's shape: a widened
    // one threw it up, half out of the frame, and drew the films a third too
    // tall, their top and bottom cut off.
    if (native_flat && display_target && hit_and_run_wide && fixed_function) {
        const auto& projection = d.composite.projection;
        if (projection[15] == 1 && projection[11] == 0 && projection[0] > 0)
            if (const float widened = hit_and_run_shape_widened(projection[5] / projection[0]); widened > 1)
                for (size_t i = 4; i < 8; ++i) vsu[i] /= widened;
    }
    // The front end's GUI a row up, to the frame's top (hud::gui_camera). In
    // play it stays: the radar's ring is drawn round a viewport of its own.
    if (native_flat && display_target && fixed_function && !d.race_now && !d.race_before && hud::gui_camera(d.composite.projection))
        vsu[59 * 4 + 1] -= 1.0f;
    if (flat)
        for (gfx::SamplerDesc& s : cmd.samplers) s.anisotropy = 0;
    if (d.visibility_open && !d.renderer->counts_visibility()) {
        float x0, x1, y0, y1;
        flat_extent(c, d, passthrough, vsu.data(), v, first, &x0, &x1, &y0, &y1);
        const uint32_t at = dev + boot_fields().viewport;
        const double left = ld(c, at), top = ld(c, at + 4);
        const double across = std::min<double>(x1, left + ld(c, at + 8)) - std::max<double>(x0, left);
        const double down = std::min<double>(y1, top + ld(c, at + 12)) - std::max<double>(y0, top);
        const auto& cfg = d.renderer->config();
        if (across > 0 && down > 0) d.visibility_area += across * down * cfg.scale_x * cfg.scale_y;
    }
    float flat_x0 = 0, flat_x1 = 0, flat_y0 = 0, flat_y1 = 0;
    // The HUD at its own shape on pictures wider than 4:3. The game lays its
    // 2D out in 640×480 and, for 16:9, lets the TV stretch it with the 3D;
    // what it draws flat across the whole frame (its menus and pages draw in
    // a 4:3 viewport of their own, already their shape) is squeezed back by
    // 4:3 over the picture's shape, about the screen's edge it's nearest (a
    // part within the left or right third) or its middle. Pictures across
    // the whole frame (videos, fades) stay as they are. A part is the line
    // it's on: the flat draws of this frame and the last that share its
    // height and sit within 3% of the frame's width of it, as the game draws
    // a line of text in pieces (the pause menu's "Chapter 1, Scene 9:
    // Basement" in three), which would otherwise each go their own way.
    // The front end is one composition, its pictures, signs and text (some
    // drawn flat, some through the 4:3 camera) placed against each other and
    // against the 3D behind them, which the widened cameras keep about the
    // middle: all of it is squeezed about the middle, whatever the setting,
    // so nothing comes apart. A race frame is told by its map, a flat draw
    // in a viewport of its own (45, 315, 125×125), in this frame or the last;
    // the front end draws all its 2D across the whole frame. Its pieces
    // aren't joined into lines: each is squeezed alone, about the same middle.
    const platform::Settings* hs = d.config.settings;
    // The race without its HUD (Settings::hide_hud): the map's viewport, and
    // the flat pieces that aren't a fade across the picture. The pause, the
    // results and every other page have theirs.
    if (hs && hs->hide_hud && is_road_rage_d3d() && frame_buffer && road_rage_context(c) == kRoadRageRace) {
        if (hud::inset_view(viewport, float(target_w), float(target_h))) return;
        if (flat && !native_flat) {
            flat_extent(c, d, passthrough, vsu.data(), v, first, &flat_x0, &flat_x1, &flat_y0, &flat_y1);
            if (hud::race_piece({flat_x0, flat_x1, flat_y0, flat_y1}, float(target_w), float(target_h))) return;
        }
    }
    hud::Offset hud_offset = in_inset ? inset.offset : hud::Offset{};
    if (in_inset && !flat && !is_hit_and_run_d3d() && std::fabs(inset.k - 1) > 1e-3f) {
        // Seen by a camera, widened as every camera is (Krusty on the rating
        // screen's television): he came out thin and off centre.
        const uint32_t vp = dev + boot_fields().viewport;
        const float x = float(ld(c, vp)), w = float(ld(c, vp + 8));
        hud_offset.x += hud::camera_inset_shift(x, x + w, inset.about, inset.k);
        vsu[gfx::nv2a::kVsPixels * 4 + 1] = 1.0f;
    }
    if (native_flat && display_target && !in_inset) {
        std::array<hud::Vertex, 4> quad{};
        const bool sprite = hud_texture && v.count == 4 && (v.mask & (1u << 9)) && v.arena[9] == gfx::DrawCmd::kNoArena && v.attr[9].size() >= 16;
        flat_extent(c, d, passthrough, vsu.data(), v, first, &flat_x0, &flat_x1, &flat_y0, &flat_y1, sprite ? &quad : nullptr);
        if (sprite && d.race_before && std::isfinite(flat_x0) && std::isfinite(flat_x1) &&
            std::isfinite(flat_y0) && std::isfinite(flat_y1) && !hud_texture->texels.empty()) {
            const auto& shape = d.texture_shapes[0].shape;
            if (!hud_texture->hud_alpha_known && shape.width <= 512 && shape.height <= 512 && shape.depth == 1) {
                const auto im = gfx::decode_texture(shape, hud_texture->texels.data(), shape.palettized ? d.stage_palettes[0].bytes.data() : nullptr);
                uint32_t x0 = im.width, y0 = im.height, x1 = 0, y1 = 0;
                for (uint32_t y = 0; y < im.height; ++y)
                    for (uint32_t x = 0; x < im.width; ++x)
                        if (im.rgba[(size_t(y) * im.width + x) * 4 + 3]) {
                            x0 = std::min(x0, x), y0 = std::min(y0, y);
                            x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
                        }
                hud_texture->hud_alpha = x1 ? hud::Rect{float(x0) / im.width, float(x1) / im.width, float(y0) / im.height, float(y1) / im.height}
                                             : hud::Rect{};
                hud_texture->hud_alpha_known = true;
            }
            if (hud_texture->hud_alpha_known) {
                if (hud_texture->linear)
                    for (auto& p : quad) p.u /= hud_texture->width, p.v /= hud_texture->height;
                const auto r = hud::alpha_extent(quad, hud_texture->hud_alpha);
                flat_x0 = r[0], flat_x1 = r[1], flat_y0 = r[2], flat_y1 = r[3];
            }
        }
        const hud::Rect bounds = {flat_x0, flat_x1, flat_y0, flat_y1};
        // Transparent Scrooby layout/fade polygons are not HUD anchors.
        bool visible = cmd.textures[0] != 0;
        if (!ff.lit.on && (v.mask & (1u << 3)) && v.arena[3] == gfx::DrawCmd::kNoArena && !v.attr[3].empty()) {
            bool alpha = false;
            const auto& rgba = v.attr[3];
            bool cinematic_bar = fixed_function && prim == 5 && v.count == 6 &&
                                 !cs.texture_modes && !cmd.depth_test &&
                                 hud::cinematic_bar_extent(bounds, float(target_w), float(target_h));
            for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
                alpha |= rgba[i + 3] > 0;
                cinematic_bar &= rgba[i] == 0 && rgba[i + 1] == 0 && rgba[i + 2] == 0 && rgba[i + 3] == 1;
            }
            // Hide the black speech bars when rendering a non-native
            // shape, and at any shape once they've slid away. Keep
            // full-screen fades and the separate skip prompts.
            if (cinematic_bar && (hit_and_run_wide || hud::cinematic_bar_away(bounds, float(target_w), float(target_h)))) return;
            visible &= alpha;
        }
        if (visible && hud::usable(bounds, float(target_w), float(target_h))) d.flat_now.push_back(bounds);
        hud_offset = hit_and_run_hud_offset(d, bounds, target_w, target_h);
        if (hit_and_run_wide && !d.race_now && !d.race_before) {
            if (!cs.texture_modes && prim == 5 && v.count == 6 && hud::mission_card(bounds, float(target_w), float(target_h))) d.card_now = bounds;
            if (d.card_now && bounds[1] - bounds[0] < 0.8f * float(target_w))
                hud_offset.x = hud::mission_card_offset(bounds, *d.card_now, d.card_before, d.flat_before, float(target_w), float(target_h),
                                                        d.config.native_aspect / d.aspect);
        }
        // The front end's television frame, across the whole picture, and the
        // pixel its artwork ends short of the right side. A row up, it ended
        // one short of the bottom too, where the credits' names flickered by.
        if (fixed_function && !d.race_now && !d.race_before && hit_and_run_context(c) == kFrontEndContext &&
            hud::full_frame_tile(bounds, float(target_w), float(target_h)) && hud::gui_camera(d.composite.projection)) {
            vsu[gfx::nv2a::kVsPixels * 4 + 1] = 1.006f, vsu[gfx::nv2a::kVsPixels * 4 + 2] = float(target_w) * 0.5f;
            vsu[58 * 4 + 1] *= 1.004f, vsu[59 * 4 + 1] *= 1.004f;  // from the top down
        }
        // A plain colour from side to side of the frame covers a wider
        // picture too: the street showed on both sides of a mission's card at
        // 21:9, and the bonus game's blue beside its dimmed page.
        if (hit_and_run_wide && !cs.texture_modes && hud::covers_frame(bounds, float(target_w)))
            vsu[gfx::nv2a::kVsPixels * 4 + 1] = std::max(1.006f, vsu[gfx::nv2a::kVsPixels * 4 + 1]);
        // The ends of a phone booth's page: the street showed beside it.
        if (hit_and_run_wide && !cs.texture_modes && prim == 5 && v.count == 6 && hud::gui_camera(d.composite.projection)) {
            const auto [scale, about] = hud::backdrop_end(bounds, float(target_w), float(target_h), d.config.native_aspect / d.aspect);
            if (scale != 0) vsu[gfx::nv2a::kVsPixels * 4 + 1] = scale, vsu[gfx::nv2a::kVsPixels * 4 + 2] = about;
        }
        // The game plays its films without a clear, and what the two back
        // buffers last held stayed beside them: the end of a fade in one and
        // black in the other, flickering for the whole film.
        float left = 0, right = 0;
        if (display_target && cs.texture_modes && !cmd.blend && !d.frame_cleared &&
            hud::bare_sides(bounds, float(target_w), float(target_h), hit_and_run_wide ? d.config.native_aspect / d.aspect : 1.0f, &left, &right)) {
            const auto edge = [&](float x) { return int32_t(std::clamp(x, 0.0f, float(target_w))); };
            const int32_t l = edge(std::ceil(left)), r = edge(std::floor(right));
            const gfx::Rect beside[2] = {{0, 0, uint32_t(l), target_h}, {r, 0, target_w - uint32_t(r), target_h}};
            constexpr float black[4] = {0, 0, 0, 1};
            d.renderer->clear(beside, 2, gfx::kClearColor, black, 1.0f, 0);
            d.frame_cleared = true;
        }
    }
    // Custom placement (road_rage_custom_hud): in the race, a line in a
    // corner moves with the rest of its corner to the insets asked for,
    // squeezed about that side (at any HUD setting but "stretched"); the
    // front end keeps its composition.
    const bool squeeze_hud = hs && hs->hud != platform::Settings::Hud::Stretched && d.aspect > 4.0f / 3.0f + 1e-3f;
    const bool custom_hud = road_rage_custom_hud(d);
    // The front end's sky, and above and below it its own colours there.
    if (flat && !native_flat && frame_buffer && d.aspect > 4.0f / 3.0f + 1e-3f && !cs.texture_modes && prim == 5 && v.count == 6 &&
        fixed_function && (v.mask & (1u << 3)) && v.arena[0] == gfx::DrawCmd::kNoArena && v.arena[3] == gfx::DrawCmd::kNoArena &&
        !((v.constant >> 3) & 1) && v.attr[3].size() >= 24 && g_d3d_addresses == &kRoadRageD3d) {
        flat_extent(c, d, passthrough, vsu.data(), v, first, &flat_x0, &flat_x1, &flat_y0, &flat_y1);
        const hud::Rect bounds = {flat_x0, flat_x1, flat_y0, flat_y1};
        const auto [scale, about] = hud::short_sky(bounds, float(target_w), float(target_h));
        hud_offset.y -= hud::row_low(bounds, float(target_w), float(target_h));
        if (scale != 0 && v.attr[3][3] == 1 && road_rage_front_end(c, d, kRoadRageInGame)) {
            const float* m = &vsu[size_t(*d.last_vs.position) * 4];
            const auto down = [&](size_t i) {  // how far down the picture, the frame's scale left out
                const float* p = &v.attr[0][i * 4];
                return (p[0] * m[4] + p[1] * m[5] + p[2] * m[6] + p[3] * m[7]) * vsu[(96 - 38) * 4 + 1];
            };
            size_t top = 0, bottom = 0;
            for (size_t i = 1; i < 6; ++i) {
                if (down(i) < down(top)) top = i;
                if (down(i) > down(bottom)) bottom = i;
            }
            const uint32_t y0 = uint32_t(std::max(std::ceil(flat_y0), 0.0f)) + 1, y1 = uint32_t(flat_y1) - 1;
            const gfx::Rect above{0, 0, target_w, y0}, below{0, int32_t(y1), target_w, target_h - y1};
            const auto colour = [&](size_t i) { return std::array{v.attr[3][i * 4], v.attr[3][i * 4 + 1], v.attr[3][i * 4 + 2], 1.0f}; };
            d.renderer->clear(&above, 1, gfx::kClearColor, colour(top).data(), 1.0f, 0);
            d.renderer->clear(&below, 1, gfx::kClearColor, colour(bottom).data(), 1.0f, 0);
            vsu[gfx::nv2a::kVsPixels * 4 + 1] = scale, vsu[gfx::nv2a::kVsPixels * 4 + 2] = about;
        }
    }
    if (flat && !native_flat && (squeeze_hud || custom_hud)) {
        if (frame_buffer) flat_extent(c, d, passthrough, vsu.data(), v, first, &flat_x0, &flat_x1, &flat_y0, &flat_y1);
        if (frame_buffer && early_device()) {
            const hud::Rect bounds = {flat_x0, flat_x1, flat_y0, flat_y1};
            hud_offset.y -= hud::upper_scene_bar_low(bounds, float(target_w), float(target_h));
        }
        const uint32_t view_x = ld(c, dev + boot_fields().viewport), view_w = ld(c, dev + boot_fields().viewport + 8);
        const hud::Split split = d.split();
        if (frame_buffer && (view_x != 0 || view_w != target_w || split != hud::Split::None)) d.race_now = true;
        // A viewport as wide as the frame, or as a player's view beside the other's.
        const bool whole_width = frame_buffer && ((view_x == 0 && view_w == target_w) ||
                                                  hud::split_of(viewport, float(target_w), float(target_h)) == hud::Split::Columns);
        // The view the piece is placed in: the frame, or with two players the half it lies in.
        hud::Rect view = hud::player_view(split, {flat_x0, flat_x1, flat_y0, flat_y1}, float(target_w), float(target_h));
        const float w = view[1] - view[0];
        // (The demo writes nothing as it loads: its clock and money are there
        // from the first picture of the street, before the race's own bit.)
        bool front_end = road_rage_front_end(c, d, early_device() ? kRoadRageInGame : kRoadRageInGame & ~kRoadRageLoading);
        // GAME OVER: the game is loading its way out and the map is gone, but
        // the clock and the money stand where they stood (they went to the
        // middle), until the loading page takes their place.
        if (g_d3d_addresses == &kRoadRageD3d && !d.race_now &&
            (road_rage_context(c) & kRoadRageInGame & ~kRoadRageLoading) == 0 && (road_rage_context(c) & kRoadRageLoading))
            front_end = !d.race_hud_before || !hud::stands({flat_x0, flat_x1, flat_y0, flat_y1}, d.flat_before, float(target_h));
        if (!front_end && whole_width) d.race_hud_now = true;
        // The starting light, as it grows out of the frame: neither a bar the
        // HUD lies on nor a picture across the frame (the HUD, and the light,
        // were stretched for its last frames).
        const bool zoomed = whole_width && !front_end && hud::zoomed_past({flat_x0, flat_x1, flat_y0, flat_y1}, float(target_h));
        if (whole_width && !zoomed && flat_x1 - flat_x0 >= 0.9f * w && std::isfinite(flat_x0) && std::isfinite(flat_x1) &&
            (flat_x0 > view[0] + 0.02f * w || flat_x1 < view[1] - 0.02f * w))
            d.wide_now.push_back({flat_x0, flat_x1, flat_y0, flat_y1});
        // A piece drawn on one of those stays with it: GAME OVER's light, on
        // its own, was squeezed to the middle off the stretched bar.
        bool on_wide = false, hangs = false;
        for (const auto* list : {&d.wide_before, &d.wide_now})
            for (const auto& b : *list)
                if (flat_x0 >= b[0] - 1 && flat_x1 <= b[1] + 1 && flat_y0 >= b[2] - 1 && flat_y1 <= b[3] + 1)
                    on_wide = true, hangs |= hud::hangs_from_right(b, view);
        // GAME OVER's sign comes in on an arm from the right side: it keeps its
        // shape about that side (its round road sign was an oval at 21:9).
        hangs &= whole_width && squeeze_hud && (!front_end || d.race_hud_before);
        if (zoomed && squeeze_hud) {
            vsu[gfx::nv2a::kVsPixels * 4 + 1] = (4.0f / 3.0f) / d.aspect;
            vsu[gfx::nv2a::kVsPixels * 4 + 2] = (view[0] + view[1]) * 0.5f;
        } else if (hangs) {
            vsu[gfx::nv2a::kVsPixels * 4 + 1] = (4.0f / 3.0f) / d.aspect;
            vsu[gfx::nv2a::kVsPixels * 4 + 2] = view[1];
        } else if (whole_width && !on_wide && flat_x1 - flat_x0 < 0.9f * w) {
            d.flat_now.push_back({flat_x0, flat_x1, flat_y0, flat_y1});
            const float slid = front_end ? 0.0f : hud::slide_of({flat_x0, flat_x1, flat_y0, flat_y1}, d.flat_before, float(target_h));
            float lo = flat_x0, hi = flat_x1;
            const float gap = 0.03f * w, h = flat_y1 - flat_y0;
            for (bool grew = !front_end; grew;) {
                grew = false;
                for (const auto* list : {&d.flat_before, &d.flat_now})
                    for (auto r : *list) {
                        // Last frame's pieces of a line that slides, where they are now:
                        // it and its last place together were a line half as wide again,
                        // and one as wide as the frame isn't squeezed.
                        if (list == &d.flat_before) r[0] += slid, r[1] += slid;
                        if (split == hud::Split::Columns && (r[0] + r[1] > view[0] + view[1] + w || r[0] + r[1] < view[0] + view[1] - w))
                            continue;  // the other player's
                        const float shared = std::min(r[3], flat_y1) - std::max(r[2], flat_y0);
                        if (shared <= 0.5f * std::min(h, r[3] - r[2]) || std::fabs(r[3] - r[2] - h) > 0.25f * std::max(h, r[3] - r[2]) ||
                            r[0] > hi + gap || r[1] < lo - gap)
                            continue;  // not on its line: another height, or apart
                        if (hud::passes(r, {flat_x0, flat_x1, flat_y0, flat_y1}, d.flat_before,
                                        list == &d.flat_now ? d.flat_before : d.flat_earlier, w, float(target_h)))
                            continue;
                        // Two wide boxes side by side with a gap between are
                        // two parts of the HUD, not one line of text.
                        if (r[1] - r[0] > 0.1f * w && hi - lo > 0.1f * w && (r[0] > hi || r[1] < lo)) continue;
                        if (r[0] < lo || r[1] > hi) lo = std::min(lo, r[0]), hi = std::max(hi, r[1]), grew = true;
                    }
            }
            // On a board (the pause menu's, Mission Over's), the board's place
            // is its pieces': Sound Settings' right arrow, a line on its own,
            // went to the right edge, out of the board. The race's HUD, drawn
            // before the board, keeps its own place where the two touch.
            const hud::Rect* board = front_end ? nullptr
                                               : hud::board_under({flat_x0, flat_x1, flat_y0, flat_y1}, d.flat_now, float(target_w), float(target_h));
            if (board) lo = (*board)[0], hi = (*board)[1], view = hud::player_view(split, *board, float(target_w), float(target_h));
            // In the race, a row of pieces across the whole frame is a
            // backdrop drawn in tiles: it stays across the whole picture. (In
            // the front end a sign's pieces line up with the overhead wire's.)
            if (hi - lo < 0.9f * (view[1] - view[0])) {
                const float k = squeeze_hud ? (4.0f / 3.0f) / d.aspect : 1.0f;
                float about = hud::squeeze_about(view, lo, hi, front_end || hs->hud == platform::Settings::Hud::Middle);
                // (On a board, the board's corner: its pieces, at different
                // heights, would each find another.)
                const hud::Rect piece = board ? *board : hud::Rect{lo, hi, flat_y0, flat_y1};
                hud::Placement p;
                if (custom_hud && !front_end && road_rage_corner(d, view, piece, {flat_x0, flat_x1, flat_y0, flat_y1}, k, &p)) {
                    const float share = hud::side_share(view, lo, hi);
                    if (share >= 1) about = p.about;  // (else squeeze_about has it on the way there)
                    hud_offset = {p.offset.x * share, p.offset.y * share};
                }
                vsu[gfx::nv2a::kVsPixels * 4 + 1] = k;
                vsu[gfx::nv2a::kVsPixels * 4 + 2] = about;
            }
        }
    }
    float lorry_shift = 0;
    const bool front_end_picture = vsu[gfx::nv2a::kVsPixels * 4 + 1] < 1 && flat && !native_flat && frame_buffer && fixed_function && prim == 6 && v.count == 4 &&
                                   cs.texture_modes && g_d3d_addresses == &kRoadRageD3d && road_rage_front_end(c, d, kRoadRageInGame);
    if (front_end_picture) {
        const float k = vsu[gfx::nv2a::kVsPixels * 4 + 1];
        lorry_shift = hud::lorry_slide({flat_x0, flat_x1, flat_y0, flat_y1}, float(target_w), float(target_h), k);
        hud_offset.x += lorry_shift * k;
    }
    if (hud_offset.x != 0 || hud_offset.y != 0) {
        // The stock programs apply c-37 after projection; XYZRHW uses c-95.
        // Translate before the existing horizontal squeeze, preserving size
        // (H&R's HUD, Road Rage's custom placement).
        float* offset = &vsu[(passthrough ? 1 : 59) * 4];
        offset[0] += hud_offset.x / vsu[gfx::nv2a::kVsPixels * 4 + 1];
        offset[1] += hud_offset.y;
    }

    if (in_inset) {
        const int32_t x1 = inset.x(cmd.scissor.x, false), x2 = inset.x(cmd.scissor.x + int32_t(cmd.scissor.w), true);
        const int32_t y1 = inset.y(cmd.scissor.y, false), y2 = inset.y(cmd.scissor.y + int32_t(cmd.scissor.h), true);
        cmd.scissor.x = x1, cmd.scissor.w = uint32_t(x2 - x1);
        cmd.scissor.y = y1, cmd.scissor.h = uint32_t(y2 - y1);
    }

    cmd.primitive = convert_primitive(fn, prim, seq, indexed);
    cmd.vs_key = vs_key, cmd.fs_key = fs_key, cmd.vs_code = &vs_code, cmd.fs_code = &fs_code;
    cmd.vs_program = d.last_vs.program;
    cmd.fs_setup = tr.fs_made_from;
    cmd.inputs = v.mask;
    cmd.vertex_count = v.count;
    for (uint32_t n = 0; n < 16; ++n)
        if (v.mask & (1u << n)) {
            cmd.attributes[n] = v.attr[n].data();
            cmd.arena[n] = v.arena[n];
            if (v.constant & (1u << n)) cmd.constant_inputs |= 1u << n;
        }
    if (raw.at) cmd.indices_u16 = raw.at, cmd.index_count = raw.count, cmd.base_vertex = raw.base_vertex;
    else if (indexed) cmd.indices = seq.data(), cmd.index_count = uint32_t(seq.size());
    cmd.vs_uniforms = vsu.data();
    cmd.fs_uniforms = fsu.data(), cmd.fs_uniforms_id = tr.fsu_id;
    if (trace_draws(d)) {
        const uint32_t zenable = rsv[kRsZEnable], cw = rsv[kRsColorWriteEnable], cull = rsv[kRsCullMode];
        std::string t;
        for (uint32_t stage = 0; stage < 4; ++stage)
            if (const uint32_t tex = ld(c, dev + draw_fields().textures + 4 * stage); tex && cmd.textures[stage])
                t += strf(" t%u=%08X/%x", stage, ld(c, tex + 4), (ld(c, tex + 12) >> 8) & 0xFF);
        const uint32_t target = ld(c, dev + boot_fields().render_target), depth = ld(c, dev + boot_fields().render_depth);
        const std::string line =
            strf("draw %u %s rt=%08X zs=%08X %ux%u vp=%d,%d %ux%u prim=%u n=%u %s%s blend=%u %x/%x/%x z=%u/%u/%x st=%u zb=%u cw=%08X a=%u/%u "
                 "cull=%x modes=%x c0=%08X/%08X vs=%08X%s\n",
                 d.swaps, fn, ld(c, target + 4), depth ? ld(c, depth + 4) : 0u, target_w, target_h, cmd.scissor.x, cmd.scissor.y,
                 cmd.scissor.w, cmd.scissor.h, prim, v.count, passthrough ? "xyzrhw" : fixed_function ? "ff" : "prog", t.c_str(),
                 rsv[kRsAlphaBlendEnable], rsv[kRsSrcBlend], rsv[kRsDestBlend], rsv[kRsBlendOp], zenable, rsv[kRsZWriteEnable], rsv[kRsZFunc],
                 rsv[kRsStencilEnable], ld(c, rs_slot(kRsZBias)), cw, rsv[kRsAlphaTestEnable], rsv[kRsAlphaRef], cull, cs.texture_modes,
                 rsv[kRsPsRgbInputs], rsv[kRsPsRgbOutputs], ld(c, dev + draw_fields().vertex_shader),
                 flat ? strf(" flat=%.0f..%.0f y=%.0f..%.0f hud=%g,%g squeeze=%g,%g", double(flat_x0), double(flat_x1),
                             double(flat_y0), double(flat_y1), double(hud_offset.x), double(hud_offset.y),
                             double(vsu[gfx::nv2a::kVsPixels * 4 + 1]), double(vsu[gfx::nv2a::kVsPixels * 4 + 2])).c_str() : "");
        // A capture (F9) has every draw of its first frame, and of the others
        // those that draw into a texture, sample one the game draws into, or
        // have a depth bias (the shadows, the effects), with their details: a
        // whole frame's details are megabytes.
        const bool capturing = gfx::capture::active();
        bool noteworthy = true;
        if (capturing) {
            noteworthy = ld(c, rs_slot(kRsZBias)) != 0 || std::ranges::find(d.frame_buffers, target) == d.frame_buffers.end();
            for (uint32_t stage = 0; stage < 4 && !noteworthy; ++stage)
                for (const auto& [addr, tt] : d.targets)
                    if (cmd.textures[stage] && tt.texture.id == cmd.textures[stage]) noteworthy = true;
        }
        if (noteworthy || d.swaps + gfx::capture::kFrames == gfx::capture::until()) trace_line(line);
        // QILIN_TRACE_DETAIL=1: each logged draw's stencil, alpha test, combiners and positions too.
        static const bool detail = std::getenv("QILIN_TRACE_DETAIL") != nullptr;
        static const bool vertex_detail = std::getenv("QILIN_TRACE_VS") != nullptr;
        if (capturing ? noteworthy : (detail && trace_wanted(line))) {
            std::string x = strf("  stencil f=%u ref=%u mask=%x/%x ops=%u/%u/%u alpha f=%u ref=%u combiners=%u final=%08X/%08X modes=%x in=%x dot=%x\n",
                                 rsv[kRsStencilFunc], rsv[kRsStencilRef], rsv[kRsStencilMask], rsv[kRsStencilWriteMask], rsv[kRsStencilFail],
                                 rsv[kRsStencilZFail], rsv[kRsStencilPass], rsv[kRsAlphaFunc], rsv[kRsAlphaRef], cs.combiner_count, cs.final_abcd,
                                 cs.final_efgh, cs.texture_modes, cs.input_texture, cs.dot_mapping);
            {
                auto fl = [&](uint32_t a) { return double(std::bit_cast<float>(ld(c, a))); };
                const uint32_t m = device_storage() + draw_fields().material;
                x += strf("  lighting=%u colourvertex=%u sources=%u/%u/%u ambient=%08X material d=(%.3g %.3g %.3g) a=(%.3g %.3g %.3g) e=(%.3g %.3g %.3g)\n",
                          rsv[kRsLighting], rsv[kRsColorVertex], rsv[kRsDiffuseMaterialSource], rsv[kRsAmbientMaterialSource],
                          rsv[kRsEmissiveMaterialSource], rsv[kRsAmbient], fl(m), fl(m + 4), fl(m + 8), fl(m + 16), fl(m + 20), fl(m + 24),
                          fl(m + 48), fl(m + 52), fl(m + 56));
                {
                    auto len = [&](int reg) {
                        if (ff.lit.lights().empty()) return 0.0;
                        const float* row = vsu.data() + 4 * reg;
                        return std::sqrt(double(row[0]) * row[0] + double(row[1]) * row[1] + double(row[2]) * row[2]);
                    };
                    x += strf("  normalize=%u normal matrix rows' lengths %.4g %.4g %.4g\n", rsv[kRsNormalizeNormals], len(kCNormal), len(kCNormal + 1), len(kCNormal + 2));
                }
                {
                    const uint32_t ttf = ld(c, ts_slot(0, kTsTextureTransformFlags));
                    x += strf("  stage 0 texture transform %#x", ttf);
                    if (ttf)
                        for (int k = 0; k < 16; ++k)
                            x += strf(k % 4 ? " %.3g" : " | %.3g", fl(device_storage() + draw_fields().transforms + 64 * kTsTexture0 + 4 * uint32_t(k)));
                    x += strf(" fvf %#x\n", ld(c, device_storage() + draw_fields().vertex_shader + 4));
                }
                x += strf("  fog=%u table=%u range=%u start=%g end=%g density=%g colour=%08X\n", rsv[kRsFogEnable], rsv[kRsFogTableMode],
                          rsv[kRsRangeFogEnable], fl(rs_slot(kRsFogStart)), fl(rs_slot(kRsFogEnd)),
                          fl(rs_slot(kRsFogDensity)), rsv[kRsFogColor]);
                x += "  projection";  // D3DTS_PROJECTION as the game set it (rows)
                for (uint32_t r = 0; r < 16; ++r) x += strf(r % 4 ? " %.4g" : " | %.4g", fl(device_storage() + draw_fields().transforms + 64 * kTsProjection + 4 * r));
                x += "\n";
                if (fixed_function) {  // the composite the program places vertices by (c0-c3, rows)
                    x += "  composite";
                    for (int r = 0; r < 16; ++r) x += strf(r % 4 ? " %.4g" : " | %.4g", double(vsu[size_t(r)]));
                    x += "\n";
                }
                uint32_t k = 0;
                for (const uint32_t rec : enabled_light_records(c)) {
                    if (!rec) continue;
                        x += strf("  light %u type %u d=(%.3g %.3g %.3g) a=(%.3g %.3g %.3g) dir=(%.3g %.3g %.3g)\n", k, ld(c, rec), fl(rec + 4),
                                  fl(rec + 8), fl(rec + 12), fl(rec + 36), fl(rec + 40), fl(rec + 44), fl(rec + 0x40), fl(rec + 0x44), fl(rec + 0x48));
                    ++k;
                }
            }
            for (uint32_t i = 0; i < 8 && i < (cs.combiner_count & 0xFF); ++i)
                x += strf("  stage %u rgb %08X>%08X alpha %08X>%08X c0=%08X c1=%08X\n", i, cs.rgb_inputs[i], cs.rgb_outputs[i], cs.alpha_inputs[i],
                          cs.alpha_outputs[i], rsv[kRsPsConstant0 + i], rsv[kRsPsConstant1 + i]);
            for (uint32_t i = 0; i < v.count && i < 4; ++i) {
                x += strf("  v%u", i);
                for (uint32_t n = 0; n < 16; ++n)
                    if ((v.mask & (1u << n)) && v.arena[n] == gfx::DrawCmd::kNoArena &&  // not those in the arena (QILIN_NO_VERTEX_CACHE=1 for them)
                        v.attr[n].size() >= ((v.constant & (1u << n)) ? 0 : i * 4) + 4) {
                        const float* a = v.attr[n].data() + ((v.constant & (1u << n)) ? 0 : i * 4);
                        x += strf(" a%u=(%.3g %.3g %.3g %.3g)", n, a[0], a[1], a[2], a[3]);
                    }
                x += "\n";
            }
            if (vertex_detail && d.last_vs.program) {
                x += gfx::vsh::disassemble(*d.last_vs.program);
                for (const auto& [from, count] : *d.last_vs.runs) {
                    for (uint32_t k = from; k < uint32_t(from) + count; ++k) {
                        const float* q = &vsu[size_t(k) * 4];
                        x += strf("  c%d=(%.9g %.9g %.9g %.9g)\n", int(k) - 96, double(q[0]), double(q[1]), double(q[2]), double(q[3]));
                    }
                }
            }
            if (capturing) {  // the program's first constants and the viewport's (c-38, c-37)
                for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -38, -37}) {
                    const float* q = &vsu[size_t(96 + k) * 4];
                    x += strf("%sc%d=(%.9g %.9g %.9g %.9g)", k % 4 == 0 || k == -38 ? "\n  " : " ", k, double(q[0]), double(q[1]), double(q[2]), double(q[3]));
                }
                x += "\n";
                gfx::capture::write(x);
            } else {
                std::fputs(x.c_str(), stderr);
            }
        }
        const std::string capture_dir = capturing ? qilin::utf8_path(gfx::capture::dir()) : std::string();
        static const std::string trace_dump = qilin::environment_utf8("QILIN_TRACE_DUMP");  // a folder, in UTF-8
        if (const char* dir = capturing ? capture_dir.c_str() : trace_dump.c_str(); *dir && (capturing || trace_wanted(line))) {
            static uint32_t n = 0;
            for (uint32_t stage = 0; stage < 4; ++stage)
                for (const auto& [addr, tt] : d.targets)
                    if (cmd.textures[stage] && tt.texture.id == cmd.textures[stage]) {
                        // In a capture, once for each state of the target, and not without end.
                        if (capturing) {
                            if (!gfx::capture::want_target(addr)) continue;
                            gfx::capture::write(strf("  target %08X as %u_%04u_%08X.pam\n", addr, d.swaps, n, addr));
                        }
                        const gfx::Image im = d.renderer->read_render_target(tt.texture.id);
                        if (FILE* f = qilin::open_file(qilin::native_path(strf("%s/%u_%04u_%08X.pam", dir, d.swaps, n++, addr)), "wb")) {
                            std::fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", im.width, im.height);
                            std::fwrite(im.rgba.data(), 1, im.rgba.size(), f);
                            std::fclose(f);
                        }
                    }
        }
    }
    // FSR 3's scene: the 3D draws into the back buffer (depth tested, not
    // flat), each program's camera matrix counted (with the screen's), until
    // the first draw after them that's flat or isn't depth tested (the HUD,
    // which the game draws depth tested but flat) ends it.
    if (d.picture.fsr3 && !d.scene.ended && frame_buffer) {
        if (!flat && !passthrough && cmd.depth_test) {
            // The camera: a program's projection rows (camera_matrix_of), or
            // the fixed-function pipeline's view and projection transforms
            // (its c0-c3 are the object's composite).
            const float* m = nullptr;
            int at = -1;
            float view_projection[16], projection[16];
            if (const auto it = passthrough || fixed_function ? d.camera_matrix.end() : d.camera_matrix.find(cmd.vs_key);
                it != d.camera_matrix.end() && it->second >= 0) {
                at = it->second, m = &vsu[size_t(at) * 4];
            } else if (fixed_function) {
                auto transform = [&](uint32_t which, uint32_t i) {
                    return std::bit_cast<float>(ld(c, dev + draw_fields().transforms + 64 * which + 4 * i));
                };
                for (uint32_t row = 0; row < 4; ++row)
                    for (uint32_t col = 0; col < 4; ++col) {
                        float sum = 0;
                        for (uint32_t k = 0; k < 4; ++k) sum += transform(kTsView, row * 4 + k) * transform(kTsProjection, k * 4 + col);
                        view_projection[col * 4 + row] = sum, projection[col * 4 + row] = transform(kTsProjection, row * 4 + col);
                    }
                m = view_projection;
            }
            if (m) {
                const float depth_scale = zscale > 0 ? 1.0f / zscale : 1.0f;
                uint64_t key = 0xcbf29ce484222325ull;
                auto mix = [&](const float* f, int n) {
                    for (int k = 0; k < n; ++k) key = (key ^ std::bit_cast<uint32_t>(f[k])) * 0x100000001b3ull;
                };
                mix(m, 16), mix(&vsu[58 * 4], 3), mix(&vsu[59 * 4], 3), mix(&depth_scale, 1);
                Device::Scene::Seen& seen = d.scene.cameras[key];
                if (!seen.draws++) {
                    for (int k = 0; k < 16; ++k) seen.clip[size_t(k)] = at >= 0 ? m[k] : projection[k];  // the lens
                    seen.screen = scene_motion::screen_matrix(m, &vsu[58 * 4], &vsu[59 * 4], depth_scale);
                }
                // Moved on its own: a uniform it reads differs from last
                // frame's at the same draw, other than the camera's and the screen's.
                uint64_t id = 0xcbf29ce484222325ull;
                for (const uint64_t part : {cmd.vs_key, uint64_t(cmd.primitive), uint64_t(cmd.vertex_count), uint64_t(cmd.index_count),
                                         uint64_t(uintptr_t(cmd.indices_u16)), uint64_t(cmd.arena[0]), uint64_t(cmd.textures[0])})
                    id = (id ^ part) * 0x100000001b3ull;
                id = (id ^ d.scene.occurrences[id]++) * 0x100000001b3ull;
                auto [mk, fresh] = d.scene.masks.try_emplace(cmd.vs_key);
                if (fresh) {
                    mk->second.read = gfx::vs_uniforms_read(cmd.vs_program);
                    std::array<uint64_t, 4>& cmp = mk->second.compared;
                    cmp = cmd.vs_program ? scene_motion::position_constants(*cmd.vs_program) : mk->second.read;
                    for (const int row : {at, at + 1, at + 2, at + 3, 58, 59, int(gfx::nv2a::kVsScreen), int(gfx::nv2a::kVsPixels)})
                        if (row >= 0) cmp[size_t(row) / 64] &= ~(uint64_t(1) << (row % 64));
                }
                const Device::Scene::Masks& masks = mk->second;
                // Runs of a mask's vec4s, as float offsets into the uniforms.
                auto runs = [&](const std::array<uint64_t, 4>& mask, auto&& each) {
                    for (uint32_t w = 0; w < 4; ++w)
                        for (uint64_t bits = mask[w]; bits;) {
                            const uint32_t lo = uint32_t(std::countr_zero(bits)), n = uint32_t(std::countr_one(bits >> lo));
                            bits = lo + n >= 64 ? 0 : bits & ~((uint64_t(1) << (lo + n)) - 1);
                            const size_t from = (size_t(w) * 64 + lo) * 4, to = std::min(vsu.size(), from + size_t(n) * 4);
                            if (from < to && !each(from, to)) return;
                        }
                };
                Device::Scene::Object& o = d.scene.objects[id];
                if (o.swap != d.swaps) {
                    if (o.swap + 1 == d.swaps) std::swap(o.now, o.before);
                    else o.before.clear();
                    // Only what the program reads (the renderer looks at no more).
                    o.now.resize(vsu.size());
                    runs(masks.read, [&](size_t from, size_t to) {
                        std::memcpy(&o.now[from], &vsu[from], (to - from) * sizeof(float));
                        return true;
                    });
                    o.swap = d.swaps;
                    // By runs of the vec4s compared, the bytes first (most are
                    // the same), then each float's change against its size
                    // (rows the game builds again each frame differ in the last bits).
                    bool moved = false;
                    if (o.before.size() == vsu.size())
                        runs(masks.compared, [&](size_t from, size_t to) {
                            if (std::memcmp(&o.before[from], &vsu[from], (to - from) * sizeof(float)) == 0) return true;
                            for (size_t k = from; k < to; ++k) {
                                const float was = o.before[k], is = vsu[k], change = std::fabs(was - is);
                                if (change > 1e-5f && change > 1e-5f * std::max(std::fabs(was), std::fabs(is))) return !(moved = true);
                            }
                            return true;
                        });
                    if (moved) cmd.vs_uniforms_before = o.before.data(), ++d.scene.moved;
                }
            }
            d.scene.width = float(target_w), d.scene.height = float(target_h);
            d.scene.drawn = true;
        } else if (d.scene.drawn && scene_motion::ends_scene(flat, cmd.depth_test, cmd.stencil_test)) {
            end_fsr3_scene(d);
        }
    }
    d.renderer->draw(cmd);
    if (front_end_picture) {
        // The options' lorry, on to the picture's side.
        const float k = vsu[gfx::nv2a::kVsPixels * 4 + 1], about = vsu[gfx::nv2a::kVsPixels * 4 + 2];
        const float stretch = hud::kLorryStretch * float(target_h) / 480, right = flat_x1 + lorry_shift;
        const uint32_t copies = hud::lorry_copies({flat_x0 + lorry_shift, right, flat_y0, flat_y1}, float(target_w), float(target_h), k);
        for (uint32_t i = 0; i < copies; ++i) {
            const float edge = about + (right + stretch * float(i) - 2 - about) * k;  // (2: its picture ends in a line)
            cmd.scissor.x = std::max(int32_t(edge), 0), cmd.scissor.w = target_w - uint32_t(cmd.scissor.x);
            vsu[59 * 4] += stretch;
            d.renderer->draw(cmd);
        }
        // Its clouds, wherever else on their round the picture shows.
        if (const float round = hud::cloud_round({flat_x0, flat_x1, flat_y0, flat_y1}, float(target_w), float(target_h)); round > 0) {
            const float left = about - about / k, side = about + (float(target_w) - about) / k, at = vsu[59 * 4];
            for (float x = round * std::ceil((left - flat_x1) / round); flat_x0 + x < side; x += round) {
                if (x == 0) continue;
                vsu[59 * 4] = at + x;
                d.renderer->draw(cmd);
            }
        }
    }
    if (cmd.write_mask) {
        if (frame_buffer) d.back_buffer_snapshot_valid = false;
        else if (auto target = d.targets.find(ld(c, drawn_into + 4)); target != d.targets.end()) target->second.guest_current = false;
    }
}

std::vector<uint32_t>& identity_sequence(uint32_t n) {
    std::vector<uint32_t>& s = take_sequence(n);
    for (uint32_t i = 0; i < n; ++i) s[i] = i;
    return s;
}

void begin_immediate(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_Begin";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0);
    if (d.immediate_primitive) unmodelled(fn, "a nested immediate-mode draw");
    if (!primitive || primitive > 10) unmodelled(fn, strf("primitive type %u", primitive));
    d.immediate_primitive = primitive;
    d.immediate_vertices.count = d.immediate_vertices.mask = 0;
    for (auto& attribute : d.immediate_vertices.attr) attribute.clear();
    d.immediate_filled.fill(0);
    // PAL PDDI selects its shader before Begin. Its FVF path initializes
    // the absent colour registers before the first immediate attribute write.
    const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader);
    if (!has_vertex_program(ld(c, vs + 4))) absent_colour_registers(c, d, vs);
    const uint32_t dirty = g_d3d_addresses->dirty_flags;
    st(c, dirty, ld(c, dirty) & 0xC0000070u);  // PAL's Begin flush (0x2252F0)
    st(c, device_storage() + 8, ld(c, device_storage() + 8) | 0x800u);
    ret(c, c.eax, 4);
}

// The vertices so far have this register's value: written out for those that
// haven't it yet (immediate_filled), as it is about to change, or at End. A
// register nothing has written holds (0, 0, 0, 1).
void fill_immediate_attribute(Device& d, uint32_t reg) {
    Vertices& v = d.immediate_vertices;
    uint32_t& filled = d.immediate_filled[reg];
    if (filled == v.count) return;
    std::vector<float>& to = v.attr[reg];
    if (to.size() < size_t(v.count) * 4) to.resize(std::max(size_t(v.count) * 4, to.size() * 2));  // (cut to the count at End)
    constexpr float initial[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float value[4];
    std::memcpy(value, d.attributes_written & (1u << reg) ? d.attribute_values[reg] : initial, sizeof value);
    for (float* p = to.data() + size_t(filled) * 4; filled < v.count; ++filled, p += 4) std::memcpy(p, value, sizeof value);
}

// At End: every register the vertices have, whole.
void finish_immediate_attributes(Device& d) {
    Vertices& v = d.immediate_vertices;
    for (uint32_t reg = 0; reg < 16; ++reg) {
        if (v.mask & (1u << reg)) fill_immediate_attribute(d, reg);
        v.attr[reg].resize(v.mask & (1u << reg) ? size_t(v.count) * 4 : 0);
    }
}

void set_immediate_attribute(Device& d, const char* fn, uint32_t slot, const std::array<float, 4>& value) {
    if (slot >= 16) unmodelled(fn, strf("vertex register %u", slot));
    // A completed position latches the other registers for this vertex.
    // Keep their values even if the first explicit write comes later in
    // the batch, so it cannot change vertices already submitted. (Each is
    // written out only when it changes: all sixteen copied for each vertex
    // were a twelfth of Hit & Run's game thread.)
    if (d.immediate_primitive) fill_immediate_attribute(d, slot);
    std::memcpy(d.attribute_values[slot], value.data(), sizeof d.attribute_values[slot]);
    d.attributes_written |= 1u << slot;
    if (slot != 0 || !d.immediate_primitive) return;
    d.immediate_vertices.mask |= d.attributes_written;
    ++d.immediate_vertices.count;
}

void immediate_vertex_data_2f(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_SetVertexData2f";
    set_immediate_attribute(device(fn), fn, arg(c, 0),
                            {std::bit_cast<float>(arg(c, 1)), std::bit_cast<float>(arg(c, 2)), 0.0f, 1.0f});
    ret(c, c.eax, 12);
}

void immediate_vertex_data_4f(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_SetVertexData4f";
    const uint32_t slot = arg(c, 0);
    // The XDK's -1 selects SET_VERTEX4F (0x1518). Attribute slot 0's
    // ordinary DATA4F packet also completes a position and emits a vertex.
    set_immediate_attribute(device(fn), fn, slot == 0xFFFFFFFFu ? 0 : slot,
                            {std::bit_cast<float>(arg(c, 1)), std::bit_cast<float>(arg(c, 2)),
                             std::bit_cast<float>(arg(c, 3)), std::bit_cast<float>(arg(c, 4))});
    ret(c, c.eax, 20);
}

void immediate_vertex_data_4ub(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_SetVertexData4ub";
    const auto channel = [&](int i) { return float(arg(c, i) & 0xFFu) / 255.0f; };
    set_immediate_attribute(device(fn), fn, arg(c, 0), {channel(1), channel(2), channel(3), channel(4)});
    ret(c, c.eax, 20);
}

void end_immediate(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_End";
    Device& d = device(fn);
    const uint32_t primitive = std::exchange(d.immediate_primitive, 0);
    if (!primitive) unmodelled(fn, "an immediate-mode draw without Begin");
    Vertices& v = d.immediate_vertices;
    finish_immediate_attributes(d);
    issue_draw(c, d, fn, primitive, v, identity_sequence(v.count), false, 0, {}, true);
    st(c, device_storage() + 8, ld(c, device_storage() + 8) & ~0x1800u);
    ret(c, c.eax, 0);
}

bool read_rect_patch(rt::Context& c, uint32_t info, RectPatch& patch) {
    using gfx::rect_patch::span_count;
    if (uint64_t(info) + 28 > c.mem_size) return false;
    const uint32_t start_u = ld(c, info), start_v = ld(c, info + 4), row_stride = ld(c, info + 16);
    patch.width = ld(c, info + 8);
    patch.height = ld(c, info + 12);
    patch.basis = gfx::rect_patch::Basis(ld(c, info + 20));
    patch.order = ld(c, info + 24);
    if (!span_count(patch.basis, patch.order, patch.width) || !span_count(patch.basis, patch.order, patch.height) ||
        uint64_t(start_u) + patch.width > row_stride || uint64_t(patch.width) * patch.height > 4096) return false;
    const uint32_t vs = ld(c, device_storage() + draw_fields().vertex_shader);
    const uint32_t entry = g_d3d_addresses->streams;
    const uint32_t stride = ld(c, entry), vb = ld(c, entry + 8);
    if (!vs || uint64_t(attribute_slot(vs, 16)) > c.mem_size || !stride || !vb || uint64_t(vb) + 8 > c.mem_size) return false;
    const uint64_t stream = uint64_t(ld(c, vb + 4)) + ld(c, entry + 4);
    const uint64_t last_row = uint64_t(start_v) + patch.height - 1;
    const uint64_t last_column = uint64_t(start_u) + patch.width - 1;
    // Bound the index before multiplying by the byte stride.
    if (last_row > c.mem_size / row_stride || (last_row * row_stride + last_column) > c.mem_size / stride) return false;
    for (uint32_t n = 0; n < patch.control.size(); ++n) {
        const uint32_t slot = attribute_slot(vs, n);
        patch.generated[n] = rt::ld8(mem(c), slot + 12, 0);
        patch.source[n] = rt::ld8(mem(c), slot + 13, 0);
        if (patch.generated[n] > 2) return false;
        if (patch.generated[n]) continue;
        const uint32_t format = ld(c, slot + 8), offset = ld(c, slot + 4);
        if (format == 2) continue;
        const uint32_t bytes = attribute_bytes(format);
        if (!bytes || ld(c, slot) != 0 || uint64_t(offset) + bytes > stride ||
            stream + (last_row * row_stride + last_column) * stride + offset + bytes > c.mem_size) return false;
        auto& control = patch.control[n];
        control.resize(size_t(patch.width) * patch.height);
        for (uint32_t y = 0; y < patch.height; ++y) {
            const uint64_t first = stream + ((uint64_t(start_v) + y) * row_stride + start_u) * stride + offset;
            for (uint32_t x = 0; x < patch.width; ++x)
                convert_attribute(c.mem + first + uint64_t(x) * stride, format, control[size_t(y) * patch.width + x].data());
        }
    }
    if (patch.control[0].empty()) return false;
    for (size_t n = 0; n < patch.generated.size(); ++n)
        if (patch.generated[n] == 1 && (patch.source[n] >= patch.control.size() || patch.control[patch.source[n]].empty())) return false;
    return true;
}

bool build_rect_patch(const RectPatch& patch, Vertices& vertices, std::vector<uint32_t>& indices) {
    using namespace gfx::rect_patch;
    constexpr uint32_t max_vertices = 262144;
    const uint32_t nx = span_count(patch.basis, patch.order, patch.width), ny = span_count(patch.basis, patch.order, patch.height);
    const uint32_t step = patch.basis == Basis::Bezier ? patch.order : 1;
    std::array<float, 4> edges{};
    for (uint32_t i = 0; i < 4; ++i) {
        const float rate = patch.segments[i] / float(i % 2 ? ny : nx) + 0.5f;
        edges[i] = std::max(1.0f, patch.fractional ? rate : std::trunc(rate));
    }
    const float u = std::max(edges[0], edges[2]), v = std::max(edges[1], edges[3]);
    std::map<std::array<float, 4>, Mesh> meshes;
    for (uint32_t y = 0; y < ny; ++y)
        for (uint32_t x = 0; x < nx; ++x) {
            // Adjacent spans share the same rate along their common edge.
            const std::array<float, 4> sides = patch.fractional
                ? std::array{std::lerp(edges[0], edges[2], float(y) / float(ny)),
                             std::lerp(edges[3], edges[1], float(x + 1) / float(nx)),
                             std::lerp(edges[0], edges[2], float(y + 1) / float(ny)),
                             std::lerp(edges[3], edges[1], float(x) / float(nx))}
                : std::array{y ? u : edges[0], x + 1 == nx ? edges[1] : v, y + 1 == ny ? edges[2] : u, x ? v : edges[3]};
            auto [it, inserted] = meshes.try_emplace(sides);
            if (inserted) {
                auto mesh = patch.fractional ? tessellate_fractional(sides)
                    : tessellate({uint32_t(sides[0]), uint32_t(sides[1]), uint32_t(sides[2]), uint32_t(sides[3])});
                if (!mesh) return false;
                it->second = std::move(*mesh);
            }
            const Mesh& mesh = it->second;
            const uint32_t first = vertices.count;
            if (mesh.params.size() > max_vertices - first) return false;
            vertices.count += uint32_t(mesh.params.size());
            const size_t start = size_t(y * step) * patch.width + x * step;
            const auto position_controls = std::span(patch.control[0]).subspan(start);
            const auto guards = position_guards(position_controls, patch.width, patch.basis, patch.order);
            if (!guards) return false;
            for (const auto& uv : mesh.params) {
                const auto wu = *weights(patch.basis, patch.order, uv[0]);
                const auto wv = *weights(patch.basis, patch.order, uv[1]);
                for (uint32_t n = 0; n < patch.control.size(); ++n) {
                    Vec4 value{};
                    if (patch.generated[n] == 1) {
                        const auto src = std::span(patch.control[patch.source[n]]).subspan(start);
                        const auto point = *evaluate(src, patch.width, wu, wv);
                        const auto& a = point.du;
                        const auto& b = point.dv;
                        value = {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0], 1.0f};
                        const float length = std::hypot(value[0], value[1], value[2]);
                        if (length > 0) for (uint32_t i = 0; i < 3; ++i) value[i] /= length;
                    } else if (patch.generated[n] == 2) {
                        value = {(float(x) + uv[0]) / float(nx), (float(y) + uv[1]) / float(ny), 0.0f, 1.0f};
                    } else if (n == 0) {
                        const auto guarded = guards->sample(uv, sides, patch.fractional);
                        value = guarded ? *guarded : evaluate(position_controls, patch.width, wu, wv)->value;
                    } else if (!patch.control[n].empty()) {
                        value = evaluate(std::span(patch.control[n]).subspan(start), patch.width, wu, wv)->value;
                    } else continue;
                    if (!(vertices.mask & (1u << n))) vertices.attr[n].clear();
                    vertices.mask |= 1u << n;
                    vertices.attr[n].insert(vertices.attr[n].end(), value.begin(), value.end());
                }
            }
            for (uint32_t index : mesh.indices) indices.push_back(first + index);
        }
    return true;
}

void draw_rect_patch(rt::Context& c) {
    constexpr const char* fn = "D3DDevice_DrawRectPatch";
    constexpr uint32_t invalid_call = 0x8876086C;
    Device& d = device(fn);
    constexpr uint32_t patch_edge_style = 0x72, patch_segments = 0x73;
    const bool fractional_inputs = ld(c, rs_slot(patch_edge_style)) == 1;
    const uint32_t handle = arg(c, 0), segments = arg(c, 1), info = arg(c, 2);
    RectPatch fresh;
    const auto prior = d.rect_patches.find(handle);
    RectPatch* patch = prior == d.rect_patches.end() ? nullptr : &prior->second;
    if (info) {
        if (!read_rect_patch(c, info, fresh)) return ret(c, invalid_call, 12);
        fresh.fractional = fractional_inputs;
        patch = &fresh;
    }
    if (!patch || (segments && uint64_t(segments) + 16 > c.mem_size)) return ret(c, invalid_call, 12);
    std::array<float, 4> factors{};
    for (uint32_t i = 0; i < factors.size(); ++i) {
        const float factor = std::bit_cast<float>(ld(c, segments ? segments + 4 * i : rs_slot(patch_segments)));
        if (!(factor >= 0.0f && factor <= float(gfx::rect_patch::kMaxSegments))) return ret(c, invalid_call, 12);
        factors[i] = fractional_inputs ? factor : std::trunc(factor);
    }
    if (patch->segments != factors || !patch->vertices.count) {
        const auto saved = std::exchange(patch->segments, factors);
        Vertices vertices;
        std::vector<uint32_t> indices;
        if (!build_rect_patch(*patch, vertices, indices)) {
            patch->segments = saved;
            return ret(c, invalid_call, 12);
        }
        patch->vertices = std::move(vertices);
        patch->indices = std::move(indices);
    }
    consume_dirty_state(c, 0);
    const uint32_t mask = patch->vertices.mask, constant = patch->vertices.constant;
    issue_draw(c, d, fn, 5, patch->vertices, patch->indices, true, 0);
    // issue_draw adds the current constant registers for attributes absent
    // from the patch. Keep those dynamic even when we reuse the geometry.
    patch->vertices.mask = mask;
    patch->vertices.constant = constant;
    if (patch->vertices.count > 4096) {
        patch->vertices = {};
        patch->indices = {};
    }
    if (info && handle) d.rect_patches.insert_or_assign(handle, std::move(fresh));
    ret(c, 0, 12);
}

void delete_patch(rt::Context& c) {
    device("D3DDevice_DeletePatch").rect_patches.erase(arg(c, 0));
    ret(c, c.eax, 4);
}

// VOID D3DDevice_DrawVertices(D3DPRIMITIVETYPE, UINT StartVertex, UINT VertexCount)
void draw_vertices(rt::Context& c) {
    const char* fn = "D3DDevice_DrawVertices";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0), start = arg(c, 1), count = arg(c, 2);
    consume_dirty_state(c, 0);
    // (The sequence only for the primitives convert_primitive makes lists of.)
    const bool as_they_are = native_primitive(primitive).has_value();
    std::vector<uint32_t>& seq = identity_sequence(as_they_are ? 0 : count);
    issue_draw(c, d, fn, primitive, vertex_arrays(c, fn, 0, start, count), seq, false, start);
    ret(c, c.eax, 12);
}

void draw_vertices_up(rt::Context& c) {
    static constexpr const char* fn = "D3DDevice_DrawVerticesUP";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0), count = arg(c, 1);
    const UserVertexStream stream{arg(c, 2), arg(c, 3)};
    if (count && !stream.data) unmodelled(fn, "a null vertex pointer");
    const uint32_t dirty = ld(c, g_d3d_addresses->dirty_flags);
    st(c, g_d3d_addresses->dirty_flags, (dirty & 0xC0000050u) | ((dirty & 0x20u) ? 0x50u : 0u));
    const bool as_they_are = native_primitive(primitive).has_value();
    std::vector<uint32_t>& seq = identity_sequence(as_they_are ? 0 : count);
    // Caller-owned memory can change without a resource lock, so don't cache it in the vertex arena.
    issue_draw(c, d, fn, primitive, vertex_arrays(c, fn, 0, 0, count, &stream), seq, false, 0);
    ret(c, c.eax, 16);
}

// The lowest and highest of n 16-bit indices (unaligned) into lo and hi,
// eight at a time where the host has vectors (MSVC left the plain loop
// scalar: GBTGhoulies measured it a fiftieth of the runtime's time).
void index_bounds(const uint8_t* src, uint32_t n, uint32_t& lo, uint32_t& hi) {
    uint32_t k = 0;
#if defined(QILIN_MMX_SSE2)
    if (n >= 8) {
        // Unsigned through signed: the top bit flipped.
        const __m128i flip = _mm_set1_epi16(INT16_MIN);
        __m128i vlo = _mm_set1_epi16(0x7FFF), vhi = _mm_set1_epi16(INT16_MIN);
        for (; k + 8 <= n; k += 8) {
            const __m128i x = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 2 * size_t(k))), flip);
            vlo = _mm_min_epi16(vlo, x), vhi = _mm_max_epi16(vhi, x);
        }
        alignas(16) uint16_t l[8], h[8];
        _mm_store_si128(reinterpret_cast<__m128i*>(l), _mm_xor_si128(vlo, flip));
        _mm_store_si128(reinterpret_cast<__m128i*>(h), _mm_xor_si128(vhi, flip));
        for (int i = 0; i < 8; ++i) lo = std::min<uint32_t>(lo, l[i]), hi = std::max<uint32_t>(hi, h[i]);
    }
#elif defined(QILIN_MMX_NEON)
    if (n >= 8) {
        uint16x8_t vlo = vdupq_n_u16(0xFFFF), vhi = vdupq_n_u16(0);
        for (; k + 8 <= n; k += 8) {
            uint16_t w[8];
            std::memcpy(w, src + 2 * size_t(k), 16);
            const uint16x8_t x = vld1q_u16(w);
            vlo = vminq_u16(vlo, x), vhi = vmaxq_u16(vhi, x);
        }
        lo = std::min<uint32_t>(lo, vminvq_u16(vlo)), hi = std::max<uint32_t>(hi, vmaxvq_u16(vhi));
    }
#endif
    for (; k < n; ++k) {
        uint16_t i;
        std::memcpy(&i, src + 2 * size_t(k), 2);
        lo = std::min<uint32_t>(lo, i), hi = std::max<uint32_t>(hi, i);
    }
}

// VOID D3DDevice_DrawIndexedVertices(D3DPRIMITIVETYPE, UINT VertexCount, CONST WORD* pIndexData):
// relative to the base vertex index SetIndices left at +0x1C.
void draw_indexed_vertices(rt::Context& c) {
    const char* fn = "D3DDevice_DrawIndexedVertices";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0), count = arg(c, 1), index_data = arg(c, 2);
    const uint32_t base = ld(c, device_storage() + (early_device() ? road_rage_e3::kD3dIndexBaseOffset : kDevIndexBase));
    consume_dirty_state(c, base);
    // The whole list checked once, then read in place for its bounds,
    // eight at a time (index_bounds).
    rt::check(mem(c), index_data, uint64_t(count) * 2, 0);
    const uint8_t* src = mem(c).base + index_data;
    uint32_t lo = 0xFFFF, hi = 0;
    index_bounds(src, count, lo, hi);
    if (!count) lo = hi = 0;
    // The vertices from the lowest index on. Points, lines, line strips,
    // triangle lists and strips take the game's indices as they are, the
    // lowest taken off by the draw's base vertex; the rest are made lists
    // (convert_primitive) from the indices less the lowest.
    const bool as_they_are = native_primitive(primitive).has_value();
    std::vector<uint32_t>& indices = take_sequence(as_they_are ? 0 : count);
    if (!as_they_are) {
        uint32_t* out = indices.data();
        for (uint32_t k = 0; k < count; ++k) {
            uint16_t i;
            std::memcpy(&i, src + 2 * k, 2);
            out[k] = uint32_t(i) - lo;
        }
    }
    Vertices& v = vertex_arrays(c, fn, base, lo, count ? hi - lo + 1 : 0);
    RawIndices raw;
    if (as_they_are && count) raw = {src, count, -int32_t(lo)};
    issue_draw(c, d, fn, primitive, v, indices, true, base + lo, raw);
    ret(c, c.eax, 12);
}


struct D3dFn {
    const char* name;
    uint32_t arg_bytes;  // the original's stdcall argument bytes, as its ret n pops them (checked against xdk_ret_bytes.inc)
    HleFn fn;
};
// The Road Rage native D3D functions, by name. Everything else of D3D the
// game reaches is lifted (game.hpp) or stops the runtime when called.
constexpr D3dFn kD3d[] = {
    {"Direct3D_CreateDevice", 24, create_device},
    {"D3DDevice_Reset", 4, reset},
    {"D3DDevice_Release", 0, device_release},
    {"D3DDevice_SetGammaRamp", 8, set_gamma_ramp},
    {"D3DDevice_Clear", 24, clear},
    {"D3DDevice_DrawVertices", 12, draw_vertices},
    {"D3DDevice_DrawIndexedVertices", 12, draw_indexed_vertices},
    {"D3DDevice_DrawRectPatch", 12, draw_rect_patch},
    {"D3DDevice_DeletePatch", 4, delete_patch},
    {"D3DDevice_CopyRects", 20, copy_rects},
    {"D3DDevice_Swap", 4, swap},
    {"D3DDevice_SetTile", 8, set_tile},
    {"D3DDevice_MakeSpace", 0, make_space},
    {"CDevice_KickOff", 0, kick_off},
    {"D3D_KickOffAndWaitForIdle", 0, kick_off_and_wait},
    {"D3DDevice_BlockUntilIdle", 0, kick_off_and_wait},
    {"D3DDevice_BlockUntilVerticalBlank", 0, block_until_vblank},
    {"D3DDevice_BeginVisibilityTest", 0, begin_visibility_test},
    {"D3DDevice_EndVisibilityTest", 4, end_visibility_test},
    {"D3DDevice_GetVisibilityTestResult", 12, get_visibility_test_result},
    {"D3D_BlockOnTime", 8, block_on_time},
    {"D3D_BlockOnResource", 4, block_on_resource},
    {"D3DVertexBuffer_Lock", 20, vertex_buffer_lock},
    {"D3DPalette_Lock", 12, palette_lock},
};
// And by address, the ones XbSymbolDatabase doesn't name in this build.
struct D3dAt {
    uint32_t address;
    const char* name;
    HleFn fn;
};
constexpr D3dAt kD3dAt[] = {
    {0x15E2D0, "D3D push-buffer reservation (0x15E2D0)", make_requested_space},
    {0x15E3B0, "D3D wait for a resource (0x15E3B0)", block_on_resource},
};

D3dConfig& config_storage() {
    static D3dConfig cfg;
    return cfg;
}

struct D3dBootHooks {
    uint32_t create, clear, tile, space, requested_space, resource_wait, swap;
    HleFn reserve = make_requested_space_from_global;
    HleFn make_room = make_space;
};

void register_d3d_boot(const D3dConfig& config, const D3dAddresses& addresses, D3dBootHooks hooks) {
    g_d3d_addresses = &addresses;
    config_storage() = config;
    register_hle(hooks.create, "Direct3D_CreateDevice", create_device);
    register_hle(hooks.clear, "D3DDevice_Clear", clear);
    register_hle(hooks.tile, "D3DDevice_SetTile", set_tile);
    register_hle(hooks.space, "D3DDevice_MakeSpace", hooks.make_room);
    register_hle(hooks.requested_space, "D3D push-buffer reservation", hooks.reserve);
    register_hle(hooks.resource_wait, "D3D_BlockOnResource", block_on_resource);
    register_hle(hooks.swap, "D3DDevice_Swap", swap);
    // SDL events go through the menu-aware handler on the main thread.
    add_idle_hook([](rt::Context&) { pump_player_window(); });
    if (addresses.vblank_callback_offset) {
        add_idle_hook([](rt::Context& c) {
            if (g_device) service_vblank(c, *g_device);
        });
    }
}

}  // namespace


const D3dConfig& d3d_config() { return config_storage(); }

void shutdown_d3d() {
    // The device belongs to the process through g_device, a raw pointer that
    // nothing destroyed: std::exit, which ends a run, runs no destructor
    // for it. Destroyed here, the menu goes first, then the renderer, which
    // joins its pipeline-library and pipeline-builder threads, waits for the
    // GPU, saves the pipeline cache (its exit-time save then has nothing to
    // do) and frees its Vulkan objects, the surface before the window.
    std::unique_ptr<Device> owned(std::exchange(g_device, nullptr));
    if (!owned) return;
    if (owned->config.input) owned->config.input->stop_rumble();
    owned.reset();
    gfx::finish_png_writes();  // dumped and captured frames still being compressed
    gfx::capture::abandon();   // an F9 capture not finished: its trace closed, its folder named
}

void shutdown_player() {
    start_done();
    finish_file_work();  // files the game wrote still being closed, and the save history's copies
    if (platform::Input* input = config_storage().input) input->stop_rumble();
    shutdown_dsound();  // the mixer joined and a --dump-audio file finished, before the sound device goes
    shutdown_d3d();     // before the window and the controllers
    quit_done();        // a Windows sign-out waits no longer for the game
}

void register_dark_summit_d3d(const D3dConfig& config) {
    g_d3d_addresses = &kDarkSummitD3d;
    config_storage() = config;
    add_idle_hook([](rt::Context& c) {
        pump_player_window();
        if (g_device) service_vblank(c, *g_device);
    });
    register_hle(dark_summit::kD3dCreateDevice, "Direct3D_CreateDevice", create_device);
    register_hle(dark_summit::kD3dReset, "D3DDevice_Reset", reset);
    register_hle(dark_summit::kD3dRelease, "D3DDevice_Release", device_release);
    register_hle(dark_summit::kD3dClear, "D3DDevice_Clear", clear);
    register_hle(dark_summit::kD3dCopyRects, "D3DDevice_CopyRects", copy_rects);
    register_hle(dark_summit::kD3dSetTile, "D3DDevice_SetTile", set_tile);
    register_hle(dark_summit::kD3dMakeSpace, "D3DDevice_MakeSpace", make_space);
    register_hle(dark_summit::kD3dMakeRequestedSpace, "D3D push-buffer reservation", make_requested_space);
    register_hle(dark_summit::kD3dKickOff, "CDevice_KickOff", kick_off);
    register_hle(dark_summit::kD3dKickOffAndWait, "D3D_KickOffAndWaitForIdle", kick_off_and_wait);
    register_hle(dark_summit::kD3dBlockUntilIdle, "D3DDevice_BlockUntilIdle", kick_off_and_wait);
    register_hle(dark_summit::kD3dBlockUntilVerticalBlank, "D3DDevice_BlockUntilVerticalBlank", block_until_vblank);
    register_hle(dark_summit::kD3dIsBusy, "D3DDevice_IsBusy", is_busy);
    register_hle(dark_summit::kD3dBlockOnTime, "D3D_BlockOnTime", block_on_time);
    register_hle(dark_summit::kD3dVertexBufferLock, "D3DVertexBuffer_Lock", vertex_buffer_lock);
    register_hle(dark_summit::kD3dSetGammaRamp, "D3DDevice_SetGammaRamp", set_gamma_ramp);
    register_hle(dark_summit::kD3dSwap, "D3DDevice_Swap", swap);
    register_hle(dark_summit::kD3dSetFlickerFilter, "D3DDevice_SetFlickerFilter", tv_encoder_filter);
    register_hle(dark_summit::kD3dSetSoftDisplayFilter, "D3DDevice_SetSoftDisplayFilter", tv_encoder_filter);
    register_hle(dark_summit::kD3dBlockOnResource, "D3D_BlockOnResource", block_on_resource);
    register_hle(dark_summit::kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices);
    register_hle(dark_summit::kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices);
    register_hle(0x168130, "D3DDevice_DrawRectPatch", draw_rect_patch);
    register_hle(0x1688E0, "D3DDevice_DeletePatch", delete_patch);
    register_hle(dark_summit::kD3dBeginVisibilityTest, "D3DDevice_BeginVisibilityTest", begin_visibility_test);
    register_hle(dark_summit::kD3dEndVisibilityTest, "D3DDevice_EndVisibilityTest", end_visibility_test);
    register_hle(dark_summit::kD3dGetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", get_visibility_test_result);
}

void register_road_rage_e3_d3d(const D3dConfig& config) {
    using namespace road_rage_e3;
    g_d3d_addresses = &kRoadRageE3D3d;
    config_storage() = config;
    add_idle_hook([](rt::Context&) { pump_player_window(); });
    register_hle(kD3dCreateDevice, "Direct3D_CreateDevice", create_device);
    register_hle(kD3dReset, "D3DDevice_Reset", reset);
    register_hle(kD3dRelease, "D3DDevice_Release", device_release);
    register_hle(kD3dClear, "D3DDevice_Clear", clear);
    register_hle(kD3dCopyRects, "D3DDevice_CopyRects", copy_rects);
    register_hle(kD3dPresent, "D3DDevice_Present", present);
    register_hle(kD3dSetGammaRamp, "D3DDevice_SetGammaRamp", set_gamma_ramp);
    register_hle(kD3dSetTile, "D3DDevice_SetTile", set_tile);
    register_hle(kD3dMakeSpace, "CDevice_MakeSpace", make_space);
    register_hle(kD3dKickOff, "CDevice_KickOff", kick_off);
    register_hle(kD3dKickOffAndWait, "D3D_KickOffAndWaitForIdle", kick_off_and_wait);
    register_hle(kD3dBlockOnTime, "D3D_BlockOnTime", block_on_time_early);
    register_hle(kD3dBlockOnResource, "D3D_BlockOnResource", block_on_resource);
    register_hle(kD3dVertexBufferLock, "D3DVertexBuffer_Lock", vertex_buffer_lock);
    register_hle(kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices);
    register_hle(kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices);
    register_hle(kD3dDrawRectPatch, "D3DDevice_DrawRectPatch", draw_rect_patch);
    register_hle(kD3dDeletePatch, "D3DDevice_DeletePatch", delete_patch);
    register_hle(kD3dBeginVisibilityTest, "D3DDevice_BeginVisibilityTest", begin_visibility_test);
    register_hle(kD3dEndVisibilityTest, "D3DDevice_EndVisibilityTest", end_visibility_test);
    register_hle(kD3dGetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", get_visibility_test_result);
}

void register_scarface_d3d(const D3dConfig& config) {
    register_hle(scarface::kD3dReset, "D3DDevice_Reset", reset);
    register_hle(scarface::kD3dRelease, "D3DDevice_Release", device_release);
    register_d3d_boot(config, kScarfaceD3d, {scarface::kD3dCreateDevice, scarface::kD3dClear,
        scarface::kD3dSetTile, scarface::kD3dMakeSpace, scarface::kD3dMakeRequestedSpace,
        scarface::kD3dBlockOnResource, scarface::kD3dSwap});
    register_hle(scarface::kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices);
    register_hle(scarface::kD3dDrawVerticesUp, "D3DDevice_DrawVerticesUP", draw_vertices_up);
    register_hle(scarface::kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices);
    register_hle(scarface::kD3dSetGammaRamp, "D3DDevice_SetGammaRamp", set_gamma_ramp);
    register_hle(scarface::kD3dCopyRects, "D3DDevice_CopyRects", copy_rects);
    register_hle(scarface::kD3dVertexBufferLock, "D3DVertexBuffer_Lock2", resource_lock2);
    register_hle(scarface::kD3dPaletteLock, "D3DPalette_Lock2", resource_lock2);
    register_hle(scarface::kD3dBlockUntilIdle, "D3DDevice_BlockUntilIdle", kick_off_and_wait);
    register_hle(scarface::kD3dBlockUntilVerticalBlank, "D3DDevice_BlockUntilVerticalBlank", block_until_vblank);
    register_hle(scarface::kD3dSetVertexConstant1, "D3DDevice_SetVertexShaderConstant1", scarface_vs_constant_1);
    register_hle(scarface::kD3dSetVertexConstantN, "D3DDevice_SetVertexShaderConstantNotInline", scarface_vs_constant_n);
    register_hle(scarface::kD3dBeginVisibilityTest, "D3DDevice_BeginVisibilityTest", begin_visibility_test);
    register_hle(scarface::kD3dEndVisibilityTest, "D3DDevice_EndVisibilityTest", end_visibility_test);
    register_hle(scarface::kD3dGetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", get_visibility_test_result);
}

void register_crash_tag_team_racing_d3d(const D3dConfig& config) {
    register_hle(crash_d3d::kD3dReset, "D3DDevice_Reset", reset);
    register_hle(crash_d3d::kD3dRelease, "D3DDevice_Release", device_release);
    register_d3d_boot(config, kCrashD3d, {crash_d3d::kD3dCreateDevice, crash_d3d::kD3dClear,
        crash_d3d::kD3dSetTile, crash_d3d::kD3dMakeSpace, crash_d3d::kD3dMakeRequestedSpace,
        crash_d3d::kD3dBlockOnResource, crash_d3d::kD3dSwap});
    register_hle(crash_d3d::kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices);
    register_hle(crash_d3d::kD3dDrawVerticesUp, "D3DDevice_DrawVerticesUP", draw_vertices_up);
    register_hle(crash_d3d::kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices);
    register_hle(crash_d3d::kD3dCopyRects, "D3DDevice_CopyRects", copy_rects);
    register_hle(crash_d3d::kD3dSetGammaRamp, "D3DDevice_SetGammaRamp", set_gamma_ramp);
    register_hle(crash_d3d::kD3dBlockUntilIdle, "D3DDevice_BlockUntilIdle", kick_off_and_wait);
    register_hle(crash_d3d::kD3dBlockUntilVerticalBlank, "D3DDevice_BlockUntilVerticalBlank", block_until_vblank);
    register_hle(crash_d3d::kD3dBeginVisibilityTest, "D3DDevice_BeginVisibilityTest", begin_visibility_test);
    register_hle(crash_d3d::kD3dEndVisibilityTest, "D3DDevice_EndVisibilityTest", end_visibility_test);
    register_hle(crash_d3d::kD3dGetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", get_visibility_test_result);
    register_hle(crash_d3d::kD3dVertexBufferLock, "D3DVertexBuffer_Lock2", resource_lock2);
    register_hle(crash_d3d::kD3dPaletteLock, "D3DPalette_Lock2", resource_lock2);
}

namespace {

// What one release of Hit & Run has at its own addresses; the handlers are shared.
struct HitAndRunCall {
    uint32_t pal, usa;
    const char* name;
    HleFn fn;
};
constexpr HitAndRunCall kHitAndRunD3dCalls[] = {
    // PDDI's display-mode search caches a widescreen bit independently of
    // Xbox EEPROM flags. Keep its IsWidescreen query at the selected boot
    // mode so SuperCam and newly created Pure3D cameras agree.
    {hit_and_run::kDisplayIsWidescreen, hit_and_run_usa::kDisplayIsWidescreen, "PDDI display widescreen mode", [](rt::Context& c) {
        const float native = config_storage().native_aspect;
        const uint32_t wide = native > 0 ? uint32_t(native >= 1.7f) : rt::ld8(mem(c), c.ecx + 0x490, 0);
        ret(c, (c.eax & 0xFFFFFF00u) | wide, 0);
    }},
    {hit_and_run::kD3dDeviceReset, hit_and_run_usa::kD3dDeviceReset, "D3DDevice_Reset", reset},
    {hit_and_run::kD3dDeviceRelease, hit_and_run_usa::kD3dDeviceRelease, "D3DDevice_Release", device_release},
    {hit_and_run::kD3dKickOffAndWait, hit_and_run_usa::kD3dKickOffAndWait, "D3D_KickOffAndWaitForIdle", kick_off_and_wait},
    {hit_and_run::kD3dDrawVertices, hit_and_run_usa::kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices},
    {hit_and_run::kD3dDrawIndexed, hit_and_run_usa::kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices},
    {hit_and_run::kD3dBegin, hit_and_run_usa::kD3dBegin, "D3DDevice_Begin", begin_immediate},
    {hit_and_run::kD3dEnd, hit_and_run_usa::kD3dEnd, "D3DDevice_End", end_immediate},
    {hit_and_run::kD3dSetVertexData2f, hit_and_run_usa::kD3dSetVertexData2f, "D3DDevice_SetVertexData2f", immediate_vertex_data_2f},
    {hit_and_run::kD3dSetVertexData4f, hit_and_run_usa::kD3dSetVertexData4f, "D3DDevice_SetVertexData4f", immediate_vertex_data_4f},
    {hit_and_run::kD3dSetVertexData4ub, hit_and_run_usa::kD3dSetVertexData4ub, "D3DDevice_SetVertexData4ub", immediate_vertex_data_4ub},
    {hit_and_run::kD3dCopyRects, hit_and_run_usa::kD3dCopyRects, "D3DDevice_CopyRects", copy_rects},
    {hit_and_run::kD3dSetGammaRamp, hit_and_run_usa::kD3dSetGammaRamp, "D3DDevice_SetGammaRamp", set_gamma_ramp},
    {hit_and_run::kD3dVertexBufferLock, hit_and_run_usa::kD3dVertexBufferLock, "D3DVertexBuffer_Lock2", resource_lock2},
    {hit_and_run::kD3dPaletteLock, hit_and_run_usa::kD3dPaletteLock, "D3DPalette_Lock2", resource_lock2},
    {hit_and_run::kD3dBlockUntilVerticalBlank, hit_and_run_usa::kD3dBlockUntilVerticalBlank, "D3DDevice_BlockUntilVerticalBlank", block_until_vblank},
    {hit_and_run::kD3dBeginVisibilityTest, hit_and_run_usa::kD3dBeginVisibilityTest, "D3DDevice_BeginVisibilityTest", begin_visibility_test},
    {hit_and_run::kD3dEndVisibilityTest, hit_and_run_usa::kD3dEndVisibilityTest, "D3DDevice_EndVisibilityTest", end_visibility_test},
    {hit_and_run::kD3dGetVisibilityTestResult, hit_and_run_usa::kD3dGetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", get_visibility_test_result},
};

}  // namespace

void register_hit_and_run_d3d(const D3dConfig& config) {
    hit_and_run_select_release(false);
    register_d3d_boot(config, kHitAndRunD3d, {hit_and_run::kD3dCreateDevice, hit_and_run::kD3dClear,
        hit_and_run::kD3dSetTile, hit_and_run::kD3dMakeSpace, hit_and_run::kD3dMakeRequestedSpace,
        hit_and_run::kD3dBlockOnResource, hit_and_run::kD3dSwap, make_requested_space_pal, make_space_pal});
    for (const HitAndRunCall& call : kHitAndRunD3dCalls) register_hle(call.pal, call.name, call.fn);
}

void register_hit_and_run_usa_d3d(const D3dConfig& config) {
    hit_and_run_select_release(true);
    register_d3d_boot(config, kHitAndRunUsaD3d, {hit_and_run_usa::kD3dCreateDevice, hit_and_run_usa::kD3dClear,
        hit_and_run_usa::kD3dSetTile, hit_and_run_usa::kD3dMakeSpace, hit_and_run_usa::kD3dMakeRequestedSpace,
        hit_and_run_usa::kD3dBlockOnResource, hit_and_run_usa::kD3dSwap, make_requested_space_pal, make_space_pal});
    for (const HitAndRunCall& call : kHitAndRunD3dCalls) register_hle(call.usa, call.name, call.fn);
}

namespace {

// D3D's globals in this build, by name (XbSymbolDatabase's): the device
// pointer, the stream, texture-stage and render-state tables, and the dirty
// flags just before the texture-stage table, as XDK 4034's D3D8 lays them
// out. A stop names one that is missing or laid out otherwise.
void find_road_rage_d3d_globals() {
    const auto fail = [](const std::string& why) {
        qilin::log_error("qilin: %s\n", why.c_str());
        std::abort();
    };
    const auto symbol = [&](const char* name) {
        const XdkSymbol* s = xdk_symbol(name);
        if (!s) fail(strf("D3D's %s isn't among this build's XDK symbols", name));
        return s ? s->address : 0u;
    };
    D3dAddresses& a = kRoadRageD3d;
    a.global_device = symbol("D3D_g_pDevice");
    a.streams = symbol("D3D_g_Stream");
    a.texture_states = symbol("D3D_g_DeferredTextureState");
    a.render_states = symbol("D3D_g_RenderState");
    a.dirty_flags = a.texture_states - 8;
    // The complex render states follow the simple ones: D3DRS_PSTEXTUREMODES, 117 in XDK 4034's numbering.
    if (const uint32_t complex = symbol("D3D_g_ComplexRenderState"); complex != a.render_states + 4 * 117)
        fail(strf("D3D's D3D_g_ComplexRenderState is at %08X, not at %08X where XDK 4034's layout puts it", complex, a.render_states + 4 * 117));
}

}  // namespace

void register_d3d(const D3dConfig& config) {
    find_road_rage_d3d_globals();
    g_d3d_addresses = &kRoadRageD3d;
    config_storage() = config;
    add_idle_hook([](rt::Context& c) {
        if (!g_device) return;
        Device& d = *g_device;
        pump_window(d);
        // Pixels the title writes into a frame buffer while it waits (no draws, no Swap).
#if defined(QILIN_IOS)
        if (d.config.window && d.config.window->in_background()) return;
#endif
        const auto now = host::clock::now();
        if ((d.supplied_depth_hash || !d.cpu_frames.empty()) && now - d.cpu_frames_checked >= std::chrono::milliseconds(16)) {
            d.cpu_frames_checked = now;
            flush_cpu_frames(c, d);
        }
    });
    // By name, at this build's addresses. Each must be in this build (the
    // list is this build's), and one whose arguments differ from what the
    // replacement pops would unbalance the stack: both stop here.
    const auto place = [](const char* name, uint32_t arg_bytes, HleFn fn) {
        const XdkSymbol* s = xdk_symbol(name);
        if (!s) {
            qilin::log_error("qilin: D3D replacement %s: this build has no such function\n", name);
            std::abort();
        }
        const int pops = xdk_ret_bytes(name);
        if (pops >= 0 && uint32_t(pops) != arg_bytes) {
            qilin::log_error("qilin: D3D replacement %s pops %u argument bytes, this build's function %d\n", name, arg_bytes, pops);
            std::abort();
        }
        register_hle(s->address, name, fn);
    };
    for (const D3dFn& f : kD3d) place(f.name, f.arg_bytes, f.fn);
    for (const D3dAt& f : kD3dAt) register_hle(f.address, f.name, f.fn);
}

}  // namespace qilin::host

