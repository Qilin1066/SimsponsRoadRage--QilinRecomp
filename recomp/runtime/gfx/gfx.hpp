// The renderer: Vulkan 1.3, and only Vulkan (docs/graphics.md).
//
// The D3D replacements (recomp/runtime/host/d3d) draw through this interface
// and nothing else in the runtime touches Vulkan. Frames are rendered into
// the renderer's own images, the D3D back buffers, so a frame can be read
// back, saved or scaled whether or not there's a window; presenting to a
// window copies the finished frame to it.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace qilin::gfx {

namespace vsh { struct Program; }
namespace nv2a { struct CombinerSetup; }

struct Config {
    uint32_t width = 640, height = 480;  // the frame buffers' size in pixels
    uint32_t back_buffers = 1;           // D3DPRESENT_PARAMETERS.BackBufferCount; with the front buffer, one more image
    // The render resolution: every frame buffer and render target drawn at
    // these multiples of its size across and down (1-8), the game seeing
    // its own sizes (set_resolution_scale changes them).
    uint32_t scale_x = 1, scale_y = 1;
    bool packed_2x_back_buffer = false;  // two horizontal samples per pixel, resolved into the display buffers
    bool quincunx_resolve = false;
    bool depth_stencil = true;           // a 24-bit depth, 8-bit stencil buffer
    int gpu = -1;                        // index among the Vulkan devices; -1 picks the best one
    std::string card;                    // with gpu -1: the one of this name (card_choice.hpp), where it can draw; empty: the best one
    // For a renderer made in a lost one's place (Renderer::renew): the device
    // of this name or none, and none that draws on the processor (but the one
    // there was, `card_before`, if it did).
    std::string only_card;
    std::string card_before;
    bool no_software = false;
    bool validation = false;             // Vulkan validation layers, if installed (also QILIN_VK_VALIDATION=1)
    // Where compiled pipelines are kept between runs (Vulkan's pipeline
    // cache, saved as the driver gives it); empty for none.
    std::string pipeline_cache;
    // Called on the thread that writes it (megabytes, hashed first), to have
    // it run behind the others; null: as any other.
    void (*background_thread)() = nullptr;
    // The texture descriptor sets: kept for up to half this many combinations
    // of textures and samplers, made in pools of an eighth of it (16 to
    // 1024); small for the tests, so the map is emptied and its sets reused.
    uint32_t descriptor_sets = 8192;
    // The vertex attributes whose planes are made ahead, on a thread of their
    // own (attribute n for bit n): those the game is known to draw with. The
    // others are made at the first draw that has them, tens of milliseconds
    // each in the middle of its frame.
    uint32_t vertex_planes = 0;

    // A window to show frames in; without one (create empty) frames are
    // only kept, to read back. The renderer stays free of any windowing
    // library: the window's side gives these.
    struct Surface {
        std::vector<const char*> instance_extensions;  // what the surface needs
        void* loader = nullptr;                        // PFN_vkGetInstanceProcAddr to load Vulkan through, or null
        std::function<uint64_t(void* instance, std::string* error)> create;  // a VkSurfaceKHR, 0 on failure
        std::function<void(uint32_t* width, uint32_t* height)> size;        // the drawable size in pixels now
    } surface;
};

// How the window shows the frame (the settings' [display] section).
struct Picture {
    // Whole multiples of the frame (the sharpest), the largest that keeps
    // its shape, or the whole window.
    enum class Scaling : uint8_t { Integer, Fit, Stretch } scaling = Scaling::Fit;
    bool smooth = false;     // bilinear; off: sharp (whole texels as solid blocks, only the edges between them blended)
    enum class Look : uint8_t { Plain, Crt } look = Look::Plain;
    float scanlines = 0.6f;  // CRT: how dark the gaps between raster lines are, 0..1
    float mask = 0.3f;       // CRT: the phosphor stripes' strength, 0..1
    bool vsync = true;       // at the display's refresh, no tearing; off: the lowest latency
    bool low_latency = true; // with vsync, the fewest swapchain images: at most one frame queued
    // The shape the frame is shown at, width over height: 4:3, or 16:9 for a
    // game drawing for a widescreen TV (squeezed into the same frame).
    float aspect = 4.0f / 3.0f;
    // AMD FidelityFX Super Resolution 1 where the frame is shown larger than
    // it's drawn (not at whole multiples): edge-aware upscaling, then
    // sharpening by `sharpness`, 0 (least) to 1 (most).
    bool fsr = false;
    float sharpness = 0.8f;
    bool smaa = false;  // SMAA 1x anti-aliasing on the frame first
    // AMD FidelityFX Super Resolution 3's temporal upscaler on the 3D scene
    // (docs/graphics.md, "FSR 3"): its draws jittered, and drawn at the
    // render resolution over fsr3_ratio (1: native anti-aliasing, 1.5, 1.7,
    // 2), then made whole by FSR 3 before the HUD (Renderer::end_scene),
    // sharpened by `sharpness`.
    bool fsr3 = false;
    float fsr3_ratio = 1.0f;
    // With fsr3, FSR 3's frame generation: a frame made halfway between each
    // two of the game's and shown between them (twice the frames shown; with
    // vsync, each one refresh).
    bool fsr3_fg = false;
    // The picture's colours on their way to the window, after the game's
    // gamma ramp; 1 leaves each as the game has it. Contrast is about the
    // middle grey; gamma above 1 lightens the dark parts; saturation 0 is
    // black and white.
    float brightness = 1.0f, contrast = 1.0f, gamma = 1.0f, saturation = 1.0f;
    // Colours that a kind of colour blindness confuses, moved apart: what of
    // the picture that eye can't see goes into the colours it can.
    enum class ColourAid : uint8_t { Off, Protanopia, Deuteranopia, Tritanopia } colour_aid = ColourAid::Off;
    bool operator==(const Picture&) const = default;
};

// What a UI drawn over the window (the settings menu) needs to draw with
// Vulkan, as plain handles so this header stays free of Vulkan's.
struct Overlay {
    void* instance = nullptr;         // VkInstance
    void* physical_device = nullptr;  // VkPhysicalDevice
    void* device = nullptr;           // VkDevice
    uint32_t queue_family = 0;
    void* queue = nullptr;            // VkQueue
    uint32_t format = 0;              // the window images' VkFormat
    uint32_t min_images = 2, images = 2;
    void* pipeline_cache = nullptr;   // VkPipelineCache: what is drawn over the window keeps its shaders with the game's
};

struct Rect {
    int32_t x = 0, y = 0;
    uint32_t w = 0, h = 0;
};

enum ClearFlags : uint32_t { kClearColor = 1, kClearDepth = 2, kClearStencil = 4 };

struct TextureData;

// ---- Drawing. The enums are in Vulkan's order.
enum class Primitive : uint8_t { Points, Lines, LineStrip, Triangles, TriangleStrip };
enum class Compare : uint8_t { Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always };
enum class BlendFactor : uint8_t {
    Zero, One, SrcColor, OneMinusSrcColor, DstColor, OneMinusDstColor, SrcAlpha, OneMinusSrcAlpha, DstAlpha,
    OneMinusDstAlpha, ConstantColor, OneMinusConstantColor, ConstantAlpha, OneMinusConstantAlpha, SrcAlphaSaturate
};
enum class BlendOp : uint8_t { Add, Subtract, ReverseSubtract, Min, Max };
enum class StencilOp : uint8_t { Keep, Zero, Replace, IncrementClamp, DecrementClamp, Invert, IncrementWrap, DecrementWrap };
enum class Cull : uint8_t { None, Clockwise, CounterClockwise };  // which screen-space winding is culled
enum class Filter : uint8_t { Nearest, Linear };
enum class Address : uint8_t { Wrap, Mirror, Clamp, Border };

struct SamplerDesc {
    Filter mag = Filter::Linear, min = Filter::Linear, mip = Filter::Nearest;
    bool mipmaps = false;
    Address u = Address::Wrap, v = Address::Wrap, w = Address::Wrap;
    uint32_t border = 0;  // A8R8G8B8
    float lod_bias = 0;
    uint32_t min_level = 0, max_level = 0, anisotropy = 1;  // min_level: D3DTSS_MAXMIPLEVEL, the most detailed level sampled
    bool operator==(const SamplerDesc&) const = default;
};

// One draw: shaders (SPIR-V, made once per key; code is read only the
// first time a key is seen), fixed-function state, and its data: up to 16
// vertex attributes as vec4 floats, optional 32-bit indices, the shader
// uniforms (nv2a::kVsUniformVec4s and kFsUniformVec4s vec4s), textures.
struct DrawCmd {
    uint64_t vs_key = 0, fs_key = 0;
    const std::vector<uint32_t>* vs_code = nullptr;
    const std::vector<uint32_t>* fs_code = nullptr;
    // What the two were made from (the vertex program, for the inputs
    // below, and the combiners), if known: the renderer keeps them with each
    // pipeline it makes, and makes those again early in the next run.
    const vsh::Program* vs_program = nullptr;
    const nv2a::CombinerSetup* fs_setup = nullptr;
    uint32_t inputs = 0;  // attribute n present: bit n
    Primitive primitive = Primitive::Triangles;

    bool blend = false;
    BlendFactor src_color = BlendFactor::One, dst_color = BlendFactor::Zero, src_alpha = BlendFactor::One, dst_alpha = BlendFactor::Zero;
    BlendOp color_op = BlendOp::Add, alpha_op = BlendOp::Add;
    uint8_t write_mask = 0xF;  // R G B A: bits 0-3
    float blend_constant[4] = {};
    // Polygon offset, as glPolygonOffset has it: the depth moves by
    // depth_slope times the polygon's depth slope plus depth_bias times the
    // depth buffer's smallest step (both 0: none).
    float depth_bias = 0, depth_slope = 0;
    // Lines' width in pixels of the target (1 where the device draws only
    // thin lines: wide_lines()).
    float line_width = 1;

    bool depth_test = false, depth_write = false;
    Compare depth_compare = Compare::LessEqual;
    bool stencil_test = false;
    Compare stencil_compare = Compare::Always;
    StencilOp stencil_fail = StencilOp::Keep, stencil_depth_fail = StencilOp::Keep, stencil_pass = StencilOp::Keep;
    uint8_t stencil_ref = 0, stencil_read_mask = 0xFF, stencil_write_mask = 0xFF;
    Cull cull = Cull::None;
    Rect scissor;

    uint32_t vertex_count = 0;
    const float* attributes[16] = {};
    // An attribute already in the vertex arena (arena_alloc), its first
    // vertex at this vertex index, instead of `attributes`: kNoArena for none.
    static constexpr uint32_t kNoArena = ~0u;
    // Attributes the same for every vertex (bit n: attributes[n] is one
    // vec4, not one per vertex): read once per draw, not copied per vertex.
    uint32_t constant_inputs = 0;
    uint32_t arena[16] = {kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena,
                          kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena, kNoArena};
    const uint32_t* indices = nullptr;
    uint32_t index_count = 0;
    // Or 16-bit indices as they are in guest memory (no alignment assumed),
    // index_count of them, each naming vertex index + base_vertex.
    const void* indices_u16 = nullptr;
    int32_t base_vertex = 0;
    const float* vs_uniforms = nullptr;
    // FSR 3's scene: a thing that moves on its own, its vertex uniforms at
    // the same draw last frame (Renderer::end_scene; its motion is drawn).
    const float* vs_uniforms_before = nullptr;
    const float* fs_uniforms = nullptr;
    // What the two uniform blocks hold, named by whoever fills them: draws
    // with one number have the same bytes in all the vec4s their programs
    // read, and nobody compares them to find that out. 0: not known, compared.
    uint64_t vs_uniforms_id = 0, fs_uniforms_id = 0;
    static constexpr uint32_t kBackBufferTexture = 0xFFFFFFFFu;  // unpacked back buffer, for draws into a different color target
    uint32_t textures[4] = {};  // texture ID or kBackBufferTexture; 0 none
    SamplerDesc samplers[4];
};

struct Image {  // 8-bit RGBA, rows top to bottom
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

class Renderer {
public:
    // Creates the renderer on a Vulkan 1.3 device, or returns null with the
    // reason in *error: no Vulkan library, no device, or a missing feature.
    static std::unique_ptr<Renderer> create(const Config& config, std::string* error);
    virtual ~Renderer() = default;

    virtual const std::string& device_name() const = 0;  // "NVIDIA GeForce …", "llvmpipe (LLVM …)"
    // The graphics cards that can draw the game, by the names Config::card takes (none for one that draws on the processor).
    virtual const std::vector<std::string>& cards() const = 0;
    // Why the card asked for (Config::card) isn't the one that draws; empty where it is, or none was.
    virtual const std::string& card_refused() const = 0;
    virtual const Config& config() const = 0;

    // Clears the back buffer and/or the depth and stencil buffers: all of
    // them (count 0) or the given rectangles. rgba is 0..1 per channel.
    virtual void clear(const Rect* rects, uint32_t count, uint32_t flags, const float rgba[4], float depth,
                       uint32_t stencil) = 0;

    // Copies the completed back buffer into the distinct front buffer.
    virtual void copy_back_to_front() = 0;
    // Flip to the back buffer or present the existing front buffer. With
    // `shown` false the window keeps the picture it has (a loading screen
    // drawn faster than the display shows it).
    virtual void present(bool flip = true, bool shown = true) = 0;
    // Shows the front buffer again, with the overlay (a paused game's
    // frame under the menu); no flip.
    virtual void present_again() = 0;
    // The app going to the background (iPadOS: no GPU work is allowed
    // there), parked true: what's drawn so far submitted, and the GPU's work
    // finished; and back, parked false: the window's swapchain made again at
    // the next present. Nothing is drawn or presented in between.
    virtual void park(bool parked) { (void)parked; }
    // Takes the window's next image now, for the next present: with vsync
    // that waits until the display has a free one (its refresh), so the game
    // reads its input for the next frame just after it. False where there's
    // no window or nothing was waited for.
    virtual bool acquire_early() = 0;
    virtual uint64_t frames_presented() const = 0;
    // How the window shows frames, from the next one shown.
    virtual void set_picture(const Picture& p) = 0;
    virtual const Picture& picture() const = 0;
    // Anisotropic filtering for the game's textures: 1 (the console's: none)
    // to max_anisotropy().
    virtual void set_anisotropy(uint32_t level) = 0;
    virtual uint32_t max_anisotropy() const = 0;
    // The window's Vulkan objects for a UI drawn over it; false without a
    // window (or before the first frame shown).
    virtual bool overlay(Overlay& out) const = 0;
    // The window's image format now (a VkFormat; 0 before the first): it can
    // change with the screen. Any thread; exact inside set_overlay's callback.
    virtual uint32_t window_format() const { return 0; }
    // Called with the command buffer (a VkCommandBuffer) inside the pass that
    // draws the frame into the window, after the frame; empty for none.
    virtual void set_overlay(std::function<void(void* command_buffer)> draw) = 0;

    // The frame buffers are numbered 0 … back_buffers; these say which is which now.
    virtual uint32_t back_index() const = 0;
    virtual uint32_t front_index() const = 0;
    // Rotate between the two resolved display buffers while a packed back buffer stays fixed.
    virtual void rotate_packed_display() = 0;
    enum class FrameBufferStatus { Ready, Unsupported, OutOfMemory };
    virtual bool supports_frame_buffers(uint32_t width, uint32_t height, uint32_t back_buffers, bool packed_2x) const = 0;
    // Rebuilds the implicit targets while retaining textures, offscreen
    // surfaces, shaders and the device. Failure preserves the current targets.
    virtual FrameBufferStatus reconfigure_frame_buffers(uint32_t width, uint32_t height, uint32_t back_buffers,
                                                        bool depth_stencil, bool packed_2x, bool quincunx) = 0;
    // Submits what's recorded without draining the submissions in flight.
    virtual void flush() = 0;
    // Submits what's recorded and waits for all of this renderer's work.
    virtual void finish() = 0;
    // The guest's BlockUntilIdle (Road Rage's after every Swap): finish,
    // where the renderer runs on the caller's thread. Through make_threaded
    // the game's thread doesn't wait: what's recorded is handed on, and the
    // render thread, when it gets there, waits for the GPU to finish all but
    // the newest submission (flush_one_behind). Nothing the guest can see
    // depends on the wait (whatever reads the renderer's results waits for
    // the render thread itself), and a wait every frame would leave the
    // render thread nothing to do alongside the game; the render thread's
    // wait keeps the GPU's queue to one frame when it's the slower, so the
    // picture isn't the three frames behind its slots would allow.
    virtual void block_until_idle() { finish(); }
    // Submits what's recorded, then waits for every submission but the newest.
    virtual void flush_one_behind() { finish(); }
    // Reports whether an already submitted batch still runs on the GPU.
    virtual bool busy() const = 0;

    enum class VisibilityStatus { Missing, Pending, Ready };
    // Counts samples that pass the raster tests between Begin and End.
    // A test can span render passes and submissions. Results stay readable
    // by index until the next test ends with that index.
    virtual bool begin_visibility_test() = 0;
    virtual bool end_visibility_test(uint32_t index) = 0;
    virtual VisibilityStatus visibility_test_result(uint32_t index, uint64_t& samples) = 0;
    // Whether the device counts samples precisely, which begin_visibility_test needs.
    virtual bool counts_visibility() const = 0;

    // Reads a frame buffer back: the front buffer (the last frame presented)
    // or the back buffer as drawn so far.
    virtual Image read_front_buffer() = 0;
    virtual Image read_back_buffer() = 0;
    // The front buffer as rendered, at the render resolution (read_front_buffer gives it at the game's size).
    virtual Image read_front_buffer_full() { return read_front_buffer(); }
    // The front buffer as it would be shown at width × height pixels, with
    // the picture's SMAA and FSR (no window needed): the frame dumps' check
    // of them (QILIN_DUMP_SHOWN).
    virtual Image read_shown(uint32_t width, uint32_t height) = 0;
    // The front buffer as the present pass shows it in a window of width ×
    // height, without one: read_shown's SMAA and FSR, then the scaling, the
    // CRT look and the gamma ramp, with the bars around it. `with_overlay`:
    // what set_overlay draws over it too (laid out for the window's size).
    virtual Image read_presented(uint32_t width, uint32_t height, bool with_overlay = false) {
        (void)with_overlay;
        return read_shown(width, height);
    }
    // Frame buffer `index` (0 … back_buffers, as back_index and front_index
    // number them), read back or written from the CPU: on the Xbox they're
    // memory the title can lock and write. show_front shows the front
    // buffer again after such a write.
    virtual Image read_frame_buffer(uint32_t index) = 0;
    virtual void write_frame_buffer(uint32_t index, const Image& image) = 0;
    // Part of one written: `image` (in the game's pixels, as
    // write_frame_buffer's) at x, y of the game's pixels, each pixel the
    // render scale's block; the rest of the frame stays as it was drawn, at
    // the render resolution. Nothing for a rectangle not inside the frame.
    virtual void write_frame_buffer_rect(uint32_t index, uint32_t x, uint32_t y, const Image& image) = 0;
    // Raw back-buffer transfer, in guest sample coordinates. The host's
    // resolution scale is removed on read and applied on write.
    virtual Image read_back_buffer_samples() = 0;
    virtual void write_back_buffer_samples(uint32_t x, uint32_t y, const Image& image) = 0;
    virtual void show_front() = 0;
    // The display's gamma ramp (D3D's SetGammaRamp): red, green and blue
    // tables every frame shown goes through on its way to the window.
    virtual void set_gamma_ramp(const uint8_t ramp[3][256]) = 0;

    // Textures: made from decoded texels (texture.hpp), named by a non-zero id.
    virtual uint32_t create_texture(const TextureData& data) = 0;
    // Whether create_texture takes BC1-3 blocks (TextureData::blocks): the
    // GPU samples them (desktop GPUs, Apple's); else they're decoded first.
    virtual bool takes_blocks() const = 0;
    // Whether lines wider than a pixel are drawn (Vulkan's wideLines).
    virtual bool wide_lines() const = 0;
    // New texels for a texture made by create_texture, of the same shape,
    // into its image (draws recorded before see the old ones); false, and
    // nothing done, for another shape. Through make_threaded always true:
    // one of another shape is made again under the same id (what the caller
    // does with a refusal: destroy it, make a new one).
    virtual bool update_texture(uint32_t id, const TextureData& data) = 0;
    virtual void destroy_texture(uint32_t id) = 0;

    // The vertex arena: GPU-visible memory for vertex data that stays the
    // same from frame to frame, written once by the CPU and drawn from as
    // often as wanted (DrawCmd::arena), instead of copied in with every
    // draw. It is counted in vertices: each attribute has a plane of its
    // own, a vec4 of floats for every vertex index, so the draws of
    // different runs differ only in their first vertex (docs/graphics.md,
    // "Vertex planes"). arena_alloc gives `vertices` indices in a row, from
    // *first, or false when there's no room; arena_attribute is where
    // attribute n (0-15) of vertex `first` is written, the run's others
    // after it; arena_free gives them back once the GPU is done with what
    // was submitted so far. Vertices just allocated aren't in use by the GPU.
    virtual bool arena_alloc(uint32_t vertices, uint32_t* first) = 0;
    virtual float* arena_attribute(uint32_t attribute, uint32_t first) = 0;
    virtual void arena_free(uint32_t first, uint32_t vertices) = 0;

    // Draws into the back buffer.
    virtual void draw(const DrawCmd& cmd) = 0;
    virtual std::vector<uint32_t> vertex_shader(const vsh::Program& program, uint32_t inputs) = 0;
    virtual std::vector<uint32_t> fragment_shader(const nv2a::CombinerSetup& setup) = 0;

    // Rendering into textures: a texture (an id like create_texture's, which
    // draws can sample and destroy_texture frees) that draws and clears go to
    // while it's the render target. 0 is the back buffer. `depth` selects
    // the attachment for either a back buffer or texture target: 0 none, kDeviceDepth
    // the depth buffer, or a depth target (create_depth_target), any of them
    // at least the target's size. A draw can't sample the texture it draws into.
    static constexpr uint32_t kDeviceDepth = 0xFFFFFFFFu;
    virtual uint32_t create_render_target(uint32_t width, uint32_t height) = 0;
    // A depth and stencil buffer of the depth buffer's format, cleared to zero;
    // destroy_texture frees it.
    virtual uint32_t create_depth_target(uint32_t width, uint32_t height) = 0;
    virtual void set_render_target(uint32_t id, uint32_t depth) = 0;
    // A depth target's depth and stencil written into a render target (of
    // the same size or smaller) as the console's memory holds a D24S8
    // surface, each texel one 32-bit word: alpha, red and green the depth's
    // bytes from the top (the range 0 to 1 as 0 to 0xFFFFFF), blue the
    // stencil. For a draw that reads a depth surface as a colour texture.
    // False where the device can't sample its depth format.
    virtual bool pack_depth(uint32_t depth_target, uint32_t render_target) = 0;
    // Whether pack_depth can work here at all (the device samples its depth format).
    virtual bool packs_depth() const = 0;
    // Inverse of pack_depth for a color surface that aliases a D24S8
    // attachment. Both targets have the same dimensions.
    virtual bool unpack_depth(uint32_t render_target, uint32_t depth_target) = 0;
    // A render target's pixels read back, or written from the CPU (an image
    // of its size): its texels as the guest's memory has them.
    virtual Image read_render_target(uint32_t id) = 0;
    virtual void write_render_target(uint32_t id, const Image& image) = 0;
    // Rectangles of a frame buffer (by index, as back_index and front_index
    // number them) copied into a render target, unscaled, on the GPU: after
    // what was drawn into the frame buffer, before what's drawn after. Each
    // rectangle must lie inside both. Source sample factors select the
    // packed back buffer when available, or expand resolved pixels otherwise.
    struct CopyRegion {
        uint32_t sx = 0, sy = 0, width = 0, height = 0, dx = 0, dy = 0;
    };
    virtual bool copy_between_frame_buffers(uint32_t source, uint32_t destination, std::span<const CopyRegion> regions) = 0;
    virtual void copy_frame_to_target(uint32_t frame_index, uint32_t target_id, std::span<const CopyRegion> regions,
                                      uint32_t samples_x = 1, uint32_t samples_y = 1) = 0;

    // What the draws have bound so far, for measuring (QILIN_DRAW_STATS=1
    // prints them): the draws recorded, the pipeline and descriptor-set
    // binds among them, the vertex-buffer bind calls and the draws that made
    // any, the most arena vertices in use at once and the attributes' planes
    // made.
    struct Counts {
        uint64_t draws = 0, pipeline_binds = 0, set_binds = 0, vertex_binds = 0, vertex_bind_draws = 0;
        uint32_t arena_peak = 0, planes = 0;
        uint32_t own_in_arena = 0, room_submissions = 0;
        uint64_t arena_copies = 0;  // runs of an attribute copied into the GPU's own memory (none where the arena is there itself)
        uint32_t picture_images = 0;  // held for the picture's options: FSR 1's, SMAA's, FSR 3's own and its frame generation's
        // Passes that left the depth buffer out of memory, and those drawn again because it was read after all.
        uint64_t depth_left = 0, depth_restored = 0;
    };
    virtual Counts counts() const = 0;
    // Validation messages of error severity so far (0 without the layers).
    virtual uint32_t validation_errors() const = 0;
    // What the renderer spent since the last call on work a frame can't
    // count on: pipelines made for draws (the GPU's compiler) and textures
    // made or written. For the long-frame log.
    struct Costs {
        uint32_t pipelines = 0, textures = 0;
        double pipeline_ms = 0, texture_ms = 0;
        double card_wait_ms = 0;  // waited for the GPU to finish a frame, or the display to give an image back
    };
    virtual Costs take_costs() = 0;
    // The render resolution (Config's scale_x, scale_y): every frame buffer
    // and render target made again at the new size, their pictures scaled
    // into it (depth starts cleared). Clears, scissors, copies, line widths
    // and points are in the game's pixels and scaled here; reading a target
    // back gives it at the game's size (each pixel the average of the ones it
    // became), and writing one scales it up.
    virtual void set_resolution_scale(uint32_t x, uint32_t y) = 0;
    virtual uint32_t resolution_scale_x() const = 0;
    virtual uint32_t resolution_scale_y() const = 0;
    // What was asked for and the graphics card couldn't give: the settings
    // menu says so beside each, or it would name what isn't running. The
    // options stay off until the renderer is made again.
    struct Refusals {
        enum class Why : uint8_t { No, Memory, Device };  // running (or never tried), no memory for it, not to be had on this device
        Why smaa = Why::No, fsr = Why::No, fsr3 = Why::No, fsr3_fg = Why::No;
        uint32_t scale_x = 0, scale_y = 0;  // the render resolution asked for where less is in use (0: what was asked for is)
        Why scale = Why::No;                // Device: larger than its images can be
        bool operator==(const Refusals&) const = default;
    };
    virtual Refusals refusals() const = 0;

    // Returns once every overlay callback of the frames presented so far has
    // run: what it draws from (the menu's draw data) can change after that.
    // At once where presenting happens in the call itself.
    virtual void finish_overlay() {}

    // FSR 3 (Picture::fsr3): the game's side says where the frame's 3D scene
    // ends (before the HUD's first draw, or at the present), with what it
    // knows of the camera. With FSR 3 on, a frame after one that ended a
    // scene draws its scene into the back buffer jittered (and smaller,
    // upscaling); here FSR 3 makes the whole frame from it, and what's drawn
    // after is drawn as it is. Nothing otherwise.
    struct SceneEnd {
        // The camera's reprojection, row major: a point of the scene in this
        // frame's screen, (x, y in the game's pixels, the depth 0 to 1, 1),
        // to where it was in the last frame's, homogeneous. None: no motion.
        bool camera = false;
        double reproject[16] = {};
        bool cut = false;  // the camera cut away: no history
        // The camera's vertical field of view (radians) and planes.
        float fov_y = 1.0f, near_plane = 0.1f, far_plane = 1000.0f;
        float elapsed_ms = 0.0f;  // Zero lets the renderer measure the scene interval.
    };
    virtual void end_scene(const SceneEnd& s) { (void)s; }

    // The graphics device was lost (docs/graphics.md, "A lost device"): from
    // then on nothing is drawn, what is read back is black and arena_alloc
    // has no room, until renew has made another renderer. Only through
    // make_threaded; without it a loss ends the run.
    virtual bool lost() const { return false; }
    // What the run would have ended with.
    virtual std::string lost_why() const { return {}; }
    // Whether it is only the window that went, to a screen another card shows
    // (that card may be there at once, and no driver has failed).
    virtual bool lost_elsewhere() const { return false; }
    // One try at it, on the card there was or on `any_card`: false, with the
    // reason, where it isn't there (yet). The ids of targets stay, black
    // (depth 0); those of textures and what lay in the arena have to be given
    // back before. The settings, the front and back buffers' numbers and the
    // count of frames stay too; the overlay has to be set again.
    virtual bool renew(bool any_card, std::string* error) {
        (void)any_card, (void)error;
        return false;
    }
};

// The renderer's work on a thread of its own (threaded_renderer.cpp): the
// same interface, its calls queued for that thread in order, those that
// answer with what the renderer holds waiting for the queue to empty.
// The caller's thread runs at most a frame ahead of it.
std::unique_ptr<Renderer> make_threaded(std::unique_ptr<Renderer> inner);
// The vertex uniforms' vec4s a program reads, a bit each (all of them for
// none, or one that addresses them relatively), the renderer's own two
// (nv2a::kVsScreen, kVsPixels) always: only these need be copied.
std::array<uint64_t, 4> vs_uniforms_read(const vsh::Program* program);
// The newest render thread's native handle (a HANDLE on Windows), or null:
// for QILIN_PROFILE_THREAD=render (host/profiler.cpp).
void* render_thread_handle();

// Whether the cache's companion library starts with a usable pipeline entry.
bool has_pipeline_library(const std::string& pipeline_cache);

// Writes an image as a PNG (deflated). False if the file can't be written.
bool write_png(const std::string& path, const Image& image);
// The same on a worker thread, in the order queued; a write that fails is
// reported on stderr. finish_png_writes returns once every queued image is
// written; whatever is still queued at exit is written then.
void write_png_later(std::string path, Image image);
void finish_png_writes();

// The graphics driver loaded on a thread of its own from here on, while the window is made (driver_ahead.hpp): after
// the decision about other programs' layers. The renderer waits for it.
void load_driver_ahead();

}  // namespace qilin::gfx
