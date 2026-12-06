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
#include <algorithm>
#include <array>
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
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "capture.hpp"
#include "gfx.hpp"
#include "nv2a_shaders.hpp"
#include "texture.hpp"
#include "vsh.hpp"
#include "clock.hpp"
#include "host.hpp"
#include "dark_summit_build.hpp"
#include "sched.hpp"
#include "window.hpp"
#include "input.hpp"
#include "menu.hpp"
#include "path.hpp"
#include "settings.hpp"
#include "strf.hpp"
#include "texture_packs.hpp"
#if defined(QILIN_IOS)
#include "ios.hpp"
#endif

namespace qilin::host {

namespace {

// ---------------------------------------------------------------- guest layout
// D3D's globals.
// The SDK's device and state globals have different addresses in each XBE.
struct D3dAddresses {
    uint32_t device, global_device, global_device_copy;
    uint32_t push_buffer_size, kickoff_size, device_made, dirty_flags, fixed_function_shader;
    uint32_t initial_methods, init_frame_buffers, default_state, set_vertex_shader, set_render_target;
    uint32_t streams, texture_states, render_states;
    uint32_t fog_flat, fog_exp, fog_exp2;
    uint32_t passthrough_no_fog, passthrough_ortho, passthrough_perspective;
};

constexpr D3dAddresses kRoadRageD3d{
    0x175A50, 0x1786B0, 0x1786B4,
    0x1786BC, 0x1786B8, 0x176004, 0x1788B8, 0x178780,
    0x159110, 0x1593D0, 0x1591F0, 0x15D780, 0x15B7B0,
    0x1786C0, 0x1788C0, 0x178AC0,
    0x17557C, 0x1C1998, 0x1C1994,
    0x1749D8, 0x174928, 0x174868,
};
constexpr D3dAddresses kDarkSummitD3d{
    0x177CB0, 0x17A910, 0x17A914,
    0x17AD84, 0x17AD80, 0x178264, 0x17A930, 0x177B90,
    dark_summit::kD3dInitialMethods, dark_summit::kD3dInitFrameBuffers, dark_summit::kD3dDefaultState,
    dark_summit::kD3dSetVertexShader, dark_summit::kD3dSetRenderTarget,
    0x177AD0, 0x17A938, 0x17AB38,
    0x177604, 0x1C429C, 0x1C4298,
    0x176848, 0x176798, 0x1766D8,
};

const D3dAddresses* g_d3d_addresses = &kRoadRageD3d;
uint32_t device_storage() { return g_d3d_addresses->device; }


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

constexpr uint32_t kFmtR5G6B5 = 0x05, kFmtLinR5G6B5 = 0x11,
                   kFmtA8R8G8B8 = 0x06, kFmtX8R8G8B8 = 0x07, kFmtLinA8R8G8B8 = 0x12, kFmtLinX8R8G8B8 = 0x1E,
                   kFmtD24S8 = 0x2A, kFmtD16 = 0x2C, kFmtLinD24S8 = 0x2E, kFmtLinD16 = 0x30;
constexpr bool is_rgb565(uint32_t format) { return format == kFmtR5G6B5 || format == kFmtLinR5G6B5; }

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

// A small direct-mapped table in front of a node-based map: a key's entry
// found again without walking the map's bucket and list (a draw looks up
// each texture and vertex run; the map is a few cache misses a time). The
// map's entries mustn't move while they're here: clear() when any is erased.
template <class V>
struct FrontCache {
    struct Slot {
        uint64_t key = 0;
        V* value = nullptr;
    };
    std::array<Slot, 256> slots{};
    template <class Map>
    V& get(Map& map, uint64_t key) {
        Slot& s = slots[KeyHash{}(key) & 255];
        if (s.value && s.key == key) return *s.value;
        V& v = map[key];
        s.key = key, s.value = &v;
        return v;
    }
    void clear() { slots.fill({}); }
};

struct Device {
    std::unique_ptr<gfx::Renderer> renderer;
    std::unique_ptr<ui::Menu> menu;  // the settings menu, once the window has shown a frame
    gfx::Picture picture;            // how frames are shown (the settings)
    bool settings_changed = false;   // by the menu, since the last frame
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
    std::chrono::steady_clock::time_point next_frame{};    // the next frame's time, pacing without vsync
    std::chrono::steady_clock::time_point last_refresh{};  // when the last early acquire returned (the display's refresh)
    std::chrono::steady_clock::time_point last_shown{};    // the last Swap's present (the frame rate counter)
    // The flat draws' extents in the frame buffer (x0, x1, y0, y1, the
    // game's pixels), this frame's and the last's: a line of text the game
    // draws in pieces moves as one when the HUD is re-anchored.
    std::vector<std::array<float, 4>> flat_now, flat_before;
    // A flat draw in a viewport of its own (the race's map) this frame, and
    // the last: without one, the frame is the front end's (flat placement).
    bool race_now = false, race_before = false;
    std::vector<uint32_t> frame_buffers;  // guest surfaces; frame_buffers[i] is the renderer's buffer i
    // Frame buffers the CPU locked (cpu_frames below): the renderer's
    // buffer index and the hash of guest memory as the image was copied there.
    struct CpuFrame {
        uint32_t index;
        uint64_t hash;
    };
    std::vector<CpuFrame> cpu_frames;
    std::chrono::steady_clock::time_point cpu_frames_checked;
    uint32_t depth = 0;  // the device's own depth-stencil surface, or 0
    uint32_t vblanks = 0, swaps = 0;
    uint64_t frames_shown = 0;  // presented by Swap (--dump-frames, --frames)
    // Bumped whenever the CPU may have changed a resource's memory: a lock
    // or a destroy (both reach D3D_BlockOnResource), or a CopyRects. A
    // render target's memory is compared again only after one of these,
    // or once a frame (as textures are).
    uint32_t memory_epoch = 0;
    std::chrono::steady_clock::time_point frame_began{};  // for the long-frame log
    std::chrono::steady_clock::time_point epoch;  // vblank 0
    uint8_t gamma[3][256];
    uint32_t push_sink = 0;  // where D3D's own code (the lifted setters) writes GPU methods; never read
    // The GPU's vertex attribute registers, which a draw reads for an
    // attribute its vertices lack: SetVertexShader sets the colour ones for
    // a fixed-function shader (absent_colour_registers).
    float attribute_values[16][4] = {};
    uint32_t attributes_written = 0;
    // Shaders made so far, by key, and textures uploaded, by their header and address.
    std::unordered_map<uint64_t, std::vector<uint32_t>, KeyHash> shaders;
    // What each was made from, for the renderer's pipeline library (gfx::DrawCmd::vs_program).
    std::unordered_map<uint64_t, gfx::vsh::Program, KeyHash> vs_programs;
    std::unordered_map<uint64_t, gfx::nv2a::CombinerSetup, KeyHash> fs_setups;
    // Programs that place vertices by one matrix, oPos = (v0·c[n], …, v0·c[n+3])
    // as the first four instructions: n (0-191), or -1.
    std::unordered_map<uint64_t, int, KeyHash> position_matrix;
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
    } last_vs;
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
        uint32_t checked = ~0u;  // the frame the texels were last compared
        uint32_t seen = 0;       // track.gen when they were last found the same (0: compare)
        uint32_t dims = 2;
        bool linear = false;
        uint32_t width = 0, height = 0, depth = 1;
        // Texture packs (texture_packs.hpp): the packs' generation it was last
        // decoded at, its name while its replacement is being read, and
        // whether a replacement is what the GPU has.
        uint64_t pack_generation = 0;
        std::string pack_waiting;
        bool pack_replaced = false;
        // Its texels' changes within half a second of the one before, in a
        // row (a movie's frames): from three, not dumped until it rests
        // (Billy Hatcher's rule).
        uint32_t pack_churn = 0, pack_changed = 0;
    };
    std::unordered_map<uint64_t, CachedTexture, KeyHash> textures;  // (never erased)
    FrontCache<CachedTexture> textures_front;
    // A vertex buffer as the write tracking (Tracking, below) knows it.
    struct TrackedBuffer {
        uint32_t gen = 0;  // its last lock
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
        uint32_t seen = 0;               // track.gen when they were last found the same (0: compare)
    };
    std::unordered_map<uint64_t, VertexRun, KeyHash> vertex_runs;
    uint32_t arena_full = 0;  // runs converted for their draw only, for want of room in the arena
    FrontCache<VertexRun> vertex_runs_front;  // cleared when a run is erased
    // Textures the game renders into: the renderer's image for each, by the
    // guest address of its texels. Their texels live on the GPU; guest
    // memory keeps what the CPU last put there, hashed, so a CPU write (the
    // memory reused for another resource) takes over from the GPU's image.
    struct TargetTexture {
        CachedTexture texture;  // the renderer's id, the shape
        uint32_t format = 0;
        uint64_t guest = 0;     // hash of the guest bytes when last rendered
        uint32_t pitch = 0;     // bytes a row, for a linear one
        uint32_t checked_swap = ~0u, checked_epoch = ~0u;  // when guest was last compared with the memory
    };
    std::map<uint32_t, TargetTexture> targets;
    // Depth surfaces other than the device's, as the renderer's depth
    // targets, by the guest address of their data.
    struct DepthTarget {
        uint32_t id = 0, width = 0, height = 0;
        bool linear = false;
        uint64_t drawn = 0;   // bumped each time it's bound: what it holds may have changed
        uint64_t guest = 0;   // hash of its guest memory, which the GPU never writes
        uint32_t checked_swap = ~0u, checked_epoch = ~0u;
        // Its depth and stencil as the console's memory holds them, for draws
        // that read the surface as an A8R8G8B8 texture (depth_texture).
        CachedTexture packed;
        uint64_t packed_drawn = ~0ull;
    };
    std::map<uint32_t, DepthTarget> depth_targets;
    std::vector<std::string> said;  // notices given once
    // Which resources' memory the CPU may have written, from the game's own
    // use of Direct3D (track_*, "What the CPU writes" below).
    struct Tracking {
        uint32_t gen = 1;                   // bumped by each write event
        std::vector<uint32_t> page_gen;     // each 4 KB page's last write event
        uint32_t paged = 0;                 // the last event over pages (or everything)
        uint32_t everything = 0;            // a write event whose extent isn't known: everything before it is stale
        std::map<uint32_t, uint32_t> freed;    // [lo, hi): a destroyed resource's memory, anyone's until locked again
        std::map<uint32_t, uint32_t> foreign;  // [lo, hi): locked by a thread that doesn't draw
        std::unordered_map<uint32_t, TrackedBuffer, KeyHash> buffers;  // vertex buffers, by their data's address (never erased: runs point into it)
        uint32_t draw_thread = 0;           // the guest thread (its TIB) that made the device and draws
        bool exact = true;                  // false once another thread draws: every resource compared each frame
    } track;
    TexturePacks packs;  // replacements and dumps (texture_packs.hpp; the settings' texture_packs and dump_textures)
};
Device* g_device = nullptr;
void apply_settings(Device& d, const platform::Settings& s);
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
// after the presentation interval. The game sets no vblank callback
// (D3DDevice_SetVerticalBlankCallback isn't called), so the count is only
// the frame clock here.
constexpr double kVblankHz = 60000.0 / 1001.0;

uint32_t vblanks_elapsed(const Device& d) {
    const double s = std::chrono::duration<double>(host::clock::now() - d.epoch).count();
    return uint32_t(s * kVblankHz);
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
// QILIN_POKE=frame:addr=value[,addr=value...] (hexadecimal, 32-bit words)
// writes guest memory once at that frame (to unlock a place the script
// can't reach yet). Neither is set in normal use.
void debug_memory(rt::Context& c, const Device& d) {
    static const std::string dump_value = qilin::environment_utf8("QILIN_DUMP_RAM");  // its file named in UTF-8
    static const char* dump = dump_value.empty() ? nullptr : dump_value.c_str();
    static const char* poke = std::getenv("QILIN_POKE");
    if (dump && d.frames_shown == std::strtoull(dump, nullptr, 10)) {
        const char* comma = std::strchr(dump, ',');
        if (!comma) unmodelled("QILIN_DUMP_RAM", "a value without ,file");
        FILE* f = qilin::open_file(qilin::native_path(comma + 1), "wb");
        if (!f || std::fwrite(c.mem, 1, c.mem_size, f) != c.mem_size) unmodelled("QILIN_DUMP_RAM", strf("writing %s", comma + 1));
        std::fclose(f);
    }
    if (poke && d.frames_shown >= std::strtoull(poke, nullptr, 10)) {
        const char* p = std::strchr(poke, ':');
        if (!p) unmodelled("QILIN_POKE", "a value without frame:");
        for (++p; *p;) {
            char* end = nullptr;
            const uint32_t addr = uint32_t(std::strtoul(p, &end, 16));
            if (*end != '=') unmodelled("QILIN_POKE", "an entry without addr=value");
            const uint32_t value = uint32_t(std::strtoul(end + 1, &end, 16));
            rt::st32(mem(c), addr, value, 0);
            p = *end == ',' ? end + 1 : end;
            if (*end && *end != ',') unmodelled("QILIN_POKE", "entries not separated by commas");
        }
        poke = nullptr;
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
void frame_pacing(rt::Context& c, Device& d) {
    debug_memory(c, d);
    using Rate = platform::Settings::FrameRate;
    using Clock = std::chrono::steady_clock;
    if (d.frame_rate == Rate::Original) {
        const uint32_t target = std::max(d.vblanks + d.interval, vblanks_elapsed(d) + 1);
        // The thread blocks until then, as on the console: other guest threads run.
        host::sched::sleep_until(d.epoch + std::chrono::duration_cast<Clock::duration>(
                                               std::chrono::duration<double>(double(target) / kVblankHz)));
        d.vblanks = target;
        return;
    }
    float hz = d.config.window ? d.config.window->refresh_rate() : 0.0f;
    if (hz < 24.0f || hz > 1000.0f) hz = float(kVblankHz);
    if (d.frame_rate == Rate::Sixty) hz = std::min(hz, float(kVblankHz));
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz));
    const auto now = Clock::now();
    bool by_display = false;
    if (d.picture.vsync && d.config.window && d.frame_rate != Rate::Sixty) {
        const auto before_refresh = d.last_refresh + period - std::chrono::microseconds(1500);
        host::sched::sleep_until(std::max(now + kYield, before_refresh));
        by_display = d.renderer->acquire_early();
        if (by_display) d.last_refresh = Clock::now();
    }
    if (!by_display) {
        auto wake = now + kYield;
        if (d.frame_rate == Rate::Display || d.frame_rate == Rate::Sixty) {
            d.next_frame += period;
            if (d.next_frame < now - period || d.next_frame > now + 2 * period) d.next_frame = now;  // fell behind, or a new start
            wake = std::max(wake, d.next_frame);
        }
        if (wake > Clock::now()) host::sched::sleep_until(wake);
    }
    d.vblanks = std::max(d.vblanks, vblanks_elapsed(d));
}

// ---------------------------------------------------------------- frames out
void deliver_frame(Device& d) {
    const uint64_t n = ++d.frames_shown;
    frame_shown();
    static const std::string trace_dump = qilin::environment_utf8("QILIN_TRACE_DUMP");  // a folder, in UTF-8
    static const char* trace_dir = trace_dump.empty() ? nullptr : trace_dump.c_str();
    if ((!d.config.dump_dir.empty() && n % d.config.dump_every == 0) || (trace_dir && trace_draws(d) && std::exchange(g_trace_matched, false))) {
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
                if (!w || !h || w > 8192 || h > 8192) std::fprintf(stderr, "qilin: QILIN_DUMP_SHOWN=%s isn't WIDTHxHEIGHT; ignored\n", e), w = h = 0;
            }
            return std::pair<uint32_t, uint32_t>{w, h};
        }();
        gfx::Image im = shown.first ? d.renderer->read_shown(shown.first, shown.second) : d.renderer->read_front_buffer();
        for (size_t i = 0; i < im.rgba.size(); i += 4) {  // as the TV gets it: through the gamma ramp, alpha unused
            for (int k = 0; k < 3; ++k) im.rgba[i + k] = d.gamma[k][im.rgba[i + k]];
            im.rgba[i + 3] = 255;
        }
        const std::string path = (d.config.dump_dir.empty() ? std::string(trace_dir) : d.config.dump_dir) + strf("/frame_%05llu.png", (unsigned long long)n);
        if (!gfx::write_png(path, im)) std::fprintf(stderr, "qilin: can't write %s\n", path.c_str());
    }
    // A capture (F9): every frame it spans, as the TV gets it, at the game's
    // size, and the first four at the render resolution too (full_NNNNN.png):
    // what the reduction to the game's size averages away (thin stripes,
    // edges) shows there. Written on the PNG thread: compressing takes longer
    // than a frame at high resolutions.
    if (gfx::capture::active()) {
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
    if (d.config.max_frames && n >= d.config.max_frames) {
        std::fflush(stderr);
        std::printf("qilin_run: %llu frames presented; stopping as asked (--frames)\n", (unsigned long long)n);
        std::fflush(stdout);
        host::shutdown_player();
        std::exit(0);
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

void guest_pause(std::chrono::milliseconds t);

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
    const uint32_t multisample = ld(c, pp + 16), auto_depth = ld(c, pp + 32), depth_format = ld(c, pp + 36);
    const uint32_t interval = ld(c, pp + 48);
    if (ld(c, pp + 52) || ld(c, pp + 56) || ld(c, pp + 60) || ld(c, pp + 64))
        unmodelled(fn, "frame buffers the title allocates itself (BufferSurfaces)");
    if (!is_rgb565(format) && format != kFmtA8R8G8B8 && format != kFmtX8R8G8B8 &&
        format != kFmtLinA8R8G8B8 && format != kFmtLinX8R8G8B8)
        unmodelled(fn, strf("back buffer format %#x", format));
    if (auto_depth && depth_format != kFmtD24S8 && depth_format != kFmtLinD24S8 && depth_format != kFmtD16 && depth_format != kFmtLinD16)
        unmodelled(fn, strf("depth buffer format %#x", depth_format));
    if (count > 2) unmodelled(fn, strf("%u back buffers", count));
    // SwapEffect (+20): with D3DSWAPEFFECT_COPY (3), or an anti-aliased
    // multisample type, the library keeps one back buffer and copies it to a
    // separate front buffer (its device flag 0x4000); this layer only flips.
    if (ld(c, pp + 20) == 3) unmodelled(fn, "D3DSWAPEFFECT_COPY");
    if (!drawn_without_multisampling(multisample)) unmodelled(fn, strf("multisample type %#x", multisample));
    if (interval & 0x80000000u) unmodelled(fn, "D3DPRESENT_INTERVAL_IMMEDIATE");

    auto d = std::make_unique<Device>();
    d->config = d3d_config();
    d->width = width;
    d->height = height;
    d->samples_x = std::max(1u, (multisample >> 4) & 0xF), d->samples_y = std::max(1u, multisample & 0xF);  // 0x1121: 2 across, 1 down
    d->interval = interval == 0 ? 1 : interval == 4 ? 3 : interval == 8 ? 4 : interval;  // ONE, TWO, THREE (4), FOUR (8)
    gfx::Config gc;
    gc.width = width;
    gc.height = height;
    gc.back_buffers = count;
    gc.depth_stencil = auto_depth != 0;
    gc.gpu = d->config.gpu;
    gc.pipeline_cache = d->config.pipeline_cache;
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
    d->renderer = gfx::Renderer::create(gc, &error);
    if (!d->renderer) {
        std::fflush(stdout);
        std::fprintf(stderr, "qilin: can't start the renderer: %s\n", error.c_str());
        host::shutdown_player();  // the sound and controllers, which are up already
#if defined(QILIN_IOS)
        platform::ios::show_fatal(("The game can't draw: " + error).c_str());
#endif
        std::exit(3);
    }
#if defined(QILIN_IOS)
    // From here the app's going to the background waits for the game to
    // park (window.hpp), giving it the processor to get there.
    if (platform::Window* w = d->config.window) w->set_park_pause([] { guest_pause(std::chrono::milliseconds(5)); });
#endif
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 256; ++i) d->gamma[k][i] = uint8_t(i);
    if (d->config.settings) apply_settings(*d, *d->config.settings);
    update_aspect(c, *d, true);
    d->epoch = host::clock::now();
    g_device = d.release();
    Device& dv = *g_device;
    dv.track.page_gen.assign(size_t(c.mem_size >> kTrackPageBits), 0);
    dv.track.draw_thread = c.fs_base;

    // Direct3D_CreateDevice itself.
    const uint32_t dev = device_storage();
    if (!ld(c, g_d3d_addresses->push_buffer_size)) st(c, g_d3d_addresses->push_buffer_size, 0x80000);
    if (!ld(c, g_d3d_addresses->kickoff_size)) st(c, g_d3d_addresses->kickoff_size, 0x8000);
    st(c, dev + kDevFlags, ld(c, dev + kDevFlags) | (behaviour & 0x10u));
    st(c, g_d3d_addresses->global_device, dev);
    st(c, g_d3d_addresses->global_device_copy, dev);
    st(c, g_d3d_addresses->device_made, 1);
    // The device's set-up (0x1598C0), less the GPU's: its push buffer is
    // the sink; everything is dirty.
    init_push_sink(c, dv);
    st(c, g_d3d_addresses->dirty_flags, ld(c, g_d3d_addresses->dirty_flags) | 0x7F7Fu);
    host::call_guest(c, g_d3d_addresses->initial_methods, {});
    c.ecx = dev;
    st(c, pp + 16, kMultisampleNone);  // (the game's parameters as they were, after)
    host::call_guest(c, g_d3d_addresses->init_frame_buffers, {pp});
    st(c, pp + 16, multisample);
    if (int32_t(c.eax) < 0) unmodelled(fn, strf("the frame buffers' allocation failing (%08X)", c.eax));
    // The frame buffers by role (back, front, next), each over one of the
    // renderer's images, and the depth buffer, if any.
    const uint32_t buffers = ld(c, dev + kDevFrameBufferCount);
    if (buffers != count + 1) unmodelled(fn, strf("%u frame buffers for %u back buffers", buffers, count));
    dv.frame_buffers.assign(buffers, 0);
    const uint32_t back = dv.renderer->back_index();
    dv.frame_buffers[back] = ld(c, dev + kDevFrameBuffers);
    dv.frame_buffers[dv.renderer->front_index()] = ld(c, dev + kDevFrameBuffers + 4);
    if (buffers > 2) dv.frame_buffers[(back + 1) % buffers] = ld(c, dev + kDevFrameBuffers + 8);
    dv.depth = ld(c, dev + kDevAutoDepth);
    st(c, dev + kDevVertexShader, g_d3d_addresses->fixed_function_shader);
    host::call_guest(c, g_d3d_addresses->set_vertex_shader, {2});  // D3DFVF_XYZ
    host::call_guest(c, g_d3d_addresses->set_render_target, {dv.frame_buffers[back], dv.depth});
    host::call_guest(c, g_d3d_addresses->default_state, {});
    // The display's gamma ramps (the hardware set-up leaves the first an
    // identity, which GetGammaRamp, lifted, reads back), the reference count.
    for (uint32_t slot = 0; slot < 2; ++slot)
        for (uint32_t k = 0; k < 3; ++k)
            for (uint32_t i = 0; i < 256; ++i) rt::st8(mem(c), dev + kDevGammaRamps + 0x300 * slot + 256 * k + i, uint8_t(i), 0);
    st(c, dev + kDevGammaCurrent, 0);
    st(c, dev + kDevRefs, 1);
    clear_target(c, dv, 0, 0, kClearTarget | kClearZBuffer | kClearStencil, 0, 1.0f, 0);

    std::printf("qilin_run: D3D device %ux%u, %u back buffer%s, %s, presentation interval %u, multisample type %#x, swap effect %u; Vulkan on %s\n",
                width, height, count, count == 1 ? "" : "s",
                !auto_depth ? "no depth buffer" : depth_format == kFmtD16 || depth_format == kFmtLinD16 ? "D16 depth" : "D24S8 depth",
                dv.interval, multisample, ld(c, pp + 20), dv.renderer->device_name().c_str());
    if (out) st(c, out, dev);
    ret(c, 0, 24);  // D3D_OK
}

// HRESULT D3DDevice_Reset(D3DPRESENT_PARAMETERS*): the original (0x15B700)
// frees the frame buffers and makes them again from the new parameters,
// then sets the render target and clears. The game resets its display with
// the parameters it created the device with (0x13824F); a reset to the same
// shape keeps the frame buffers and does the rest. Any other shape stops.
void reset(rt::Context& c) {
    static constexpr const char* fn = "D3DDevice_Reset";
    Device& d = device(fn);
    const uint32_t pp = arg(c, 0);
    const uint32_t count = std::max<uint32_t>(ld(c, pp + 12), 1);
    if (ld(c, pp) != d.width || ld(c, pp + 4) != d.height || count + 1 != d.frame_buffers.size() || (ld(c, pp + 32) != 0) != (d.depth != 0) ||
        !drawn_without_multisampling(ld(c, pp + 16)) || ld(c, pp + 20) == 3)
        unmodelled(fn, strf("a reset to %ux%u, %u back buffers, multisample %#x, swap effect %u (the device is %ux%u, %zu)", ld(c, pp), ld(c, pp + 4),
                            count, ld(c, pp + 16), ld(c, pp + 20), d.width, d.height, d.frame_buffers.size() - 1));
    host::call_guest(c, g_d3d_addresses->set_render_target, {ld(c, device_storage() + kDevFrameBuffers), d.depth});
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
// D3D_BlockOnResource's callers in this build: D3D_DestroyResource and the
// 2D and 3D surface locks (Lock2DSurface, Lock3DSurface), by the return
// address their call leaves.
constexpr uint32_t kReturnFromDestroy = 0x15DA92, kReturnFromLock2D = 0x15ED16, kReturnFromLock3D = 0x15EDBA;
// D3DCOMMON_TYPE (Common bits 16-18) in this XDK.
constexpr uint32_t kTypeVertexBuffer = 0, kTypeTexture = 0x40000, kTypeSurface = 0x50000, kTypeMask = 0x70000;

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

// Guest memory [lo, lo + bytes) written, or about to be, by the CPU.
// `freed`: a destroy, after which anything may write it; `foreign`: by a
// thread that doesn't draw, whose writes may come at any time.
void track_write(Device& d, uint32_t lo, uint64_t bytes, bool freed, bool foreign) {
    Device::Tracking& t = d.track;
    const uint32_t gen = t.paged = ++t.gen;
    const uint64_t hi = std::min<uint64_t>(uint64_t(lo) + bytes, uint64_t(t.page_gen.size()) << kTrackPageBits);
    if (lo >= hi) return;
    for (uint64_t p = lo >> kTrackPageBits; p <= (hi - 1) >> kTrackPageBits; ++p) t.page_gen[size_t(p)] = gen;
    if (foreign) ranges_add(t.foreign, lo, uint32_t(hi));
    else if (freed) ranges_add(t.freed, lo, uint32_t(hi));
    else ranges_remove(t.freed, lo, uint32_t(hi));  // a resource there again, locked
}
void track_everything(Device& d) { d.track.everything = d.track.paged = ++d.track.gen; }

// How a resource's memory stands against its last comparison (`seen`, a
// generation; 0 for none): unchanged, to compare, or to compare once a
// frame (the old way, where the tracking can't vouch for it).
enum class Since { Same, Compare, EachFrame };
Since texture_since(const Device& d, uint32_t lo, uint64_t bytes, uint32_t seen) {
    const Device::Tracking& t = d.track;
    if (!t.exact) return Since::EachFrame;
    // Nothing paged since (the open ranges change only with pages): as it was.
    if (seen && seen >= t.paged) return Since::Same;
    const uint64_t hi = std::min<uint64_t>(uint64_t(lo) + bytes, uint64_t(t.page_gen.size()) << kTrackPageBits);
    if (lo >= hi || ranges_overlap(t.freed, lo, uint32_t(hi)) || ranges_overlap(t.foreign, lo, uint32_t(hi))) return Since::EachFrame;
    if (!seen || t.everything > seen) return Since::Compare;
    for (uint64_t p = lo >> kTrackPageBits; p <= (hi - 1) >> kTrackPageBits; ++p)
        if (t.page_gen[size_t(p)] > seen) return Since::Compare;
    return Since::Same;
}
Since buffer_since(const Device& d, const Device::TrackedBuffer& b, uint32_t seen) {
    const Device::Tracking& t = d.track;
    if (!t.exact || b.freed || b.foreign) return Since::EachFrame;
    if (!seen || t.everything > seen) return Since::Compare;
    return b.gen > seen ? Since::Compare : Since::Same;
}
// The generation a comparison made now vouches for (0 where the tracking doesn't).
uint32_t seen_now(const Device& d, Since s) { return s == Since::EachFrame ? 0 : d.track.gen; }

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
        if (foreign) b.foreign = true;
        else b.freed = destroy;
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
        std::fprintf(stderr, "qilin: lock %u %s thread=%08X res=%08X common=%08X data=%08X bytes=%llu%s\n", d.swaps,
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
void sweep_vertex_runs(Device& d, uint32_t idle);
void flush_cpu_frames(rt::Context& c, Device& d);
void hand_back_target(rt::Context& c, Device& d, uint32_t data);
Device::TargetTexture& texture_target(rt::Context& c, Device& d, uint32_t data, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pitch);

void cpu_may_write(rt::Context& c, uint32_t resource, bool destroy) {
    if (!g_device) return;
    ++g_device->memory_epoch;
    // A texture the GPU drew or copied into: its texels come back to guest
    // memory before the CPU touches them.
    hand_back_target(c, *g_device, ld(c, resource + 4));
    for (uint32_t i = 0; i < g_device->frame_buffers.size(); ++i)
        if (g_device->frame_buffers[i] == resource) cpu_frame_to_guest(c, *g_device, i);
    track_resource(c, *g_device, resource, destroy);
}

// VOID D3D_BlockOnResource(D3DResource*), and the lock's wait (0x15E3B0,
// the same for one resource). D3D_DestroyResource calls it before freeing
// the memory; any other caller is a lock.
void block_on_resource(rt::Context& c) {
    const uint32_t from = ld(c, c.esp);
    const bool dark = g_d3d_addresses == &kDarkSummitD3d;
    const bool destroy = from == (dark ? 0x160B72u : kReturnFromDestroy);
    const bool lock = from == (dark ? 0x1615B6u : kReturnFromLock2D) || from == (dark ? 0x16165Au : kReturnFromLock3D);
    if (!destroy && !lock && trace_locks())
        std::fprintf(stderr, "qilin: D3D_BlockOnResource from %08X\n", from);
    cpu_may_write(c, arg(c, 0), destroy);
    ret(c, c.eax, 4);
}

// VOID D3D_BlockOnTime(DWORD Time, BOOL): every time has passed.
void block_on_time(rt::Context& c) { ret(c, c.eax, 8); }
// VOID CDevice::KickOff() (this: the device): the GPU starts on what was queued; nothing is queued.
void kick_off(rt::Context& c) { ret(c, c.eax, 0); }
// VOID D3D_KickOffAndWaitForIdle()
void kick_off_and_wait(rt::Context& c) { ret(c, c.eax, 0); }

// Draws copy their guest inputs and Swap waits for the submitted frame.
void is_busy(rt::Context& c) { ret(c, 0, 0); }
// VOID D3DDevice_BlockUntilIdle() (0x15B530, a jump to the above in this
// build): the game's after each Swap. The renderer's work is done.
void block_until_idle(rt::Context& c) { ret(c, c.eax, 0); }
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

// ULONG D3DDevice_Release(): as the original (0x15B4F0), the device's count
// down by one, returning it; the last reference tears the device down
// (frees its resources, zeroes it), which the game does only when it
// shuts down, and stops the runtime here.
void device_release(rt::Context& c) {
    device("D3DDevice_Release");
    const uint32_t refs = ld(c, device_storage() + kDevRefs);
    if (refs <= 1) unmodelled("D3DDevice_Release", "releasing the device's last reference (tearing it down)");
    st(c, device_storage() + kDevRefs, refs - 1);
    ret(c, refs - 1, 0);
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
    const uint32_t ramp = arg(c, 1), slot = ld(c, device_storage() + kDevSwaps) & 1;
    for (uint32_t k = 0; k < 3; ++k)
        for (uint32_t i = 0; i < 256; ++i) {
            d.gamma[k][i] = rt::ld8(mem(c), ramp + k * 256 + i, 0);
            rt::st8(mem(c), device_storage() + kDevGammaRamps + 0x300 * slot + k * 256 + i, d.gamma[k][i], 0);
        }
    st(c, device_storage() + kDevGammaCurrent, slot);
    if (!(arg(c, 0) & 2)) st(c, device_storage() + kDevGammaPending + 4 * slot, 1);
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
        std::printf("qilin_run: a test run from %s: %zu steps\n", qilin::utf8_path(file).c_str(), steps.size());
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
                    std::printf("qilin_run: the test run names a key SDL doesn't know: %s\n", s.key.c_str());
                break;
            case TestStep::Capture: g_capture_wanted = true; break;
            case TestStep::Quit:
                std::fflush(stderr);
                std::printf("qilin_run: the test run ended after %u frames\n", d.swaps);
                std::fflush(stdout);
                host::shutdown_player();
                std::exit(0);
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
    gfx::capture::begin(qilin::native_path(d.config.settings_folder), d.swaps, header);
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
    int32_t x(int32_t v, bool up) const {
        const float s = about + (float(v) - about) * k;
        return int32_t(up ? std::ceil(s) : std::floor(s));
    }
};
bool inset_squeeze(rt::Context& c, const Device& d, uint32_t target_w, uint32_t target_h, Squeeze* out) {
    const platform::Settings* hs = d.config.settings;
    if (!hs || hs->hud == platform::Settings::Hud::Stretched || !(d.aspect > 4.0f / 3.0f + 1e-3f)) return false;
    const uint32_t vx = ld(c, device_storage() + kDevViewport), vw = ld(c, device_storage() + kDevViewport + 8);
    const uint32_t vh = ld(c, device_storage() + kDevViewport + 12);
    if (!vw || !vh || 2 * vw >= target_w || 2 * vh >= target_h) return false;
    const uint32_t target = ld(c, device_storage() + kDevRenderTarget);
    if (std::find(d.frame_buffers.begin(), d.frame_buffers.end(), target) == d.frame_buffers.end()) return false;
    const float w = float(target_w), centre = float(vx) + float(vw) * 0.5f;
    out->k = (4.0f / 3.0f) / d.aspect;
    out->about = hs->hud == platform::Settings::Hud::Middle ? w * 0.5f : centre < w / 3 ? 0.0f : centre > w * 2 / 3 ? w : w * 0.5f;
    return true;
}

// HRESULT D3DDevice_Clear(DWORD Count, CONST D3DRECT*, DWORD Flags, D3DCOLOR,
//     float Z, DWORD Stencil): the render target and depth buffer within the
//     viewport, as the original (0x15C9B0) clears them: each rectangle given
//     (D3DRECT: x1, y1, x2, y2) clipped to the viewport, or with none, the
//     viewport itself; with no depth buffer, only the colour.
void clear_target(rt::Context& c, Device& d, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) {
    static constexpr const char* fn = "D3DDevice_Clear";
    if ((flags & kClearTarget) && (flags & kClearTarget) != kClearTarget)
        unmodelled(fn, strf("clearing some colour channels only (flags %#x)", flags));
    if (flags & ~(kClearTarget | kClearZBuffer | kClearStencil)) unmodelled(fn, strf("flags %#x", flags));
    if (!ld(c, device_storage() + kDevDepth)) flags &= ~(kClearZBuffer | kClearStencil);
    if (!flags) return;
    const int32_t vx1 = int32_t(ld(c, device_storage() + kDevViewport)), vy1 = int32_t(ld(c, device_storage() + kDevViewport + 4));
    const int32_t vx2 = vx1 + int32_t(ld(c, device_storage() + kDevViewport + 8)), vy2 = vy1 + int32_t(ld(c, device_storage() + kDevViewport + 12));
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
    if (flags & kClearTarget) f |= gfx::kClearColor;
    if (flags & kClearZBuffer) f |= gfx::kClearDepth;
    if (flags & kClearStencil) f |= gfx::kClearStencil;
    const float rgba[4] = {float((color >> 16) & 0xFF) / 255.0f, float((color >> 8) & 0xFF) / 255.0f, float(color & 0xFF) / 255.0f,
                           float(color >> 24) / 255.0f};
    const auto [target_w, target_h] = apply_target(c, d, fn);
    if (Squeeze sq; inset_squeeze(c, d, target_w, target_h, &sq))
        for (gfx::Rect& r : list) {
            const int32_t x1 = sq.x(r.x, false), x2 = sq.x(r.x + int32_t(r.w), true);
            r.x = x1, r.w = uint32_t(x2 - x1);
        }
    if (trace_draws(d))
        trace_line(strf("clear %u rt=%08X flags=%x color=%08X z=%g s=%u rects=%zu first=%d,%d %ux%u\n", d.swaps,
                        ld(c, ld(c, device_storage() + kDevRenderTarget) + 4), flags, color, double(z), stencil & 0xFF, list.size(), list[0].x,
                        list[0].y, list[0].w, list[0].h));
    d.renderer->clear(list.data(), uint32_t(list.size()), f, rgba, z, stencil & 0xFF);
}

void clear(rt::Context& c) {
    clear_target(c, device("D3DDevice_Clear"), arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), std::bit_cast<float>(arg(c, 4)), arg(c, 5));
    ret(c, 0, 24);
}

// The settings in effect: the picture and texture filtering, the volume,
// the keyboard's keys and rumble (the settings menu calls it as they change).
void apply_settings(Device& d, const platform::Settings& s) {
    gfx::Picture& p = d.picture;
    p.scaling = gfx::Picture::Scaling(uint8_t(s.scaling));
    p.smooth = s.smooth;
    p.fsr = s.fsr;
    p.sharpness = float(s.sharpness) / 100.0f;
    p.smaa = s.smaa;
    p.look = gfx::Picture::Look(uint8_t(s.look));
    p.scanlines = float(s.scanlines) / 100.0f;
    p.mask = float(s.mask) / 100.0f;
    p.vsync = s.vsync;
    p.low_latency = s.low_latency;
    // Virtual time paces frames by the console's vblanks only.
    d.frame_rate = host::clock::is_virtual() ? platform::Settings::FrameRate::Original : s.frame_rate;
    p.aspect = d.aspect ? d.aspect : 16.0f / 9.0f;  // a new shape comes with the game's next frame (update_aspect)
    d.renderer->set_picture(p);
    d.renderer->set_anisotropy(s.anisotropy);
    // Texture packs: textures/load and textures/dump in the data folder (none
    // without one: a test program), taken up at the next frame's end.
    if (!d.config.settings_folder.empty()) {
        const std::filesystem::path textures = qilin::native_path(d.config.settings_folder) / "textures";
        d.packs.configure(s.texture_packs ? textures / "load" : std::filesystem::path{}, s.dump_textures ? textures / "dump" : std::filesystem::path{});
    }
    set_output_volume(float(s.volume) / 100.0f);
    if (platform::Input* in = d.config.input) {
        in->set_keys(s.keys);
        in->set_rumble(s.rumble);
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
    if (!s || (!settings_changed && d.aspect && d.swaps % 64)) return;
    const float screen = d.config.window ? d.config.window->screen_aspect() : 0.0f;
    const float aspect = game_aspect_ratio(platform::aspect_ratio(*s, screen));
    if (aspect != d.aspect) {
        set_game_aspect(mem(c), aspect, true);
        rewiden_cameras(c);
        d.aspect = aspect;
        d.picture.aspect = aspect;
        d.renderer->set_picture(d.picture);
    }
    uint32_t shown = 480;
    if (d.config.window) {
        uint32_t ww = 0, wh = 0;
        d.config.window->pixel_size(&ww, &wh);
        if (ww && wh) shown = std::min(wh, uint32_t(float(ww) / aspect));
    }
    uint32_t sx = 1, sy = 1;
    platform::resolution_scale(*s, aspect, shown, &sx, &sy);
    d.renderer->set_resolution_scale(sx, sy);  // nothing if it's the same
}

// The window's events (the settings menu's first); closing the window, or
// the menu's Quit, stops the runtime.
void pump_window(const Device& d) {
    platform::Window* w = d.config.window;
    if (!w || !host::sched::on_main_thread()) return;  // SDL's events belong to the first thread (macOS)
    if (ui::Menu* m = d.menu.get()) w->pump(d.config.input, [m](const SDL_Event& e) { return m->handle(e); });
    else w->pump(d.config.input);
    if (w->quit_requested() || (d.menu && d.menu->quit_requested())) {
        std::fflush(stderr);
        std::printf("qilin_run: the window was closed after %u frames\n", d.swaps);
        std::fflush(stdout);
        host::shutdown_player();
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
    if (d.config.input) d.config.input->stop_rumble();
    const auto paused = host::clock::now();
    host::game_clock_pause(true);
    pause_audio(true);
    while (parked_now(d)) {
        pump_window(d);
        guest_pause(std::chrono::milliseconds(20));
    }
    pause_audio(false);
    d.epoch += host::clock::now() - paused;
    host::game_clock_pause(false);
    d.last_shown = {};
    d.frame_began = {};
    if (d.menu) d.menu->restart_frame_times();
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
    const gfx::Renderer::Costs costs = d.renderer->take_costs();
    const double read_ms = double(host::take_file_read_ns()) / 1e6;
    static double usual = 0;  // ms, a running average
    static uint32_t logged = 0, this_second = 0;
    static auto second = now;
    if (now - second >= std::chrono::seconds(1)) second = now, this_second = 0;
    if (d.frame_began != std::chrono::steady_clock::time_point{}) {
        auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(t).count(); };
        const double total = ms(now - d.frame_began);
        // (Not in virtual time, where frames take what the host takes to make them.)
        const bool dropped = !host::clock::is_virtual() && usual > 0 && total > 10 && total > usual * 2.5 && this_second < 40 && logged < 2000;
        if ((total > 50 && total > usual * 1.5) || dropped) {
            ++logged, ++this_second;
            std::fprintf(stderr,
                         "qilin: frame %u took %.1f ms (usually %.1f): the game %.1f ms (reading files %.1f ms; %u pipelines made for draws, %.1f "
                         "ms; %u textures made or written, %.1f ms), presenting %.1f ms; ended at %.3f s on the steady clock\n",
                         d.swaps, total, usual, ms(present_from - d.frame_began), read_ms, costs.pipelines, costs.pipeline_ms, costs.textures,
                         costs.texture_ms, ms(now - present_from), std::chrono::duration<double>(now.time_since_epoch()).count());
        }
        usual = usual > 0 ? usual + (std::min(total, usual * 4) - usual) * 0.05 : total;
    }
    d.frame_began = now;
}

// DWORD D3DDevice_Swap(DWORD Flags): shows the frame at the vblank the
// presentation interval asks for and returns the swap count (the device's
// +0x2C38, which the original keeps). As the original (0x1652F0): flags 0
// is D3DSWAP_COPY | D3DSWAP_FINISH (5); with a flipping device (the only
// kind CreateDevice makes here) COPY and BYPASSCOPY do nothing and FINISH
// flips (the copy is for a copy-swap device's separate front buffer). The
// game ends each frame with Swap(0) and BlockUntilIdle (0x1382A0).
void swap(rt::Context& c) {
    Device& d = device("D3DDevice_Swap");
    const uint32_t flags = arg(c, 0) ? arg(c, 0) : 5u;
    if (flags & ~7u) unmodelled("D3DDevice_Swap", strf("flags %#x", flags));
    if (!(flags & 4u)) {
        ret(c, d.swaps, 4);
        return;
    }
    if (g_d3d_addresses == &kDarkSummitD3d &&
        (ld(c, device_storage() + 0x25A8) || ld(c, device_storage() + 0x25AC)))
        unmodelled("D3DDevice_Swap", "Dark Summit's swap or vblank callback");
#if defined(QILIN_IOS)
    park_in_background(d);
#endif
    // The surface objects by role, as the device's array holds them: the
    // back buffer, the front buffer, the next (with two back buffers).
    const uint32_t n_fb = uint32_t(d.frame_buffers.size()), was_back = d.renderer->back_index();
    std::vector<uint32_t> roles = {d.frame_buffers[was_back], d.frame_buffers[d.renderer->front_index()]};
    if (n_fb > 2) roles.push_back(d.frame_buffers[(was_back + 1) % n_fb]);
    if (!d.cpu_frames.empty()) flush_cpu_frames(c, d);
    d.cpu_frames.clear();  // a lock lasts until the next Swap
    if (d.menu) d.menu->tick();  // what's drawn over this frame (the hint, the frame rate counter)
    const auto present_from = std::chrono::steady_clock::now();
    d.renderer->present();
    // The flip as this build's Swap does it (0x1651A0): the surface objects
    // keep their roles and the memory moves, each object's Data and the
    // field after it (+4, +8) going one place along the array, the back
    // buffer's to the front buffer, the last's to the back buffer. A title
    // that keeps the back buffer's surface (as the render target, say)
    // keeps drawing into the back buffer. The
    // objects follow the renderer's images: frame_buffers[i] stays the
    // object over image i's memory.
    {
        const rt::Mem m = mem(c);
        const uint32_t last4 = rt::ld32(m, roles.back() + 4, 0), last8 = rt::ld32(m, roles.back() + 8, 0);
        for (size_t k = roles.size() - 1; k > 0; --k) {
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
    if (d.menu && d.config.settings && d.config.settings->performance_overlay) {
        const auto now = std::chrono::steady_clock::now();
        if (d.last_shown.time_since_epoch().count()) {
            using Rate = platform::Settings::FrameRate;
            const char* rate = d.frame_rate == Rate::Original ? "the game's own (vsync, 60 at most)"
                               : d.frame_rate == Rate::Sixty  ? "60"
                               : d.frame_rate == Rate::Display ? "the display's"
                                                               : "unlimited";
            const float hz = d.config.window ? d.config.window->refresh_rate() : 0.0f;
            std::vector<std::string> details;
            details.push_back(hz > 0 ? strf("target: %s  (display %.0f Hz)", rate, double(hz)) : strf("target: %s", rate));
            details.push_back(strf("vsync %s%s", d.picture.vsync ? "on" : "off", d.picture.vsync && d.picture.low_latency ? ", low latency" : ""));
            d.menu->frame_shown(std::chrono::duration<double, std::milli>(now - d.last_shown).count(), std::move(details));
        }
        d.last_shown = now;
    } else {
        d.last_shown = {};
    }
    ++d.swaps;
    st(c, device_storage() + kDevSwaps, d.swaps);
    test_run(d);
    capture_step(d);
    if (d.menu && d.menu->take_reload_textures()) d.packs.reload();
    d.packs.update();  // (texture packs: the settings' changes, and the replacements read since)
    // The settings menu, once the window has shown a frame (it draws with the window's images).
    if (!d.menu && d.config.window && d.config.settings) {
        auto m = std::make_unique<ui::Menu>(*d.config.window, *d.renderer, *d.config.settings, qilin::native_path(d.config.settings_folder),
                                            [&d](const platform::Settings& s) {
                                                apply_settings(d, s);
                                                d.settings_changed = true;
                                            });
        if (m->ok()) d.menu = std::move(m);
    }
    // The menu open: the game stands still under it. Its frame is shown again
    // with the menu over it until it closes; the time it was open is taken off
    // the game's clock (its vblanks) and the sound's, so nothing jumps.
    if (d.menu && d.menu->open()) {
        if (d.config.input) d.config.input->stop_rumble();  // the game paused: its motors stop with it
        const auto paused = host::clock::now();
        host::game_clock_pause(true);  // the time-stamp counter and KeTickCount
        pause_audio(true);
        while (d.menu->open()) {
            pump_window(d);
#if defined(QILIN_IOS)
            if (parked_now(d)) {
                guest_pause(std::chrono::milliseconds(20));
                continue;
            }
#endif
            d.menu->tick();
            d.renderer->present_again();
            guest_pause(std::chrono::milliseconds(15));  // the events' thread takes its turn (guest_pause)
        }
        pause_audio(false);
        d.epoch += host::clock::now() - paused;  // (in virtual time, the pauses' time)
        host::game_clock_pause(false);
        d.last_shown = {};
        d.menu->restart_frame_times();
        d.frame_began = {};
    }
    update_aspect(c, d, std::exchange(d.settings_changed, false));
    d.flat_before.swap(d.flat_now);
    d.flat_now.clear();
    d.race_before = std::exchange(d.race_now, false);
    if (d.swaps % 64 == 0) sweep_vertex_runs(d, 120);  // runs not drawn for 4 seconds leave the vertex arena
    // (The render target stays: the back buffer's object is still the back buffer.)
    frame_pacing(c, d);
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
            std::fprintf(stderr, "qilin: %.1f frames a second, the game's clock %u-%u ms a frame\n", (d.swaps - from) / s,
                         step_min == UINT32_MAX ? 0u : step_min, step_max);
            since = now, from = d.swaps, step_min = UINT32_MAX, step_max = 0;
        }
    }
    // QILIN_DRAW_STATS=1: what the draws have bound so far, every 300 frames
    // (gfx::Renderer::Counts; docs/graphics.md, "Binding").
    static const bool draw_stats = std::getenv("QILIN_DRAW_STATS") != nullptr;
    if (draw_stats && d.swaps % 300 == 0) {
        const gfx::Renderer::Counts k = d.renderer->counts();
        const double per = k.draws ? 100.0 / double(k.draws) : 0.0;
        std::fprintf(stderr,
                     "qilin: frame %u: %llu draws; pipeline binds %.1f%%, descriptor-set binds %.1f%%, vertex-buffer binds in %.1f%% (%llu calls); "
                     "arena at most %u vertices (full %u times), %u attribute planes; draws' own vertices in the arena %u times; "
                     "submissions for room %u\n",
                     d.swaps, static_cast<unsigned long long>(k.draws), double(k.pipeline_binds) * per, double(k.set_binds) * per,
                     double(k.vertex_bind_draws) * per, static_cast<unsigned long long>(k.vertex_binds), k.arena_peak, d.arena_full, k.planes,
                     k.own_in_arena, k.room_submissions);
    }
    deliver_frame(d);
    pump_audio(c);
    pump_window(d);
    ret(c, d.swaps, 4);
}

// ------------------------------------------------- copies between surfaces
// A surface's width and height: from its size field, or for a swizzled one
// with none, from the format's powers of two.
std::pair<uint32_t, uint32_t> surface_size(const rt::Context& c, uint32_t surf) {
    const uint32_t size = ld(c, surf + 16), format = ld(c, surf + 12);
    if (size) return {(size & 0xFFF) + 1, ((size >> 12) & 0xFFF) + 1};
    return {1u << ((format >> 20) & 0xF), 1u << ((format >> 24) & 0xF)};
}

// A 32-bit surface's pixels as A8R8G8B8 words, row by row, with its shape.
// Frame buffers are the renderer's images (read back from the GPU); any
// other surface is read from guest memory, swizzled or linear as its format says.
struct SurfacePixels {
    uint32_t width = 0, height = 0;
    bool linear = false;
    uint32_t pitch = 0;  // bytes per row, linear surfaces
    uint32_t data = 0;   // guest address of the pixels
    int frame_buffer = -1;
};
bool is_32bit(uint32_t fmt) { return fmt == kFmtA8R8G8B8 || fmt == kFmtX8R8G8B8 || fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8; }

SurfacePixels surface_pixels(const rt::Context& c, const Device& d, const char* fn, uint32_t surf) {
    SurfacePixels p;
    const uint32_t format = ld(c, surf + 12), fmt = (format >> 8) & 0xFF, size = ld(c, surf + 16);
    if (!is_32bit(fmt)) unmodelled(fn, strf("a surface of format %#x (only 32-bit A8R8G8B8 and X8R8G8B8 are)", fmt));
    std::tie(p.width, p.height) = surface_size(c, surf);
    p.linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    if (p.linear != (size != 0)) unmodelled(fn, "a surface whose Size word doesn't match its format");
    p.pitch = p.linear ? ((size >> 24) + 1) * 64 : p.width * 4;
    p.data = ld(c, surf + 4);
    for (size_t i = 0; i < d.frame_buffers.size(); ++i)
        if (d.frame_buffers[i] == surf) p.frame_buffer = int(i);
    return p;
}

uint32_t pixel_offset(const SurfacePixels& p, uint32_t x, uint32_t y) {
    return p.linear ? y * p.pitch + x * 4 : gfx::swizzle_offset(x, y, 0, p.width, p.height, 1) * 4;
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
    const uint32_t src = arg(c, 0), rects = arg(c, 1), count = arg(c, 2), dst = arg(c, 3), points = arg(c, 4);
    const SurfacePixels from = surface_pixels(c, d, fn, src), to = surface_pixels(c, d, fn, dst);
    if (trace_draws(d))
        trace_line(strf("copy %u from=%08X %ux%u fb=%d to=%08X %ux%u count=%u\n", d.swaps, from.data, from.width, from.height, from.frame_buffer, to.data,
                        to.width, to.height, count));
    if (to.frame_buffer >= 0 && from.frame_buffer >= 0) unmodelled(fn, "a copy from a frame buffer into a frame buffer");
    if (count == 0 && rects) unmodelled(fn, "a rectangle list with no rectangles");
    // A frame buffer's memory on the console holds the game's multisample
    // type's samples (twice as wide for its 0x1121), and that is how the game
    // addresses it: its movies are copied out twice as wide (Bink's
    // BINKCOPY2XW) and into the back buffer whole.
    const uint32_t to_w = to.frame_buffer >= 0 ? to.width * d.samples_x : to.width;
    const uint32_t to_h = to.frame_buffer >= 0 ? to.height * d.samples_y : to.height;
    if (from.frame_buffer >= 0 && (d.samples_x != 1 || d.samples_y != 1))
        unmodelled(fn, "a copy out of a multisampled frame buffer");
    // The rectangles: source (left, top, right, bottom) and where each goes.
    struct Move {
        int32_t l, t, r, b, x, y;
    };
    std::vector<Move> moves;
    for (uint32_t k = 0; k < (rects ? count : 1); ++k) {
        Move mv{0, 0, int32_t(from.width), int32_t(from.height), 0, 0};
        if (rects) {
            mv.l = int32_t(ld(c, rects + 16 * k)), mv.t = int32_t(ld(c, rects + 16 * k + 4));
            mv.r = int32_t(ld(c, rects + 16 * k + 8)), mv.b = int32_t(ld(c, rects + 16 * k + 12));
        }
        mv.x = mv.l, mv.y = mv.t;
        if (points) mv.x = int32_t(ld(c, points + 8 * k)), mv.y = int32_t(ld(c, points + 8 * k + 4));
        if (mv.l < 0 || mv.t < 0 || mv.r > int32_t(from.width) || mv.b > int32_t(from.height) || mv.l > mv.r || mv.t > mv.b || mv.x < 0 ||
            mv.y < 0 || mv.x + (mv.r - mv.l) > int32_t(to_w) || mv.y + (mv.b - mv.t) > int32_t(to_h))
            unmodelled(fn, strf("a rectangle (%d,%d)-(%d,%d) to (%d,%d) outside a surface (%ux%u to %ux%u)", mv.l, mv.t, mv.r, mv.b, mv.x, mv.y,
                                from.width, from.height, to_w, to_h));
        moves.push_back(mv);
    }
    // The frame into a texture (the page turns and the pause screen, every
    // frame they run): on the GPU, from the frame buffer's image into the
    // texture's, which is then sampled as a texture the GPU drew into. No
    // waiting for the GPU and nothing through guest memory; a CPU lock of
    // the texture hands it back (block_on_resource). A texture of more than
    // one level goes the CPU's way: only its first level would be the image.
    const uint32_t parent = ld(c, dst + 0x14);
    const uint32_t parent_levels = parent ? std::max(1u, ld(c, parent + 12) >> 16 & 0xF) : 1;
    const uint32_t frame = uint32_t(from.frame_buffer);
    if (from.frame_buffer >= 0 && parent_levels == 1 && (frame == d.renderer->back_index() || frame == d.renderer->front_index())) {
        if (!d.cpu_frames.empty()) flush_cpu_frames(c, d);
        const uint32_t dst_fmt = (ld(c, dst + 12) >> 8) & 0xFF;
        Device::TargetTexture& t = texture_target(c, d, to.data, to.width, to.height, dst_fmt, to.pitch);
        std::vector<gfx::Renderer::CopyRegion> regions;
        for (const Move& mv : moves)
            regions.push_back({uint32_t(mv.l), uint32_t(mv.t), uint32_t(mv.r - mv.l), uint32_t(mv.b - mv.t), uint32_t(mv.x), uint32_t(mv.y)});
        d.renderer->copy_frame_to_target(frame, t.texture.id, regions);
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
        const uint32_t i = uint32_t(to.frame_buffer), sx = d.samples_x, sy = d.samples_y;
        for (const Move& mv : moves)
            if (mv.x % int32_t(sx) || mv.y % int32_t(sy) || (mv.r - mv.l) % int32_t(sx) || (mv.b - mv.t) % int32_t(sy))
                unmodelled(fn, "a copy into part of a multisampled pixel");
        if (to.width != d.renderer->config().width || to.height != d.renderer->config().height)
            unmodelled(fn, "a frame buffer whose image isn't the surface's size");
        const bool whole = moves.size() == 1 && moves[0].x == 0 && moves[0].y == 0 && uint32_t(moves[0].r - moves[0].l) == to_w &&
                           uint32_t(moves[0].b - moves[0].t) == to_h;
        const rt::Mem m = mem(c);
        // A rectangle's pixels, in the frame's (whole pixels, samples averaged).
        auto pixels = [&](const Move& mv, gfx::Image& im) {
            im.width = uint32_t(mv.r - mv.l) / sx, im.height = uint32_t(mv.b - mv.t) / sy;
            im.rgba.resize(size_t(im.width) * im.height * 4);
            for (int32_t y = mv.t; y < mv.b; y += int32_t(sy))
                for (int32_t x = mv.l; x < mv.r; x += int32_t(sx)) {
                    uint32_t sum[4] = {};
                    for (uint32_t v = 0; v < sy; ++v)
                        for (uint32_t u = 0; u < sx; ++u) {
                            const uint32_t w = rt::ld32(m, from.data + pixel_offset(from, uint32_t(x) + u, uint32_t(y) + v), 0);
                            sum[0] += w >> 16 & 0xFF, sum[1] += w >> 8 & 0xFF, sum[2] += w & 0xFF, sum[3] += w >> 24;
                        }
                    const uint32_t n = sx * sy;
                    uint8_t* o = &im.rgba[(size_t(y - mv.t) / sy * im.width + size_t(x - mv.l) / sx) * 4];
                    for (int k = 0; k < 4; ++k) o[k] = uint8_t((sum[k] + n / 2) / n);
                }
        };
        gfx::Image im;
        if (whole) {
            pixels(moves[0], im);
            d.renderer->write_frame_buffer(i, im);
        } else {
            for (const Move& mv : moves) {
                if (mv.r == mv.l || mv.b == mv.t) continue;
                pixels(mv, im);
                d.renderer->write_frame_buffer_rect(i, uint32_t(mv.x) / sx, uint32_t(mv.y) / sy, im);
            }
        }
        if (i == d.renderer->front_index()) d.renderer->show_front();
        ret(c, 0, 20);
        return;
    }
    ++d.memory_epoch;  // the destination's memory changes
    track_write(d, to.data, to.linear ? uint64_t(to.pitch) * to.height : uint64_t(to.width) * to.height * 4, false, false);
    // Textures the GPU drew into come back to guest memory first, so the
    // copy reads and writes what the console's memory would hold.
    hand_back_target(c, d, from.data);
    hand_back_target(c, d, to.data);

    std::vector<uint32_t> source;  // only for a frame buffer
    if (from.frame_buffer >= 0) {
        const uint32_t i = uint32_t(from.frame_buffer);
        gfx::Image im;
        if (i == d.renderer->back_index()) im = d.renderer->read_back_buffer();
        else if (i == d.renderer->front_index()) im = d.renderer->read_front_buffer();
        else unmodelled(fn, "a copy from a frame buffer that's neither the front nor the back buffer");
        source.resize(size_t(im.width) * im.height);
        for (size_t k = 0; k < source.size(); ++k)
            source[k] = uint32_t(im.rgba[4 * k + 2]) | uint32_t(im.rgba[4 * k + 1]) << 8 | uint32_t(im.rgba[4 * k]) << 16 |
                        uint32_t(im.rgba[4 * k + 3]) << 24;
    }
    const rt::Mem m = mem(c);
    auto read = [&](uint32_t x, uint32_t y) {
        return from.frame_buffer >= 0 ? source[size_t(y) * from.width + x] : rt::ld32(m, from.data + pixel_offset(from, x, y), 0);
    };
    for (const Move& mv : moves)
        for (int32_t y = mv.t; y < mv.b; ++y)
            for (int32_t x = mv.l; x < mv.r; ++x)
                rt::st32(m, to.data + pixel_offset(to, uint32_t(mv.x + x - mv.l), uint32_t(mv.y + y - mv.t)), read(uint32_t(x), uint32_t(y)), 0);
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
void make_requested_space(rt::Context& c) {
    static constexpr const char* fn = "D3D's push-buffer reservation (0x15E2D0)";
    const Device& d = device(fn);
    const uint32_t dev = arg(c, 0), dwords = arg(c, 1);
    if (dev != device_storage()) unmodelled(fn, strf("a device at %08X", dev));
    if (4ull * dwords > kPushSinkBytes - kPushSinkLimit - 0x200) unmodelled(fn, strf("%u dwords", dwords));
    uint32_t at = ld(c, dev);
    if (at + 4 * dwords >= ld(c, dev + 4) + 0x200) st(c, dev, at = d.push_sink);
    ret(c, at, 8);
}

// ------------------------------------------------- draws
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
    st(c, g_d3d_addresses->dirty_flags, dirty & 0xC0000020u);
    if (!(dirty & 0x40000000u) && ((dirty & 0x40u) || ld(c, device_storage() + kDevVertexBase) != base_vertex))
        st(c, device_storage() + kDevVertexBase, base_vertex);
}

void notice_once(Device& d, const std::string& what) {
    if (std::ranges::find(d.said, what) != d.said.end()) return;
    d.said.push_back(what);
    std::printf("qilin_run: D3D: %s isn't drawn yet\n", what.c_str());
}


// ---- Vertices: each hardware attribute as vec4 floats, NV2A formats
// converted as the hardware reads them; missing components (0, 0, 0, 1).
struct Vertices {
    uint32_t count = 0, mask = 0;
    std::vector<float> attr[16];
    uint32_t arena[16];  // an attribute in the vertex arena instead of `attr`: its first vertex (gfx::DrawCmd::arena)
    uint32_t constant = 0;  // bit n: attr[n] is one vec4 for every vertex (gfx::DrawCmd::constant_inputs)
    Vertices() { std::fill_n(arena, 16, gfx::DrawCmd::kNoArena); }
};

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
            out[0] = p[2] / 255.0f, out[1] = p[1] / 255.0f, out[2] = p[0] / 255.0f, out[3] = p[3] / 255.0f;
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
std::array<Slot, 16> slots(rt::Context& c, const char* fn) {
    const uint32_t vs = ld(c, device_storage() + kDevVertexShader);
    // The same 256 bytes of slots as the last draw's (most draws): the same answer.
    thread_local uint8_t t_bytes[256];
    thread_local std::array<Slot, 16> t_slots;
    thread_local bool t_valid = false;
    rt::check(mem(c), vs + 0x14, sizeof t_bytes, 0);
    const uint8_t* bytes = mem(c).base + vs + 0x14;
    if (t_valid && std::memcmp(t_bytes, bytes, sizeof t_bytes) == 0) return t_slots;
    std::array<Slot, 16> out{};
    for (uint32_t n = 0; n < 16; ++n) {
        const uint32_t a = vs + 0x14 + 16 * n;
        out[n] = {ld(c, a), ld(c, a + 4), ld(c, a + 8), 0};
        if (out[n].format == 2) continue;
        out[n].bytes = attribute_bytes(out[n].format);
        if (!out[n].bytes || out[n].stream > 15)
            unmodelled(fn, strf("vertex attribute %u: format %#x, stream %u", n, out[n].format, out[n].stream));
    }
    std::memcpy(t_bytes, bytes, sizeof t_bytes);
    t_slots = out, t_valid = true;
    return out;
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

// Runs not drawn lately leave the arena (once a swap).
void sweep_vertex_runs(Device& d, uint32_t idle) {
    for (auto it = d.vertex_runs.begin(); it != d.vertex_runs.end();) {
        if (d.swaps - it->second.used > idle) {
            forget_vertex_run(d, it->second);
            it = d.vertex_runs.erase(it);
            d.vertex_runs_front.clear();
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
bool stream_from_arena(rt::Context& c, Device& d, const std::array<Slot, 16>& sl, uint32_t stream, uint32_t base, uint32_t stream_at,
                       uint32_t stride, uint32_t count, Vertices& v) {
    static const bool off = [] { const char* e = std::getenv("QILIN_NO_VERTEX_CACHE"); return e && *e == '1'; }();
    if (off || count < kArenaMinVertices) return false;
    // The attributes it feeds, and the bytes they read.
    uint64_t layout = 0x9E3779B97F4A7C15ull;
    uint32_t lo = UINT32_MAX, hi = 0;
    for (uint32_t n = 0; n < 16; ++n) {
        if (!sl[n].bytes || sl[n].stream != stream) continue;
        layout = (layout ^ (uint64_t(n) << 56 | uint64_t(sl[n].offset) << 24 | sl[n].format)) * 0xFF51AFD7ED558CCDull;
        lo = std::min(lo, sl[n].offset), hi = std::max(hi, sl[n].offset + sl[n].bytes);
    }
    const uint32_t src_at = stream_at + lo;
    const uint64_t span = uint64_t(stride) * (count - 1) + (hi - lo);
    if (uint64_t(src_at) + span > 0x100000000ull) return false;
    rt::check(mem(c), src_at, span, 0);
    const uint8_t* src = mem(c).base + src_at;
    const uint64_t key = (uint64_t(stream_at) << 32 | stride) * 0x9E3779B97F4A7C15ull ^ uint64_t(count) * 0xC2B2AE3D27D4EB4Full ^ layout;
    Device::VertexRun& r = d.vertex_runs_front.get(d.vertex_runs, key);
    const bool same_run = r.at == stream_at && r.stride == stride && r.count == count && r.layout == layout && r.base == base;
    if (!same_run) {  // new, or another run under the same key: start over
        forget_vertex_run(d, r);
        r = Device::VertexRun{};
        r.at = stream_at, r.stride = stride, r.count = count, r.layout = layout, r.base = base;
    }
    if (!r.buffer) r.buffer = &d.track.buffers[base];
    r.used = d.swaps;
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
            sweep_vertex_runs(d, 2);
            if (!d.renderer->arena_alloc(count, &r.first)) return ++d.arena_full, false;
        }
        r.vertices = count;
        for (uint32_t n = 0; n < 16; ++n) {
            if (!sl[n].bytes || sl[n].stream != stream) continue;
            convert_attribute_run(mem(c).base + stream_at + sl[n].offset, stride, count, sl[n].format, d.renderer->arena_attribute(n, r.first));
        }
        r.src.assign(src, src + span);
        r.seen = seen_now(d, since);
    }
    for (uint32_t n = 0; n < 16; ++n) {
        if (!sl[n].bytes || sl[n].stream != stream) continue;
        v.mask |= 1u << n;
        v.arena[n] = r.first;
    }
    return true;
}

Vertices& vertex_arrays(rt::Context& c, const char* fn, uint32_t base, uint32_t first, uint32_t count) {
    if (ld(c, g_d3d_addresses->dirty_flags) & 0x40000000u) unmodelled(fn, "a draw from SetVertexShaderInput streams");
    Device& d = device(fn);
    if (c.fs_base != d.track.draw_thread && d.track.exact) {  // the tracking's premise: one thread draws
        d.track.exact = false;
        std::printf("qilin_run: D3D: a draw from a second thread (%08X): every texture and vertex run is compared each frame from now on\n", c.fs_base);
    }
    Vertices& v = take_vertices();
    v.count = count;
    const auto sl = slots(c, fn);
    uint32_t streams_done = 0;  // streams taken from the vertex arena
    for (uint32_t n = 0; n < 16; ++n) {
        if (!sl[n].bytes) continue;
        const uint32_t entry = g_d3d_addresses->streams + 12 * sl[n].stream;
        const uint32_t stride = ld(c, entry), vb = ld(c, entry + 8);
        if (!vb) unmodelled(fn, strf("vertex attribute %u reads stream %u, which has no buffer", n, sl[n].stream));
        const uint32_t stream_at = ld(c, vb + 4) + ld(c, entry + 4) + stride * (base + first);
        if (streams_done & (1u << sl[n].stream)) continue;
        if (stream_from_arena(c, d, sl, sl[n].stream, ld(c, vb + 4), stream_at, stride, count, v)) {
            streams_done |= 1u << sl[n].stream;
            continue;
        }
        const uint32_t at = stream_at + sl[n].offset;
        v.mask |= 1u << n;
        v.attr[n].resize(size_t(count) * 4);
        if (!count) continue;
        // The whole run, checked once (as the byte loads it replaces were), then read in place.
        const uint64_t span = uint64_t(stride) * (count - 1) + sl[n].bytes;
        if (uint64_t(at) + span > 0x100000000ull) unmodelled(fn, strf("vertex attribute %u runs past 4 GB", n));
        rt::check(mem(c), at, span, 0);
        convert_attribute_run(mem(c).base + at, stride, count, sl[n].format, v.attr[n].data());
    }
    return v;
}

// NV2A primitives (D3DPRIMITIVETYPE has the same numbers) as Vulkan's:
// loops, fans, quads, quad strips and polygons become indexed lists.
gfx::Primitive convert_primitive(const char* fn, uint32_t prim, std::vector<uint32_t>& seq, bool& indexed) {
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
    // Kinds Vulkan draws as they are hand the buffer back unused (before,
    // it went with `out`, and the next fan or quad list allocated anew).
    auto as_is = [&](gfx::Primitive p) {
        t_converted = std::move(out);
        return p;
    };
    switch (prim) {
        case 1: return as_is(gfx::Primitive::Points);
        case 2: return as_is(gfx::Primitive::Lines);
        case 4: return as_is(gfx::Primitive::LineStrip);
        case 5: return as_is(gfx::Primitive::Triangles);
        case 6: return as_is(gfx::Primitive::TriangleStrip);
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

void color_to_float(uint32_t argb, float* out) {
    out[0] = float(argb >> 16 & 0xFF) / 255.0f, out[1] = float(argb >> 8 & 0xFF) / 255.0f, out[2] = float(argb & 0xFF) / 255.0f;
    out[3] = float(argb >> 24) / 255.0f;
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
    kRsZBias = 130, kRsLineWidth = 138,
};
// The table's states, the complex ones last (117-145).
constexpr uint32_t kRsCount = 146;
uint32_t rs_slot(uint32_t state) { return g_d3d_addresses->render_states + 4 * state; }

// A texture stage's texture, decoded and uploaded once (and again when its
// texels change; they're compared once a frame).
const Device::CachedTexture* target_texture(rt::Context& c, Device& d, uint32_t tex);
const Device::CachedTexture* depth_texture(rt::Context& c, Device& d, uint32_t tex);
// A palettized (P8) texture reads the stage's palette, which the device
// keeps at +0xC08 (SetPalette, lifted): 256
// A8R8G8B8 entries at most (D3DPalette's size code: 256 >> code), part of
// what the cached texture is made from.
const Device::CachedTexture* stage_texture(rt::Context& c, Device& d, const char* fn, uint32_t tex, uint32_t stage) {
    if (const Device::CachedTexture* t = target_texture(c, d, tex)) return t;
    if (const Device::CachedTexture* t = depth_texture(c, d, tex)) return t;
    const uint32_t format = ld(c, tex + 12), size = ld(c, tex + 16), data = ld(c, tex + 4);
    gfx::TextureShape shape;
    std::string why;
    if (!gfx::texture_shape(format, size, &shape, &why)) unmodelled(fn, why);
    if (size_t(data) + shape.bytes > c.mem_size) unmodelled(fn, strf("a texture past the end of memory (%08X)", data));
    uint8_t palette[256 * 4] = {};
    uint64_t palette_hash = 0;
    if (shape.palettized) {
        const uint32_t pal = ld(c, device_storage() + kDevPalettes + 4 * stage);
        if (!pal) unmodelled(fn, strf("a palettized texture on stage %u with no palette", stage));
        const uint32_t entries = 256u >> ((ld(c, pal) >> 30) & 3), pdata = ld(c, pal + 4);
        std::memcpy(palette, c.mem + pdata, entries * 4);
        palette_hash = hash_bytes(palette, sizeof palette) | 1;
    }
    const uint64_t key = (uint64_t(data) << 32 ^ uint64_t(format) * 0x9E3779B1u ^ size) + palette_hash * 31;
    Device::CachedTexture& e = d.textures_front.get(d.textures, key);
    const uint8_t* texels = c.mem + data;
    const Since since = texture_since(d, data, shape.bytes, e.id ? e.seen : 0);
    // Texture packs: decoded again when the packs have changed since it was
    // last (or it is a replacement and they're off now), or its replacement
    // has been read since (texture_packs.hpp).
    const bool packs_again = e.id && ((e.pack_generation != d.packs.generation() && (d.packs.active() || e.pack_replaced)) ||
                                      (!e.pack_waiting.empty() && d.packs.ready(e.pack_waiting)));
    if (!packs_again && (since == Since::Same || (since == Since::EachFrame && e.checked == d.swaps))) {
        if (since == Since::Same && check_tracking() && std::memcmp(e.texels.data(), texels, shape.bytes) != 0)
            tracking_missed(d, "a texture", data);
        return &e;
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
        e.pack_generation = d.packs.generation(), e.pack_waiting.clear(), e.pack_replaced = false;
        if (e.id && !packs_again) e.pack_churn = d.swaps - e.pack_changed <= 30 ? e.pack_churn + 1 : 0, e.pack_changed = d.swaps;
        if (d.packs.active() && t.faces == 1 && t.depth == 1 && !t.linear) {
            const std::string name =
                pack_name(t.width, t.height, pack_key(pack_bytes_hash(texels, shape.bytes), format, size, shape.palettized ? pack_bytes_hash(palette, sizeof palette) : 0));
            if (d.packs.has(name)) {
                if (const PackImage* p = d.packs.replacement(name, t.levels > 1)) {
                    // (Every level, one after the other, as TextureData lays them out.)
                    t = gfx::TextureData{};
                    t.width = p->width, t.height = p->height, t.levels = p->levels;
                    t.rgba.resize(p->pixels.size() * 4);
                    std::memcpy(t.rgba.data(), p->pixels.data(), t.rgba.size());
                    e.pack_replaced = true;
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
        e.dims = t.dims(), e.linear = t.linear, e.width = t.width, e.height = t.height, e.depth = t.depth;
    }
    e.checked = d.swaps;
    e.seen = seen_now(d, since);
    return &e;
}

gfx::SamplerDesc stage_sampler(rt::Context& c, const char* fn, uint32_t stage, const Device::CachedTexture& t, uint32_t levels) {
    auto ts = [&](uint32_t i) { return ld(c, g_d3d_addresses->texture_states + 4 * (32 * stage + i)); };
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
    s.u = address(ts(0)), s.v = address(ts(1)), s.w = address(ts(2));
    if (t.linear) s.u = s.v = s.w = gfx::Address::Clamp;  // the hardware only clamps linear textures
    s.mag = filter(ts(3)), s.min = filter(ts(4));
    s.mipmaps = ts(5) != 0 && levels > 1;
    s.mip = ts(5) >= 2 ? gfx::Filter::Linear : gfx::Filter::Nearest;
    s.max_level = levels ? levels - 1 : 0;
    s.min_level = s.mipmaps ? std::min(ts(7), s.max_level) : 0;  // D3DTSS_MAXMIPLEVEL: the most detailed level sampled
    s.lod_bias = std::bit_cast<float>(ts(6));
    s.border = ts(29);
    return s;
}

// The derived state the original computes for the GPU, at draw time: the
// viewport's screen-space scale and offset (0x15AAC0, which the vertex
// program reads as c-38 and c-37), from the viewport, the multisample
// scale, the screen-space offset (less half a pixel with the device's
// flag 0x8000) and the depth scale.
void viewport_constants(rt::Context& c, float scale[4], float offset[4]) {
    const uint32_t dev = device_storage();
    auto f = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    auto i2f = [&](uint32_t a) { return float(ld(c, a)); };  // fild of an unsigned field
    const float sx = f(dev + kDevSampleScale), sy = f(dev + kDevSampleScale + 4), zscale = f(dev + kDevZScale);
    float ox = i2f(dev + kDevViewport) * sx + f(dev + kDevScreenOffset);
    float oy = i2f(dev + kDevViewport + 4) * sy + f(dev + kDevScreenOffset + 4);
    if (ld(c, dev + kDevFlags) & 0x8000) ox -= 0.5f, oy -= 0.5f;
    const float hw = i2f(dev + kDevViewport + 8) * sx * 0.5f, hh = i2f(dev + kDevViewport + 12) * sy * -0.5f;
    const float minz = f(dev + kDevViewport + 16), maxz = f(dev + kDevViewport + 20);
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
    uint32_t data, width, height, pitch;
    bool rgb565, linear;

    uint32_t pixel(uint32_t x, uint32_t y) const {
        const uint32_t bpp = rgb565 ? 2u : 4u;
        return data + (linear ? y * pitch + x * bpp : gfx::swizzle_offset(x, y, 0, width, height, 1) * bpp);
    }
};

FrameMemory frame_memory(const rt::Context& c, const Device& d, uint32_t index) {
    const uint32_t surf = d.frame_buffers[index], format = (ld(c, surf + 12) >> 8) & 0xFF;
    const bool rgb565 = is_rgb565(format);
    const bool linear = format != kFmtR5G6B5;
    const uint32_t pitch = linear ? ((ld(c, surf + 16) >> 24) + 1) * 64 : d.width * 2;
    return {ld(c, surf + 4), d.width, d.height, pitch, rgb565, linear};
}

uint64_t cpu_frame_hash(const rt::Context& c, const Device& d, uint32_t index) {
    const FrameMemory frame = frame_memory(c, d, index);
    return hash_bytes(c.mem + frame.data, size_t(frame.pitch) * frame.height);
}
void cpu_frame_to_guest(rt::Context& c, Device& d, uint32_t index) {
    const gfx::Image im = d.renderer->read_frame_buffer(index);
    const FrameMemory frame = frame_memory(c, d, index);
    for (uint32_t y = 0; y < im.height; ++y)
        for (uint32_t x = 0; x < im.width; ++x) {
            const uint8_t* p = &im.rgba[(size_t(y) * im.width + x) * 4];
            const uint32_t at = frame.pixel(x, y);
            if (frame.rgb565) {
                const uint16_t pixel = uint16_t((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | (p[2] >> 3));
                rt::st16(mem(c), at, pixel, 0);
            } else {
                uint8_t* q = c.mem + at;
                q[0] = p[2], q[1] = p[1], q[2] = p[0], q[3] = p[3];  // B, G, R, A in memory
            }
        }
    const uint64_t h = cpu_frame_hash(c, d, index);
    for (auto& f : d.cpu_frames)
        if (f.index == index) return void(f.hash = h);
    d.cpu_frames.push_back({index, h});
}
void flush_cpu_frames(rt::Context& c, Device& d) {
    for (auto& f : d.cpu_frames) {
        const uint64_t h = cpu_frame_hash(c, d, f.index);
        if (h == f.hash) continue;
        f.hash = h;
        const FrameMemory frame = frame_memory(c, d, f.index);
        gfx::Image im{d.width, d.height, std::vector<uint8_t>(size_t(d.width) * d.height * 4)};
        for (uint32_t y = 0; y < d.height; ++y)
            for (uint32_t x = 0; x < d.width; ++x) {
                uint8_t* p = &im.rgba[(size_t(y) * d.width + x) * 4];
                const uint32_t at = frame.pixel(x, y);
                if (frame.rgb565) {
                    const uint16_t pixel = rt::ld16(mem(c), at, 0);
                    const uint32_t r = pixel >> 11, g = (pixel >> 5) & 63u, b = pixel & 31u;
                    p[0] = uint8_t((r << 3) | (r >> 2));
                    p[1] = uint8_t((g << 2) | (g >> 4));
                    p[2] = uint8_t((b << 3) | (b >> 2));
                    p[3] = 255;
                } else {
                    const uint8_t* q = c.mem + at;
                    p[0] = q[2], p[1] = q[1], p[2] = q[0], p[3] = q[3];
                }
            }
        d.renderer->write_frame_buffer(f.index, im);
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
    for (uint32_t y = 0; y < im.height; ++y)
        for (uint32_t x = 0; x < im.width; ++x) {
            uint8_t* p = c.mem + data + texel_offset(x, y, im.width, im.height, linear, pitch);
            const uint8_t* i = &im.rgba[(size_t(y) * im.width + x) * 4];
            p[0] = i[2], p[1] = i[1], p[2] = i[0], p[3] = i[3];
        }
}

// A texture the GPU drew into, handed back to guest memory: its image read
// back into the texels, as the console's memory would hold them, and the
// renderer's image dropped, so the memory is the texture again.
void hand_back_target(rt::Context& c, Device& d, uint32_t data) {
    auto it = d.targets.find(data);
    if (it == d.targets.end()) return;
    const Device::TargetTexture& t = it->second;
    if (trace_draws(d)) trace_line(strf("handback %u rt=%08X\n", d.swaps, data));
    image_to_guest(c, data, t.texture.linear, t.pitch, d.renderer->read_render_target(t.texture.id));
    d.renderer->destroy_texture(t.texture.id);
    d.targets.erase(it);
}

// The renderer's image for a texture's texels at `data` that the GPU draws
// or copies into (by the guest address of its texels), made the first
// time, and starting from (or taking again) what the guest's memory holds
// when the CPU has written it since: on the Xbox the GPU writes over the
// texture's memory.
Device::TargetTexture& texture_target(rt::Context& c, Device& d, uint32_t data, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pitch) {
    Device::TargetTexture& t = d.targets[data];
    const bool compare = !t.texture.id || t.checked_swap != d.swaps || t.checked_epoch != d.memory_epoch;
    const uint64_t guest = compare ? hash_bytes(c.mem + data, size_t(w) * h * 4, 0x9E3779B97F4A7C15ull) : t.guest;
    const bool linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    if (!t.texture.id || t.texture.width != w || t.texture.height != h || t.format != fmt) {
        if (t.texture.id) d.renderer->destroy_texture(t.texture.id);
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
    if (t.guest != guest && trace_draws(d)) trace_line(strf("upload %u rt=%08X id=%u\n", d.swaps, data, t.texture.id));
    if (t.guest != guest) d.renderer->write_render_target(t.texture.id, guest_image(c, data, w, h, linear, pitch));
    t.guest = guest;
    t.checked_swap = d.swaps, t.checked_epoch = d.memory_epoch;
    return t;
}

std::pair<uint32_t, uint32_t> apply_target(rt::Context& c, Device& d, const char* fn) {
    if (!d.cpu_frames.empty()) flush_cpu_frames(c, d);
    const uint32_t target = ld(c, device_storage() + kDevRenderTarget), depth = ld(c, device_storage() + kDevDepth);
    // The back buffer takes the depth surface asked for too (GBTGhoulies'
    // 0.49.0): none when the game set none, the device's own (whatever its
    // format), or another surface's, found below as for a texture.
    const bool back = target == d.frame_buffers[d.renderer->back_index()];
    if (back && (!depth || depth == d.depth)) {
        d.renderer->set_render_target(0, depth ? gfx::Renderer::kDeviceDepth : 0);
        return {d.width, d.height};
    }
    for (uint32_t fb : d.frame_buffers)
        if (fb == target && !back) unmodelled(fn, "drawing into the front buffer");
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
        if (depth == d.depth) {
            depth_id = gfx::Renderer::kDeviceDepth;
        } else {
            const uint32_t ddata = ld(c, depth + 4);
            // Its memory was a texture the GPU drew into, or a frame copied
            // into one: that image isn't what it holds any more (the game
            // reuses memory a page turn's copy had for a depth surface).
            if (auto old = d.targets.find(ddata); old != d.targets.end()) {
                if (trace_draws(d)) trace_line(strf("dropped %u rt=%08X now depth\n", d.swaps, ddata));
                d.renderer->destroy_texture(old->second.texture.id);
                d.targets.erase(old);
            }
            Device::DepthTarget& dt = d.depth_targets[ddata];
            if (!dt.id || dt.width != dw || dt.height != dh) {
                if (dt.id) d.renderer->destroy_texture(dt.id);
                if (dt.packed.id) d.renderer->destroy_texture(dt.packed.id);
                dt = {};
                dt.id = d.renderer->create_depth_target(dw, dh), dt.width = dw, dt.height = dh;
                dt.checked_swap = ~0u;
            }
            dt.linear = dfmt == kFmtLinD24S8;
            ++dt.drawn;
            if (dt.checked_swap != d.swaps || dt.checked_epoch != d.memory_epoch) {
                if (size_t(ddata) + size_t(dw) * dh * 4 <= c.mem_size)
                    dt.guest = hash_bytes(c.mem + ddata, size_t(dw) * dh * 4, 0x9E3779B97F4A7C15ull);
                dt.checked_swap = d.swaps, dt.checked_epoch = d.memory_epoch;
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
const Device::CachedTexture* depth_texture(rt::Context& c, Device& d, uint32_t tex) {
    const uint32_t data = ld(c, tex + 4);
    auto it = d.depth_targets.find(data);
    if (it == d.depth_targets.end()) return nullptr;
    Device::DepthTarget& dt = it->second;
    const uint32_t format = ld(c, tex + 12), fmt = (format >> 8) & 0xFF;
    const bool linear = fmt == kFmtLinA8R8G8B8 || fmt == kFmtLinX8R8G8B8;
    if (!(linear || fmt == kFmtA8R8G8B8 || fmt == kFmtX8R8G8B8) || linear != dt.linear || ((format >> 16) & 0xF) > 1) return nullptr;
    const auto [w, h] = surface_size(c, tex);
    if (w > dt.width || h > dt.height) return nullptr;
    if (dt.checked_swap != d.swaps || dt.checked_epoch != d.memory_epoch) {
        const bool cpu_wrote = size_t(data) + size_t(dt.width) * dt.height * 4 > c.mem_size ||
                               hash_bytes(c.mem + data, size_t(dt.width) * dt.height * 4, 0x9E3779B97F4A7C15ull) != dt.guest;
        if (cpu_wrote) {  // the memory holds something else now
            if (trace_draws(d)) trace_line(strf("dropped %u depth=%08X\n", d.swaps, data));
            d.renderer->destroy_texture(dt.id);
            if (dt.packed.id) d.renderer->destroy_texture(dt.packed.id);
            d.depth_targets.erase(it);
            return nullptr;
        }
        dt.checked_swap = d.swaps, dt.checked_epoch = d.memory_epoch;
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
const Device::CachedTexture* target_texture(rt::Context& c, Device& d, uint32_t tex) {
    const uint32_t data = ld(c, tex + 4);
    auto it = d.targets.find(data);
    if (it == d.targets.end()) return nullptr;
    Device::TargetTexture& t = it->second;
    const uint32_t format = ld(c, tex + 12), fmt = (format >> 8) & 0xFF;
    const auto [w, h] = surface_size(c, tex);
    const bool same_shape = fmt == t.format && w == t.texture.width && h == t.texture.height && ((format >> 16) & 0xF) <= 1;
    const bool compare = t.checked_swap != d.swaps || t.checked_epoch != d.memory_epoch;
    const bool cpu_wrote = compare && hash_bytes(c.mem + data, size_t(t.texture.width) * t.texture.height * 4, 0x9E3779B97F4A7C15ull) != t.guest;
    if ((!same_shape || cpu_wrote) && trace_draws(d)) trace_line(strf("dropped %u rt=%08X shape=%d cpu=%d\n", d.swaps, data, same_shape, cpu_wrote));
    if (!same_shape || cpu_wrote) {  // the memory holds something else now
        d.renderer->destroy_texture(t.texture.id);
        d.targets.erase(it);
        return nullptr;
    }
    t.checked_swap = d.swaps, t.checked_epoch = d.memory_epoch;
    return &t.texture;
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
// 0 none, 1 the matrix with D3DTTFF_COUNT2 or COUNT3 (the coordinates as
// they are), 2 and 3 D3DTTFF_PROJECTED with COUNT3 and COUNT4 (the last
// one divides, as the sampler divides by q). Anything else stops.
uint32_t texture_transform_mode(const char* fn, uint32_t stage, uint32_t flags, uint32_t input_size) {
    const uint32_t count = flags & 0xFF;
    if (!flags) return 0;
    if (flags & ~0x1FFu || count < 1 || count > 4) unmodelled(fn, strf("texture transform flags %#x on stage %u", flags, stage));
    if (input_size == 4 && !(flags & 0x100u)) unmodelled(fn, strf("a texture transform (flags %#x) of four-component coordinates on stage %u", flags, stage));
    if (!(flags & 0x100u)) {
        if (count == 1 || count == 4) unmodelled(fn, strf("texture transform flags %#x on stage %u", flags, stage));
        return 1;
    }
    if (count < 3) unmodelled(fn, strf("projected texture transform flags %#x on stage %u", flags, stage));
    return count == 3 ? 2 : 3;
}
// The coordinates' components (1-4) for set n of an FVF.
uint32_t fvf_tex_size(uint32_t fvf, uint32_t n) {
    constexpr uint32_t kSize[4] = {2, 3, 4, 1};
    return kSize[(fvf >> (16 + 2 * n)) & 3];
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

struct Lighting {
    bool on = false, normalize = false, specular = false, local_viewer = false, two_sided = false;
    // Sources, front then back: 0 the material, 1 the vertex's diffuse (v3), 2 its specular (v4).
    uint8_t diffuse[2] = {}, ambient[2] = {}, emissive[2] = {}, specular_source[2] = {};
    std::vector<uint32_t> lights;  // enabled lights' records, in the list's order
    std::vector<uint8_t> types;
};

// The fixed-function program for a draw (its program only if `known`
// doesn't know its key), with the vertex format and lighting it was made
// for, which the draw's constants are made from too.
struct FixedFunction {
    gfx::vsh::Program program;
    uint64_t key = 0;
    uint32_t fvf = 0;
    Lighting lit;
};

Lighting lighting_of(const rt::Context& c, const char* fn, uint32_t fvf) {
    auto rs = [&](uint32_t i) { return ld(c, g_d3d_addresses->render_states + 4 * i); };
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
    for (uint32_t rec = ld(c, device_storage() + kDevEnabledLights); rec && l.lights.size() < 8; rec = ld(c, rec + 0x8C)) {
        const uint32_t type = ld(c, rec);
        if (type < kLightPoint || type > kLightDirectional) unmodelled(fn, strf("light type %u", type));
        l.lights.push_back(rec);
        l.types.push_back(uint8_t(type));
    }
    // The runtime sets the local viewer only with lights enabled (0x162308).
    l.local_viewer = rs(kRsLocalViewer) != 0 && !l.lights.empty();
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
void lighting_constants(const rt::Context& c, const Lighting& l, float* out) {
    auto f = [&](uint32_t a) { return std::bit_cast<float>(ld(c, a)); };
    auto set = [&](uint32_t reg, float x, float y, float z, float w) { out[4 * reg] = x, out[4 * reg + 1] = y, out[4 * reg + 2] = z, out[4 * reg + 3] = w; };
    auto matrix = [&](uint32_t state, double m[4][4]) {
        for (int k = 0; k < 16; ++k) m[k / 4][k % 4] = f(device_storage() + kDevTransforms + 64 * state + 4 * uint32_t(k));
    };
    double w[4][4], v[4][4], wv[4][4] = {};
    matrix(kTsWorld, w), matrix(kTsView, v);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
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
    auto colour = [&](uint32_t reg, uint32_t state) {
        const uint32_t x = ld(c, g_d3d_addresses->render_states + 4 * state);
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
    material(kCMaterial, device_storage() + kDevMaterial), material(kCBackMaterial, device_storage() + kDevBackMaterial);
    set(kCZeroOne, 0.0f, 1.0f, 0.0f, 0.0f);
    set(kCPower, f(device_storage() + kDevMaterial + 64), f(device_storage() + kDevBackMaterial + 64), 0.0f, -1.0f);
    for (size_t i = 0; i < l.lights.size(); ++i) {
        const uint32_t rec = l.lights[i], b = uint32_t(kCLights + kCPerLight * i);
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
        if (l.types[i] == kLightDirectional) set(b, float(to_light[0]), float(to_light[1]), float(to_light[2]), 0.0f);
        else set(b, float(pe[0]), float(pe[1]), float(pe[2]), 1.0f);
        set(b + 1, float(to_light[0]), float(to_light[1]), float(to_light[2]), 0.0f);
        set(b + 2, f(rec + 4), f(rec + 8), f(rec + 12), f(rec + 16));
        set(b + 3, f(rec + 36), f(rec + 40), f(rec + 44), f(rec + 48));
        set(b + 4, f(rec + 20), f(rec + 24), f(rec + 28), f(rec + 32));
        set(b + 5, f(rec + 0x54), f(rec + 0x58), f(rec + 0x5C), f(rec + 0x4C));
        const double cos_inner = std::cos(0.5 * f(rec + 0x60)), cos_outer = std::cos(0.5 * f(rec + 0x64));
        const double span = cos_inner - cos_outer;
        set(b + 6, float(cos_outer), float(span > 1e-6 ? 1.0 / span : 1e6), f(rec + 0x50), 0.0f);
        // The half vector towards (0, 0, −1), as the runtime writes it.
        const double h[3] = {to_light[0], to_light[1], to_light[2] - 1.0};
        const double hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]), hn = hl > 0 ? 1.0 / hl : 0.0;
        set(b + 7, float(h[0] * hn), float(h[1] * hn), float(h[2] * hn), 0.0f);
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
            std::fprintf(stderr, "qilin: the lighting program reads two constants in one instruction\n");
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
    const bool positional = std::ranges::any_of(l.types, [](uint8_t t) { return t != kLightDirectional; });
    const bool specular = l.specular && !l.lights.empty();
    if (positional || (specular && l.local_viewer))
        for (uint8_t row = 0; row < 3; ++row) mac(Mac::Dp4, 5, row == 0 ? "x" : row == 1 ? "y" : "z", v(0), k(4 + row));  // r5: eye position
    if (!l.lights.empty()) {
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
        if (!l.local_viewer && l.types[i] == kLightDirectional) {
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
        for (size_t i = 0; i < l.lights.size(); ++i) {
            const int b = kCLights + kCPerLight * int(i);
            if (l.types[i] == kLightDirectional) {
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
            if (l.types[i] == kLightSpot) {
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
        if (!l.lights.empty()) mac(Mac::Mad, 0, "xyz", D, r(8), r(0));
        mac(Mac::Add, 0, "xyz", r(0), E, {}, colour);
        mac(Mac::Mov, 0, "w", Arg{sw(D.o, "w"), D.c}, {}, {}, colour);
        if (specular) {
            mac(Mac::Mul, 0, "xyz", S, r(2), {}, spec);
            mac(Mac::Mov, 0, "w", v(4, "w"), {}, {}, spec);  // the vertex's specular alpha (the fog's)
        }
    };
    side(0);
    if (l.two_sided) {
        if (!l.lights.empty()) mac(Mac::Mov, 6, "xyz", neg(r(6)));  // the back faces the other way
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
    const uint32_t handle = ld(c, device_storage() + kDevVertexShader + 4);
    if (!(handle & 1u)) return handle;
    const uint32_t vs = ld(c, device_storage() + kDevVertexShader);
    auto format = [&](uint32_t n) { return ld(c, vs + 0x14 + 16 * n + 8); };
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
FixedFunction fixed_function_program(rt::Context& c, const char* fn, bool points, const std::function<bool(uint64_t)>& known) {
    using namespace gfx::vsh;
    const uint32_t fvf = vertex_format(c, fn);
    auto rs = [&](uint32_t i) { return ld(c, g_d3d_addresses->render_states + 4 * i); };
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, g_d3d_addresses->texture_states + 4 * (32 * stage + i)); };
    const uint32_t position = fvf & 0xE, texcount = (fvf >> 8) & 0xF;
    if (position != 0x2) unmodelled(fn, strf("the fixed-function pipeline with FVF %#x (positions other than D3DFVF_XYZ)", fvf));
    // Normals (D3DFVF_NORMAL) are read only by lighting and texture
    // coordinate generation, which stop below until they're modelled.
    if (fvf & ~0xFFFF0FF2u) unmodelled(fn, strf("FVF %#x", fvf));
    FixedFunction f;
    f.fvf = fvf;
    f.lit = lighting_of(c, fn, fvf);
    const Lighting& lit = f.lit;
    if (rs(kRsVertexBlend)) unmodelled(fn, "vertex blending (D3DRS_VERTEXBLEND)");
    for (uint32_t n = 0; n < texcount; ++n) {
        if (ts(n, kTsTexCoordIndex) != n) unmodelled(fn, strf("stage %u's texture coordinates from set %#x", n, ts(n, kTsTexCoordIndex)));
        if (((fvf >> (16 + 2 * n)) & 3) == 3) unmodelled(fn, strf("FVF %#x: one-component texture coordinates", fvf));
    }
    uint64_t transforms = 0;  // 3 bits a stage: texture_transform_mode
    for (uint32_t n = 0; n < texcount && n < 4; ++n)
        transforms |= uint64_t(texture_transform_mode(fn, n, ts(n, kTsTextureTransformFlags), fvf_tex_size(fvf, n))) << (3 * n);

    // The fog coordinate, as the original sets the fog unit's source: the
    // specular alpha without a table mode, else eye-space z (planar), or the
    // distance to the eye with D3DRS_RANGEFOGENABLE (radial); the model-view
    // transform's columns in c4-c7 (fixed_function_constants).
    const uint32_t fog_gen = rs(kRsFogEnable) ? (rs(kRsFogTableMode) == 0 ? 0u : rs(kRsRangeFogEnable) ? 1u : 2u) : 3u;

    const bool point_scale = points && rs(kRsPointScaleEnable);
    {  // the key: everything the program depends on
        uint32_t k[6 + 8];  // (at most eight lights' types)
        const uint32_t head[6] = {fvf, fog_gen, uint32_t(points) | uint32_t(point_scale) << 1, uint32_t(transforms), uint32_t(transforms >> 32),
                                   uint32_t(lit.on) | uint32_t(lit.normalize) << 1 | uint32_t(lit.diffuse[0]) << 2 | uint32_t(lit.ambient[0]) << 4 |
                                       uint32_t(lit.emissive[0]) << 6 | uint32_t(lit.specular_source[0]) << 8 | uint32_t(lit.diffuse[1]) << 10 |
                                       uint32_t(lit.ambient[1]) << 12 | uint32_t(lit.emissive[1]) << 14 | uint32_t(lit.specular_source[1]) << 16 |
                                       uint32_t(lit.specular) << 18 | uint32_t(lit.local_viewer) << 19 | uint32_t(lit.two_sided) << 20};
        std::copy_n(head, 6, k);
        size_t n = 6;
        for (uint8_t t : lit.types) k[n++] = t;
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
    if (!lit.on || !lit.specular || lit.lights.empty()) mov(kD1, 4);  // else the lights' specular
    if (lit.on && lit.two_sided && (!lit.specular || lit.lights.empty())) mov(kB1, 4);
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
    for (uint8_t n = 0; n < texcount; ++n) {
        if (n >= 4 || !((transforms >> (3 * n)) & 7)) {
            mov(uint8_t(kT0 + n), uint8_t(9 + n));
            continue;
        }
        for (uint8_t row = 0; row < 4; ++row) {  // dp4 oT<n>.<row>, v<9+n>, c<10 + 4n + row> (texture_transform_constants)
            Instruction in;
            in.mac = Mac::Dp4, in.a = input(uint8_t(9 + n)), in.b = konst(), in.constant = uint8_t(10 + 4 * n + row);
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
    const float wscale = ld(c, rs_slot(kRsZEnable)) == 2 ? f(dev + kDevZScale) * f(dev + kDevWScale) : 1.0f;
    const float half = (ld(c, dev + kDevFlags) & 0x8000) ? 0.5f : 0.0f;
    const float c96[4] = {f(dev + kDevSampleScale), f(dev + kDevSampleScale + 4), f(dev + kDevZScale), wscale};
    const float c95[4] = {f(dev + kDevScreenOffset) - half, f(dev + kDevScreenOffset + 4) - half, 0.0f, 0.0f};
    std::copy_n(c96, 4, vsu), std::copy_n(c95, 4, vsu + 4);
}

// The composite the fixed-function program reads in c0-c3: the columns of
// World × View × Projection (D3D's row vectors: clip = v · W · V · P).
void composite_constants(const rt::Context& c, float* out) {
    auto matrix = [&](uint32_t state, float m[4][4]) {
        for (int k = 0; k < 16; ++k) m[k / 4][k % 4] = std::bit_cast<float>(ld(c, device_storage() + kDevTransforms + 64 * state + 4 * k));
    };
    float w[4][4], v[4][4], p[4][4], wv[4][4] = {}, wvp[4][4] = {};
    matrix(kTsWorld, w), matrix(kTsView, v), matrix(kTsProjection, p);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) wv[i][j] += w[i][k] * v[k][j];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) wvp[i][j] += wv[i][k] * p[k][j];
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) out[col * 4 + row] = wvp[row][col], out[16 + col * 4 + row] = wv[row][col];
}

// The texture transforms' constants for the program (c10 + 4n on, for
// stage n): the columns of the matrix (D3DTS_TEXTURE0 + n) that make each of
// oT's components from the coordinates as the vertex fetch gives them, the
// absent components 0 and the last 1. D3D extends coordinates with 1 and
// then 0s ((u, v) as (u, v, 1, 0), so a 2D transform's translation is its
// third row); the fetch extends with 0s and a final 1, so the matrix's rows
// are moved to match. Projected, the divisor goes to q, which the sampler
// divides by; otherwise q is 1.
void texture_transform_constants(const rt::Context& c, uint32_t fvf, float* out) {
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, g_d3d_addresses->texture_states + 4 * (32 * stage + i)); };
    const uint32_t texcount = std::min<uint32_t>((fvf >> 8) & 0xF, 4);
    for (uint32_t n = 0; n < texcount; ++n) {
        const uint32_t flags = ts(n, kTsTextureTransformFlags);
        if (!flags) continue;
        float m[4][4];
        for (int k = 0; k < 16; ++k) m[k / 4][k % 4] = std::bit_cast<float>(ld(c, device_storage() + kDevTransforms + 64 * (kTsTexture0 + n) + 4 * uint32_t(k)));
        float rows[4][4] = {};  // the matrix by the fetch's components
        switch (fvf_tex_size(fvf, n)) {
            case 1: std::copy_n(m[0], 4, rows[0]), std::copy_n(m[1], 4, rows[3]); break;
            case 2: std::copy_n(m[0], 4, rows[0]), std::copy_n(m[1], 4, rows[1]), std::copy_n(m[2], 4, rows[3]); break;
            default: std::memcpy(rows, m, sizeof m); break;
        }
        const uint32_t count = flags & 0xFF;
        const bool projected = flags & 0x100u;
        // Which matrix column each of oT's components takes (-1: 0, -2: 1).
        int from[4] = {0, 1, count >= 3 && !projected ? 2 : -1, projected ? int(count) - 1 : -2};
        if (projected && count == 4) from[2] = 2;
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
FogUnit fog_unit(const rt::Context& c) {
    auto rs = [&](uint32_t i) { return ld(c, g_d3d_addresses->render_states + 4 * i); };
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
void default_final_combiner(const rt::Context& c, gfx::nv2a::CombinerSetup& cs) {
    auto rs = [&](uint32_t i) { return ld(c, g_d3d_addresses->render_states + 4 * i); };
    const bool specular = rs(kRsSpecularEnable) != 0;
    cs.final_abcd = rs(kRsFogEnable) ? 0x130C0300u | (specular ? 0x20000u : 0u) : (specular ? 0x0Eu : 0x0Cu);
    cs.final_efgh = 0x1C80u;
}

void fixed_function_combiners(rt::Context& c, const char* fn, gfx::nv2a::CombinerSetup& cs, std::vector<float>& fsu) {
    auto rs = [&](uint32_t i) { return ld(c, g_d3d_addresses->render_states + 4 * i); };
    auto ts = [&](uint32_t stage, uint32_t i) { return ld(c, g_d3d_addresses->texture_states + 4 * (32 * stage + i)); };
    cs = {};
    uint32_t stages = 0, modes = 0;
    for (uint32_t stage = 0; stage < 4; ++stage) {
        if (ts(stage, kTsColorOp) == 1) break;  // D3DTOP_DISABLE: this stage and all after it
        const uint32_t tex = ld(c, device_storage() + kDevTextures + 4 * stage);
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
            const uint32_t result = ts(stage, kTsResultArg) == 5 ? 13u : 12u;  // D3DTA_TEMP, else current
            if (ts(stage, kTsResultArg) != 1 && ts(stage, kTsResultArg) != 5)
                unmodelled(fn, strf("stage %u's result argument %#x", stage, ts(stage, kTsResultArg)));
            auto ab = [&](uint32_t a, uint32_t b) { return a << 24 | b << 16; };
            switch (op) {
                case 2: inputs = ab(alpha && ts(stage, base) == 1 ? (stage ? 0x1Cu : 0x14u) : arg(a1, alpha), kOne); outputs = result << 4; break;  // SELECTARG1
                case 3: inputs = ab(arg(a2, alpha), kOne); outputs = result << 4; break;                      // SELECTARG2
                case 4: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4; break;           // MODULATE
                case 5: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4 | 2u << 15; break; // MODULATE2X
                case 6: inputs = ab(arg(a1, alpha), arg(a2, alpha)); outputs = result << 4 | 4u << 15; break; // MODULATE4X
                case 7: inputs = ab(arg(a1, alpha), kOne) | arg(a2, alpha) << 8 | kOne; outputs = result << 8; break;  // ADD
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
        operation(true, cs.alpha_inputs[stage], cs.alpha_outputs[stage]);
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
    default_final_combiner(c, cs);  // as the original's flush sets it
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
// matrix (skinned models) is 3D. Anything else stops the runtime, named: a
// projection of another form, a perspective of both kinds or neither.
bool flat_layer(const rt::Context& c, const Device& d, const char* fn, bool passthrough, bool fixed_function, bool frame_buffer, uint64_t vs_key,
                const float* vsu) {
    if (passthrough) return true;
    bool ortho = false;
    float aspect = 0;
    if (fixed_function) {
        float p[16];  // D3DTS_PROJECTION, rows: w = x·_14 + y·_24 + z·_34 + _44
        for (uint32_t k = 0; k < 16; ++k) p[k] = std::bit_cast<float>(ld(c, device_storage() + kDevTransforms + 64 * kTsProjection + 4 * k));
        ortho = p[3] == 0 && p[7] == 0 && p[11] == 0 && p[15] != 0;
        const bool perspective = p[3] == 0 && p[7] == 0 && p[11] != 0 && p[15] == 0;
        if ((!ortho && !perspective) || p[1] != 0 || p[4] != 0 || p[0] == 0 || p[5] == 0)
            unmodelled(fn, strf("a projection that is neither orthographic nor a perspective along z (rows %g %g %g %g, %g %g %g %g, %g %g %g %g, %g %g %g %g)",
                                double(p[0]), double(p[1]), double(p[2]), double(p[3]), double(p[4]), double(p[5]), double(p[6]), double(p[7]),
                                double(p[8]), double(p[9]), double(p[10]), double(p[11]), double(p[12]), double(p[13]), double(p[14]), double(p[15])));
        aspect = std::fabs(p[5] / p[0]);
    } else {
        const auto it = d.position_matrix.find(vs_key);
        if (it == d.position_matrix.end() || it->second < 0) return false;
        const float* m = &vsu[size_t(it->second) * 4];  // the x row at m[0], the w row at m[12]
        const float* w = m + 12;
        const float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
        ortho = ww == 0;
        if (ortho && w[3] == 0) unmodelled(fn, "a vertex program's position matrix with no w");
        if (!ortho) {
            auto length_off_w = [&](const float* r) {
                const float k = (r[0] * w[0] + r[1] * w[1] + r[2] * w[2]) / ww;
                const float x = r[0] - k * w[0], y = r[1] - k * w[1], z = r[2] - k * w[2];
                return std::sqrt(x * x + y * y + z * z);
            };
            const float across = length_off_w(m), down = length_off_w(m + 4);
            if (!(across > 0) || !(down > 0)) unmodelled(fn, "a vertex program's perspective with a row along w alone");
            aspect = down / across;
        }
    }
    if (ortho) return true;
    if (!frame_buffer || !(d.aspect > 4.0f / 3.0f + 1e-3f)) return false;
    const float screen_shape = float(d.width) / float(d.height);
    const bool camera = camera_aspect(aspect), screen = std::fabs(aspect - screen_shape) <= 1e-3f * screen_shape;
    if (camera == screen)
        unmodelled(fn, strf("a %s perspective of aspect %g that is %s (swap %u)", fixed_function ? "fixed-function" : "vertex program's",
                            double(aspect), camera ? "both a camera's and the game's screen's" : "neither a camera's nor the game's screen's", d.swaps));
    return screen;
}

// Where a 2D draw lands in the frame buffer, across and down (the game's
// pixels): its vertices as given (pre-transformed, through c-96 and c-95) or
// through its position matrix and the viewport. Positions kept in the vertex
// arena are read from the guest's stream, from vertex `first` on. A draw laid
// out in 3D (the GUI's perspective) that reaches behind the eye goes past
// the screen's edges every way: it is across the whole frame (the front
// end's overhead wire), which stays as it is.
void flat_extent(const rt::Context& c, const char* fn, const Device& d, bool passthrough, uint64_t vs_key, const float* vsu, const Vertices& v,
                 uint32_t first, float* x0, float* x1, float* y0, float* y1) {
    const float* m = nullptr;
    if (!passthrough) {
        const auto it = d.position_matrix.find(vs_key);
        if (it == d.position_matrix.end() || it->second < 0) unmodelled(fn, "a 2D draw by a vertex program that doesn't place its vertices by one matrix");
        m = &vsu[size_t(it->second) * 4];  // the x row at m[0], the w row at m[12]
    }
    // (Told by the arena, not by v.attr[0], which keeps whatever the last
    // draw converted there: the draws' buffers are kept from draw to draw.)
    const bool in_arena = v.arena[0] != gfx::DrawCmd::kNoArena;
    if (!in_arena && (!(v.mask & 1) || v.attr[0].size() < ((v.constant & 1) ? 4 : size_t(v.count) * 4)))
        unmodelled(fn, "a 2D draw without positions");
    uint32_t stride = 0, at = 0, format = 0;
    if (in_arena) {  // as vertex_arrays reads attribute 0
        const uint32_t vs = ld(c, device_storage() + kDevVertexShader), stream = ld(c, vs + 0x14), entry = g_d3d_addresses->streams + 12 * stream;
        stride = ld(c, entry), format = ld(c, vs + 0x14 + 8);
        at = ld(c, ld(c, entry + 8) + 4) + ld(c, entry + 4) + stride * first + ld(c, vs + 0x14 + 4);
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
    }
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
void issue_draw(rt::Context& c, Device& d, const char* fn, uint32_t prim, Vertices& v, std::vector<uint32_t>& seq, bool indexed,
                uint32_t first, const RawIndices& raw = {}) {
    st(c, device_storage() + 8, ld(c, device_storage() + 8) | 0x800u);
    if (!v.count) return;
    // An attribute the vertices don't have reads the GPU's register for it.
    // The game never writes them itself (no SetVertexData*); SetVertexShader
    // with an FVF sets the colour ones its vertices lack: the diffuse and
    // back diffuse (v3, v7) white, the specular and back specular (v4, v8)
    // black (the shader object's flags 0x400, 0x800, 0x1000 and 0x2000
    // say which the vertices have). They stay so until set again.
    if (const uint32_t vs = ld(c, device_storage() + kDevVertexShader); !(ld(c, vs + 4) & 0x10u))
        absent_colour_registers(c, d, vs);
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
    const uint32_t dev = device_storage();
    // The render states, read once for the draw (each a load from guest
    // memory through a call before: about 100 a draw).
    uint32_t rsv[kRsCount];
    std::memcpy(rsv, mem(c).base + g_d3d_addresses->render_states, sizeof rsv);

    // The back buffer, or a texture the game renders into.
    const auto [target_w, target_h] = apply_target(c, d, fn);

    gfx::DrawCmd cmd;
    // The vertex program at the selected slot of the GPU's program memory,
    // or the fixed-function pipeline as one.
    const uint32_t vs_flags = ld(c, ld(c, dev + kDevVertexShader) + 4);
    const bool passthrough = vs_flags & 0x2;  // pre-transformed (XYZRHW) vertices
    const bool fixed_function = !(vs_flags & 0x10) && !passthrough;
    uint64_t vs_key = 0;
    std::optional<gfx::vsh::Program> prog;
    FixedFunction ff;  // the fixed-function program's key, format and lighting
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
                               (ld(c, dev + kDevFlags) & 0x2) ? g_d3d_addresses->passthrough_ortho : g_d3d_addresses->passthrough_perspective;
        const uint32_t dwords = start == g_d3d_addresses->passthrough_ortho ? 0x2Cu : 0x30u;
        std::vector<uint32_t> words{0x2078u | (dwords / 4) << 16};
        for (uint32_t i = 0; i < dwords; ++i) words.push_back(ld(c, start + 4 * i));
        vs_key = 0xF2F0000000000000ull ^ uint64_t(start) ^ (uint64_t(v.mask) << 40);
        if (!vs_known(vs_key)) {
            std::string error;
            prog = gfx::vsh::decode(words.data(), words.size(), &error);
            if (!prog) unmodelled(fn, "the passthrough program doesn't decode (" + error + ")");
        }
    } else if (fixed_function) {
        const uint64_t mask_bits = uint64_t(v.mask) << 40;
        ff = fixed_function_program(c, fn, prim == 1, [&](uint64_t key) { return vs_known(key ^ mask_bits); });
        vs_key = ff.key ^ mask_bits;
        if (!ff.program.code.empty()) prog = std::move(ff.program);  // else made already: d.vs_programs has it
    } else {
        // The program memory as D3D's shadow of it holds it (LoadVertexShader
        // and SetVertexShader, lifted, write it there).
        const uint32_t start = ld(c, dev + kDevVertexShader + 8);
        if (start >= 136) unmodelled(fn, strf("a vertex program at slot %u", start));
        thread_local std::vector<uint32_t> words;  // kept from draw to draw: no allocation each time
        words.assign(1, 0x2078u);
        for (uint32_t i = start; i < 136; ++i) {
            const uint32_t at = dev + kDevVsProgram + 16 * i;
            for (uint32_t k = 0; k < 4; ++k) words.push_back(ld(c, at + 4 * k));
            if (words.back() & 1) break;  // FINAL
        }
        words[0] |= uint32_t((words.size() - 1) / 4) << 16;  // the instruction count, as the header has it
        vs_key = hash_bytes(reinterpret_cast<const uint8_t*>(words.data()), words.size() * 4) ^ (uint64_t(v.mask) << 40) ^ 1;
        if (!vs_known(vs_key)) {
            std::string error;
            prog = gfx::vsh::decode(words.data(), words.size(), &error);
            if (!prog) unmodelled(fn, "a vertex program that doesn't decode (" + error + ")");
        }
    }
    if (!d.last_vs.code || d.last_vs.key != vs_key) {
        if (prog && !passthrough) d.position_matrix[vs_key] = position_matrix_of(*prog);
        auto& code = d.shaders[vs_key];
        if (code.empty()) {
            try {
                code = gfx::nv2a::vertex_program(*prog, v.mask);
            } catch (const std::exception& e) {
                unmodelled(fn, e.what());
            }
            d.vs_programs[vs_key] = *prog;
        }
        const auto it = d.vs_programs.find(vs_key);
        const gfx::vsh::Program* program = it != d.vs_programs.end() ? &it->second : nullptr;
        const auto runs = d.constant_runs.try_emplace(vs_key);
        if (runs.second) runs.first->second = constant_runs(program);
        d.last_vs = {vs_key, &code, program, &runs.first->second};
    }
    const std::vector<uint32_t>& vs_code = *d.last_vs.code;

    // The register combiners as the render states hold them.
    gfx::nv2a::CombinerSetup cs{};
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

    thread_local std::vector<float> fsu;
    fsu.assign(gfx::nv2a::kFsUniformVec4s * 4, 0.0f);
    const bool fixed_pixels = !ld(c, dev + kDevPixelShader);  // no pixel shader: the texture-stage operations
    if (fixed_pixels) {
        fixed_function_combiners(c, fn, cs, fsu);
        cs.alpha_func = rsv[kRsAlphaTestEnable] ? rsv[kRsAlphaFunc] : 0;
    } else if (!ld(c, dev + kDevPixelShader + 4)) {
        default_final_combiner(c, cs);  // as the original's flush: fog and specular for shaders without one
    }
    const FogUnit fog = fog_unit(c);
    cs.fog_mode = fog.mode;
    cs.point_sprite = prim == 1 && rsv[kRsPointSpriteEnable];
    // D3DTSS_ALPHAKILL (state 0xB, as the stage states' numbering above): a
    // texel of alpha 0 in such a stage isn't drawn (gfx/nv2a_ps.cpp).
    for (uint32_t stage = 0; stage < 4; ++stage)
        if (ld(c, g_d3d_addresses->texture_states + 4 * (32 * stage + 0xB))) cs.alpha_kill |= 1u << stage;
    // Two-sided lighting: the GPU colours triangles facing away with the
    // back colours, its front being D3DRS_FRONTFACE's winding on screen
    // (0x900 clockwise). The pipeline's front face is clockwise unless
    // D3DCULL_CW culls clockwise ones (see the cull mode below).
    // Only programs that write the back colours are modelled: the fixed-
    // function one does (lighting_program); what the GPU shows on the back
    // of a program that leaves them unwritten isn't known.
    if (rsv[kRsTwoSidedLighting]) {
        static const gfx::vsh::Program kNone;
        const auto& vp = d.last_vs.program ? *d.last_vs.program : kNone;
        if (!std::ranges::any_of(vp.code, [](const gfx::vsh::Instruction& in) { return in.out_mask && !in.out_is_const && in.out_address == gfx::vsh::kB0; }))
            unmodelled(fn, "two-sided lighting (D3DRS_TWOSIDEDLIGHTING) with a vertex program that doesn't write the back colours");
        const bool pipeline_front_cw = rsv[kRsCullMode] != 0x900, game_front_cw = rsv[kRsFrontFace] != 0x901;
        cs.two_sided = pipeline_front_cw == game_front_cw ? 1 : 2;
    }
    fsu[gfx::nv2a::kFsFogParams * 4 + 0] = fog.p0;
    fsu[gfx::nv2a::kFsFogParams * 4 + 1] = fog.p1;
    for (uint32_t stage = 0; stage < 4; ++stage) {
        fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 0] = fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 1] = 1;
        fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 2] = 1;
        const uint32_t mode = cs.texture_modes >> (5 * stage) & 0x1F;
        const uint32_t tex = ld(c, dev + kDevTextures + 4 * stage);
        // The bump-environment matrix and luminance terms, from the table
        // entries of the stage D3D pushed them for: the stage itself under a
        // pixel shader, else the one before (as D3D's texture-state flush does).
        if (stage && (mode == 6 || mode == 7)) {
            const uint32_t from = fixed_pixels ? stage - 1 : stage;
            auto tsf = [&](uint32_t i) { return std::bit_cast<float>(ld(c, g_d3d_addresses->texture_states + 4 * (32 * from + i))); };
            for (uint32_t k = 0; k < 4; ++k) fsu[(gfx::nv2a::kFsBumpMat + stage) * 4 + k] = tsf(kTsBumpEnvMat00 + k);
            fsu[(gfx::nv2a::kFsBumpLum + stage) * 4 + 0] = tsf(kTsBumpEnvLScale);
            fsu[(gfx::nv2a::kFsBumpLum + stage) * 4 + 1] = tsf(kTsBumpEnvLOffset);
        }
        // Every mode that samples its stage's texture: the projected ones,
        // the bump maps, the dependent reads and the dot-product lookups.
        constexpr uint32_t kSamples = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 6 | 1u << 7 | 1u << 9 | 1u << 11 | 1u << 12 | 1u << 13 | 1u << 14 | 1u << 15 | 1u << 16;
        if (!tex || !(kSamples >> mode & 1)) continue;
        const Device::CachedTexture* t = stage_texture(c, d, fn, tex, stage);
        cs.texture_dims[stage] = uint8_t(t->dims);
        cmd.textures[stage] = t->id;
        cmd.samplers[stage] = stage_sampler(c, fn, stage, *t, std::max(1u, ld(c, tex + 12) >> 16 & 0xF));
        if (t->linear) {  // the hardware addresses linear textures in texels
            fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 0] = 1.0f / float(t->width);
            fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 1] = 1.0f / float(t->height);
            fsu[(gfx::nv2a::kFsTexScale + stage) * 4 + 2] = 1.0f / float(t->depth);
        }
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
                if (const uint32_t tex = ld(c, dev + kDevTextures + 4 * stage))
                    formats += strf(" t%u format %#x size %08X data %08X;", stage, ld(c, tex + 12), ld(c, tex + 16), ld(c, tex + 4));
            unmodelled(fn, std::string(why) + formats);
        }
        const uint64_t key = cs.hash() ^ 2;
        auto& code = d.shaders[key];
        if (code.empty()) code = gfx::nv2a::combiners(cs), d.fs_setups[key] = cs;
        const auto it = d.fs_setups.find(key);
        Device::RecentFs& r = d.recent_fs[d.recent_fs_next];
        d.recent_fs_next = (d.recent_fs_next + 1) % uint32_t(d.recent_fs.size());
        r.setup = cs, r.key = key, r.code = &code;
        r.made_from = it != d.fs_setups.end() ? &it->second : nullptr;
        fs = &r;
    }
    const uint64_t fs_key = fs->key;
    const std::vector<uint32_t>& fs_code = *fs->code;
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

    // Vertex constants, with the viewport's and the renderer's own.
    thread_local std::vector<float> vsu;
    vsu.resize(gfx::nv2a::kVsUniformVec4s * 4);
    // The program's: D3D's shadow of the constant registers (written by
    // SetVertexShaderConstant, lifted, as it gives them to the GPU); the
    // renderer's own after them start at zero. Only the vec4s the program
    // reads are copied (the renderer compares and draws with no others, and
    // the 3 KB a draw were a fifth of issue_draw's time); the rest keep
    // whatever an earlier draw left. Tracing copies them all (it logs some).
    const uint8_t* shadow = c.mem + dev + kDevVsConstants;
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
        composite_constants(c, vsu.data());  // c0-c3, and the model view in c4-c7 (the program's own constants aren't used)
    }
    if (fixed_function) {
        texture_transform_constants(c, ff.fvf, &vsu[10 * 4]);
        if (ff.lit.on) lighting_constants(c, ff.lit, vsu.data());
    }
    if (prim == 1) {
        // The point size's constants (fixed_function_program): c8 the
        // attenuation (C, B, 0, A), c9 (viewport height × size, or the size,
        // minimum, maximum, 0); the screen uniform's w the size for programs
        // that don't write oPts.
        auto rf = [&](uint32_t i) { return std::bit_cast<float>(rsv[i]); };
        const float vh = float(ld(c, dev + kDevViewport + 12));
        const float scale = rsv[kRsPointScaleEnable] ? vh : 1.0f;
        const float c8[4] = {rf(kRsPointScaleC), rf(kRsPointScaleB), 0.0f, rf(kRsPointScaleA)};
        const float c9[4] = {scale * rf(kRsPointSize), rf(kRsPointSizeMin), std::min(rf(kRsPointSizeMax), 63.875f), 0.0f};
        if (fixed_function) std::copy_n(c8, 4, &vsu[8 * 4]), std::copy_n(c9, 4, &vsu[9 * 4]);
        vsu[gfx::nv2a::kVsScreen * 4 + 3] = rf(kRsPointSize);
    }
    const float zscale = std::bit_cast<float>(ld(c, dev + kDevZScale));
    vsu[gfx::nv2a::kVsScreen * 4 + 0] = 2.0f / float(target_w);
    vsu[gfx::nv2a::kVsScreen * 4 + 1] = 2.0f / float(target_h);
    vsu[gfx::nv2a::kVsScreen * 4 + 2] = zscale > 0 ? 1.0f / zscale : 1.0f;
    vsu[gfx::nv2a::kVsPixels * 4] = float(d.renderer->resolution_scale_y());
    vsu[gfx::nv2a::kVsPixels * 4 + 1] = 1.0f;  // the HUD's squeeze across, and the x it's about (flat_overlay)
    vsu[gfx::nv2a::kVsPixels * 4 + 2] = 0.0f;
    Squeeze inset;  // the race's map, whole (inset_squeeze)
    const bool in_inset = inset_squeeze(c, d, target_w, target_h, &inset);
    if (in_inset) vsu[gfx::nv2a::kVsPixels * 4 + 1] = inset.k, vsu[gfx::nv2a::kVsPixels * 4 + 2] = inset.about;

    // 2D or 3D, from the transform state (flat_layer). 2D is drawn with no
    // anisotropic filtering (the setting is for the 3D world's textures) and,
    // on a picture wider than 4:3, placed by the HUD setting below.
    const uint32_t drawn_into = ld(c, dev + kDevRenderTarget);
    const bool frame_buffer = std::ranges::find(d.frame_buffers, drawn_into) != d.frame_buffers.end();
    const bool flat = flat_layer(c, d, fn, passthrough, fixed_function, frame_buffer, vs_key, vsu.data());
    if (flat)
        for (gfx::SamplerDesc& s : cmd.samplers) s.anisotropy = 0;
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
    if (flat && hs && hs->hud != platform::Settings::Hud::Stretched && d.aspect > 4.0f / 3.0f + 1e-3f) {
        const float w = float(target_w);
        if (frame_buffer) flat_extent(c, fn, d, passthrough, vs_key, vsu.data(), v, first, &flat_x0, &flat_x1, &flat_y0, &flat_y1);
        if (frame_buffer && (ld(c, dev + kDevViewport) != 0 || ld(c, dev + kDevViewport + 8) != target_w)) d.race_now = true;
        if (frame_buffer && ld(c, dev + kDevViewport) == 0 && ld(c, dev + kDevViewport + 8) == target_w && flat_x1 - flat_x0 < 0.9f * w) {
            d.flat_now.push_back({flat_x0, flat_x1, flat_y0, flat_y1});
            const bool front_end = !d.race_now && !d.race_before;
            float lo = flat_x0, hi = flat_x1;
            const float gap = 0.03f * w, h = flat_y1 - flat_y0;
            for (bool grew = !front_end; grew;) {
                grew = false;
                for (const auto* list : {&d.flat_before, &d.flat_now})
                    for (const auto& r : *list) {
                        const float shared = std::min(r[3], flat_y1) - std::max(r[2], flat_y0);
                        if (shared <= 0.5f * std::min(h, r[3] - r[2]) || std::fabs(r[3] - r[2] - h) > 0.25f * std::max(h, r[3] - r[2]) ||
                            r[0] > hi + gap || r[1] < lo - gap)
                            continue;  // not on its line: another height, or apart
                        if (r[0] < lo || r[1] > hi) lo = std::min(lo, r[0]), hi = std::max(hi, r[1]), grew = true;
                    }
            }
            // In the race, a row of pieces across the whole frame is a
            // backdrop drawn in tiles: it stays across the whole picture. (In
            // the front end a sign's pieces line up with the overhead wire's.)
            if (hi - lo < 0.9f * w) {
                const float centre = (lo + hi) * 0.5f;
                const float about = front_end || hs->hud == platform::Settings::Hud::Middle ? w * 0.5f
                                    : centre < w / 3                                       ? 0.0f
                                    : centre > w * 2 / 3                                   ? w
                                                                                           : w * 0.5f;
                vsu[gfx::nv2a::kVsPixels * 4 + 1] = (4.0f / 3.0f) / d.aspect;
                vsu[gfx::nv2a::kVsPixels * 4 + 2] = about;
            }
        }
    }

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
    if (const int32_t zbias = int32_t(ld(c, rs_slot(kRsZBias)))) {
        cmd.depth_bias = -float(zbias);
        cmd.depth_slope = -float(zbias) * 0.25f;
    }
    // D3DRS_LINEWIDTH, as SetRenderState_LineWidth (0x15A430) gives the
    // GPU: the width times the supersampling scale, in eighths of a pixel
    // up to 63.875. The renderer draws at the guest's resolution, so the
    // width as set.
    if (prim >= 2 && prim <= 4) {
        cmd.line_width = std::clamp(std::bit_cast<float>(ld(c, rs_slot(kRsLineWidth))), 0.0f, 63.875f);
        if (cmd.line_width > 1 && !d.renderer->wide_lines()) notice_once(d, "lines wider than a pixel (this GPU draws only thin lines)");
    }
    cmd.cull = cull == 0x900 ? gfx::Cull::Clockwise : cull == 0x901 ? gfx::Cull::CounterClockwise : gfx::Cull::None;
    // The viewport's rectangle bounds what's drawn.
    cmd.scissor.x = int32_t(ld(c, dev + kDevViewport));
    cmd.scissor.y = int32_t(ld(c, dev + kDevViewport + 4));
    cmd.scissor.w = ld(c, dev + kDevViewport + 8);
    cmd.scissor.h = ld(c, dev + kDevViewport + 12);
    if (in_inset) {
        const int32_t x1 = inset.x(cmd.scissor.x, false), x2 = inset.x(cmd.scissor.x + int32_t(cmd.scissor.w), true);
        cmd.scissor.x = x1, cmd.scissor.w = uint32_t(x2 - x1);
    }

    cmd.primitive = convert_primitive(fn, prim, seq, indexed);
    cmd.vs_key = vs_key, cmd.fs_key = fs_key, cmd.vs_code = &vs_code, cmd.fs_code = &fs_code;
    cmd.vs_program = d.last_vs.program;
    cmd.fs_setup = fs->made_from;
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
    cmd.fs_uniforms = fsu.data();
    if (trace_draws(d)) {
        std::string t;
        for (uint32_t stage = 0; stage < 4; ++stage)
            if (const uint32_t tex = ld(c, dev + kDevTextures + 4 * stage); tex && cmd.textures[stage])
                t += strf(" t%u=%08X/%x", stage, ld(c, tex + 4), (ld(c, tex + 12) >> 8) & 0xFF);
        const uint32_t target = ld(c, dev + kDevRenderTarget), depth = ld(c, dev + kDevDepth);
        const std::string line =
            strf("draw %u %s rt=%08X zs=%08X %ux%u vp=%d,%d %ux%u prim=%u n=%u %s%s blend=%u %x/%x/%x z=%u/%u/%x st=%u zb=%u cw=%08X a=%u/%u "
                 "cull=%x modes=%x c0=%08X/%08X vs=%08X%s\n",
                 d.swaps, fn, ld(c, target + 4), depth ? ld(c, depth + 4) : 0u, target_w, target_h, cmd.scissor.x, cmd.scissor.y,
                 cmd.scissor.w, cmd.scissor.h, prim, v.count, passthrough ? "xyzrhw" : fixed_function ? "ff" : "prog", t.c_str(),
                 rsv[kRsAlphaBlendEnable], rsv[kRsSrcBlend], rsv[kRsDestBlend], rsv[kRsBlendOp], zenable, rsv[kRsZWriteEnable], rsv[kRsZFunc],
                 rsv[kRsStencilEnable], ld(c, rs_slot(kRsZBias)), cw, rsv[kRsAlphaTestEnable], rsv[kRsAlphaRef], cull, cs.texture_modes,
                 rsv[kRsPsRgbInputs], rsv[kRsPsRgbOutputs], ld(c, dev + kDevVertexShader),
                 flat ? strf(" flat=%.0f..%.0f", double(flat_x0), double(flat_x1)).c_str() : "");  // (the extent where it's placed)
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
        if (capturing ? noteworthy : (detail && trace_wanted(line))) {
            std::string x = strf("  stencil f=%u ref=%u mask=%x/%x ops=%u/%u/%u alpha f=%u ref=%u combiners=%u final=%08X/%08X modes=%x in=%x dot=%x\n",
                                 rsv[kRsStencilFunc], rsv[kRsStencilRef], rsv[kRsStencilMask], rsv[kRsStencilWriteMask], rsv[kRsStencilFail],
                                 rsv[kRsStencilZFail], rsv[kRsStencilPass], rsv[kRsAlphaFunc], rsv[kRsAlphaRef], cs.combiner_count, cs.final_abcd,
                                 cs.final_efgh, cs.texture_modes, cs.input_texture, cs.dot_mapping);
            {
                auto fl = [&](uint32_t a) { return double(std::bit_cast<float>(ld(c, a))); };
                const uint32_t m = device_storage() + kDevMaterial;
                x += strf("  lighting=%u colourvertex=%u sources=%u/%u/%u ambient=%08X material d=(%.3g %.3g %.3g) a=(%.3g %.3g %.3g) e=(%.3g %.3g %.3g)\n",
                          rsv[kRsLighting], rsv[kRsColorVertex], rsv[kRsDiffuseMaterialSource], rsv[kRsAmbientMaterialSource],
                          rsv[kRsEmissiveMaterialSource], rsv[kRsAmbient], fl(m), fl(m + 4), fl(m + 8), fl(m + 16), fl(m + 20), fl(m + 24),
                          fl(m + 48), fl(m + 52), fl(m + 56));
                {
                    std::vector<float> k(4 * 192, 0.0f);
                    if (fixed_function && rsv[kRsLighting]) lighting_constants(c, lighting_of(c, "trace", vertex_format(c, "trace")), k.data());
                    auto len = [&](int reg) { return std::sqrt(double(k[4 * reg]) * k[4 * reg] + double(k[4 * reg + 1]) * k[4 * reg + 1] + double(k[4 * reg + 2]) * k[4 * reg + 2]); };
                    x += strf("  normalize=%u normal matrix rows' lengths %.4g %.4g %.4g\n", rsv[kRsNormalizeNormals], len(kCNormal), len(kCNormal + 1), len(kCNormal + 2));
                }
                {
                    const uint32_t ttf = ld(c, g_d3d_addresses->texture_states + 4 * kTsTextureTransformFlags);
                    x += strf("  stage 0 texture transform %#x", ttf);
                    if (ttf)
                        for (int k = 0; k < 16; ++k)
                            x += strf(k % 4 ? " %.3g" : " | %.3g", fl(device_storage() + kDevTransforms + 64 * kTsTexture0 + 4 * uint32_t(k)));
                    x += strf(" fvf %#x\n", ld(c, device_storage() + kDevVertexShader + 4));
                }
                x += strf("  fog=%u table=%u range=%u start=%g end=%g density=%g colour=%08X\n", rsv[kRsFogEnable], rsv[kRsFogTableMode],
                          rsv[kRsRangeFogEnable], fl(g_d3d_addresses->render_states + 4 * kRsFogStart), fl(g_d3d_addresses->render_states + 4 * kRsFogEnd),
                          fl(g_d3d_addresses->render_states + 4 * kRsFogDensity), rsv[kRsFogColor]);
                x += "  projection";  // D3DTS_PROJECTION as the game set it (rows)
                for (uint32_t r = 0; r < 16; ++r) x += strf(r % 4 ? " %.4g" : " | %.4g", fl(device_storage() + kDevTransforms + 64 * kTsProjection + 4 * r));
                x += "\n";
                if (fixed_function) {  // the composite the program places vertices by (c0-c3, rows)
                    x += "  composite";
                    for (int r = 0; r < 16; ++r) x += strf(r % 4 ? " %.4g" : " | %.4g", double(vsu[size_t(r)]));
                    x += "\n";
                }
                uint32_t k = 0;
                for (uint32_t rec = ld(c, device_storage() + kDevEnabledLights); rec && k < 8; rec = ld(c, rec + 0x8C), ++k)
                        x += strf("  light %u type %u d=(%.3g %.3g %.3g) a=(%.3g %.3g %.3g) dir=(%.3g %.3g %.3g)\n", k, ld(c, rec), fl(rec + 4),
                                  fl(rec + 8), fl(rec + 12), fl(rec + 36), fl(rec + 40), fl(rec + 44), fl(rec + 0x40), fl(rec + 0x44), fl(rec + 0x48));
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
    d.renderer->draw(cmd);
}

std::vector<uint32_t>& identity_sequence(uint32_t n) {
    std::vector<uint32_t>& s = take_sequence(n);
    for (uint32_t i = 0; i < n; ++i) s[i] = i;
    return s;
}

// VOID D3DDevice_DrawVertices(D3DPRIMITIVETYPE, UINT StartVertex, UINT VertexCount)
void draw_vertices(rt::Context& c) {
    const char* fn = "D3DDevice_DrawVertices";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0), start = arg(c, 1), count = arg(c, 2);
    consume_dirty_state(c, 0);
    // (The sequence only for the primitives convert_primitive makes lists of.)
    const bool as_they_are = primitive == 1 || primitive == 2 || primitive == 4 || primitive == 5 || primitive == 6;
    std::vector<uint32_t>& seq = identity_sequence(as_they_are ? 0 : count);
    issue_draw(c, d, fn, primitive, vertex_arrays(c, fn, 0, start, count), seq, false, start);
    ret(c, c.eax, 12);
}

// VOID D3DDevice_DrawIndexedVertices(D3DPRIMITIVETYPE, UINT VertexCount, CONST WORD* pIndexData):
// relative to the base vertex index SetIndices left at +0x1C.
void draw_indexed_vertices(rt::Context& c) {
    const char* fn = "D3DDevice_DrawIndexedVertices";
    Device& d = device(fn);
    const uint32_t primitive = arg(c, 0), count = arg(c, 1), index_data = arg(c, 2);
    const uint32_t base = ld(c, device_storage() + kDevIndexBase);
    consume_dirty_state(c, base);
    // The whole list checked once, then read in place for its bounds (a
    // plain loop the compiler vectorises: 16-bit lanes, eight to a 128-bit
    // register, on AArch64 and with GCC and Clang on x86-64).
    rt::check(mem(c), index_data, uint64_t(count) * 2, 0);
    const uint8_t* src = mem(c).base + index_data;
    uint16_t lo16 = 0xFFFF, hi16 = 0;
    for (uint32_t k = 0; k < count; ++k) {
        uint16_t i;
        std::memcpy(&i, src + 2 * k, 2);
        lo16 = std::min(lo16, i);
        hi16 = std::max(hi16, i);
    }
    uint32_t lo = lo16, hi = hi16;
    if (!count) lo = hi = 0;
    // The vertices from the lowest index on. Points, lines, line strips,
    // triangle lists and strips take the game's indices as they are, the
    // lowest taken off by the draw's base vertex; the rest are made lists
    // (convert_primitive) from the indices less the lowest.
    const bool as_they_are = primitive == 1 || primitive == 2 || primitive == 4 || primitive == 5 || primitive == 6;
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
// The native D3D functions, by name. Everything else of D3D the game
// reaches is lifted (game.hpp) or stops the runtime when called: the
// visibility tests (Begin/EndVisibilityTest, GetVisibilityTestResult) and
// DrawRectPatch, which the renderer doesn't model.
constexpr D3dFn kD3d[] = {
    {"Direct3D_CreateDevice", 24, create_device},
    {"D3DDevice_Reset", 4, reset},
    {"D3DDevice_Release", 0, device_release},
    {"D3DDevice_SetGammaRamp", 8, set_gamma_ramp},
    {"D3DDevice_Clear", 24, clear},
    {"D3DDevice_DrawVertices", 12, draw_vertices},
    {"D3DDevice_DrawIndexedVertices", 12, draw_indexed_vertices},
    {"D3DDevice_CopyRects", 20, copy_rects},
    {"D3DDevice_Swap", 4, swap},
    {"D3DDevice_SetTile", 8, set_tile},
    {"D3DDevice_MakeSpace", 0, make_space},
    {"CDevice_KickOff", 0, kick_off},
    {"D3D_KickOffAndWaitForIdle", 0, kick_off_and_wait},
    {"D3DDevice_BlockUntilIdle", 0, block_until_idle},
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
    if (platform::Input* input = config_storage().input) input->stop_rumble();
    shutdown_dsound();  // the mixer joined and a --dump-audio file finished, before the sound device goes
    shutdown_d3d();     // before the window and the controllers
}

void register_dark_summit_d3d(const D3dConfig& config) {
    g_d3d_addresses = &kDarkSummitD3d;
    config_storage() = config;
    register_hle(dark_summit::kD3dCreateDevice, "Direct3D_CreateDevice", create_device);
    register_hle(dark_summit::kD3dClear, "D3DDevice_Clear", clear);
    register_hle(dark_summit::kD3dSetTile, "D3DDevice_SetTile", set_tile);
    register_hle(dark_summit::kD3dMakeSpace, "D3DDevice_MakeSpace", make_space);
    register_hle(dark_summit::kD3dMakeRequestedSpace, "D3D push-buffer reservation", make_requested_space);
    register_hle(dark_summit::kD3dKickOff, "CDevice_KickOff", kick_off);
    register_hle(dark_summit::kD3dKickOffAndWait, "D3D_KickOffAndWaitForIdle", kick_off_and_wait);
    register_hle(dark_summit::kD3dBlockUntilIdle, "D3DDevice_BlockUntilIdle", block_until_idle);
    register_hle(dark_summit::kD3dIsBusy, "D3DDevice_IsBusy", is_busy);
    register_hle(dark_summit::kD3dBlockOnTime, "D3D_BlockOnTime", block_on_time);
    register_hle(dark_summit::kD3dVertexBufferLock, "D3DVertexBuffer_Lock", vertex_buffer_lock);
    register_hle(dark_summit::kD3dSwap, "D3DDevice_Swap", swap);
    register_hle(dark_summit::kD3dSetFlickerFilter, "D3DDevice_SetFlickerFilter", tv_encoder_filter);
    register_hle(dark_summit::kD3dSetSoftDisplayFilter, "D3DDevice_SetSoftDisplayFilter", tv_encoder_filter);
    register_hle(dark_summit::kD3dBlockOnResource, "D3D_BlockOnResource", block_on_resource);
    register_hle(dark_summit::kD3dDrawVertices, "D3DDevice_DrawVertices", draw_vertices);
    register_hle(dark_summit::kD3dDrawIndexed, "D3DDevice_DrawIndexedVertices", draw_indexed_vertices);
}

void register_d3d(const D3dConfig& config) {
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
        if (!d.cpu_frames.empty() && now - d.cpu_frames_checked >= std::chrono::milliseconds(16)) {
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
            std::fprintf(stderr, "qilin: D3D replacement %s: this build has no such function\n", name);
            std::abort();
        }
        const int pops = xdk_ret_bytes(name);
        if (pops >= 0 && uint32_t(pops) != arg_bytes) {
            std::fprintf(stderr, "qilin: D3D replacement %s pops %u argument bytes, this build's function %d\n", name, arg_bytes, pops);
            std::abort();
        }
        register_hle(s->address, name, fn);
    };
    for (const D3dFn& f : kD3d) place(f.name, f.arg_bytes, f.fn);
    for (const D3dAt& f : kD3dAt) register_hle(f.address, f.name, f.fn);
}

}  // namespace qilin::host

