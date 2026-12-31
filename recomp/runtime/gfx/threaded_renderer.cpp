// The render thread (make_threaded, gfx.hpp): the renderer's work on a
// thread of its own, so the game's thread only translates its Direct3D calls
// and moves on (docs/graphics.md, "The render thread"). From GBTGhoulies'
// 0.51.0, with this renderer's further calls (visibility tests, the packed
// back buffer, frame-buffer copies and reconfiguration).
//
// Calls that change what's drawn go into a queue, in order, with copies of
// what they point to (a draw's vertices, indices and uniforms live in buffers
// the next draw reuses, or in guest memory the game may write before the
// render thread gets to them). The render thread takes the queue in batches
// and makes the calls on the renderer itself. Calls that answer with
// something the renderer has to look at (reading pixels back, the counts)
// wait until the queue is empty and the render thread idle, then call the
// renderer on this thread, so the renderer never runs on two threads at once
// (the vertex arena's allocations and planes, and the shader translations,
// excepted: those are the renderer's own, under its locks). Ids for textures
// and targets are this side's own, given at once, and the render thread
// keeps what each became.
//
// The game's thread runs at most one frame ahead: a present waits until the
// one before it is done.
#include "gfx.hpp"

#include "device_lost.hpp"
#include "nv2a_shaders.hpp"
#include "texture.hpp"
#include "vsh.hpp"
#include "log.hpp"
#include "sent_messages.hpp"
#include "qilin/host/thread_priority.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace qilin::gfx {
namespace {

std::atomic<void*> g_render_thread{nullptr};  // render_thread_handle

constexpr size_t kNone = SIZE_MAX;
// A batch goes to the render thread after this many draws (and at every
// present), so it starts on a frame before the game has finished it.
constexpr uint32_t kBatchDraws = 32;
// Texels waiting in a batch before it goes without a draw: a level's load
// makes hundreds of textures and draws nothing, and their copies all stood in
// memory until its first present, which then waited for every upload.
constexpr size_t kBatchTexels = size_t(16) << 20;
// The most batches waiting: past it the game's thread waits (a loading screen
// drawing without presenting).
constexpr size_t kMostQueued = 64;
// And the most bytes of texels queued: past it the game's thread waits too
// (64 batches of 16 MB were a gigabyte of copies a load could stack up).
constexpr size_t kMostTexels = size_t(256) << 20;
// The most vertices the arena gives at once: where a lost device's are written instead (arena_attribute).
constexpr size_t kMostInArena = size_t(1) << 20;


// Bytes copied for the render thread, each piece 16-byte aligned, the memory
// kept from batch to batch (not cleared: every byte read is written).
class Bytes {
public:
    size_t put(const void* src, size_t n) {
        size_t at = 0;
        std::byte* p = take(n, &at);
        if (n) std::memcpy(p, src, n);
        return at;
    }
    // n bytes, aligned, left as they are for the caller to fill.
    std::byte* take(size_t n, size_t* offset) {
        const size_t at = (size_ + 15) & ~size_t(15);
        if (at + n > cap_) grow(at + n);
        size_ = at + n;
        *offset = at;
        return p_.get() + at;
    }
    const std::byte* at(size_t offset) const { return p_.get() + offset; }
    void clear() { size_ = 0; }

private:
    void grow(size_t need) {
        size_t cap = std::max<size_t>(cap_ * 2, size_t(1) << 20);
        while (cap < need) cap *= 2;
        std::unique_ptr<std::byte[]> p(new std::byte[cap]);
        if (size_) std::memcpy(p.get(), p_.get(), size_);
        p_ = std::move(p), cap_ = cap;
    }
    std::unique_ptr<std::byte[]> p_;
    size_t size_ = 0, cap_ = 0;
};

enum class Op : uint8_t {
    Clear, CopyBackToFront, Present, PresentAgain, ShowFront, RotatePackedDisplay, Flush, FlushOneBehind, SetPicture, SetAnisotropy, SetOverlay,
    WriteFrameBuffer, WriteFrameBufferRect, WriteBackBufferSamples, SetGammaRamp, CreateTexture, UpdateTexture, DestroyTexture,
    ArenaFree, Draw, CreateRenderTarget, CreateDepthTarget, SetRenderTarget, PackDepth, WriteRenderTarget, CopyFrameToTarget,
    BeginVisibilityTest, EndVisibilityTest, EndScene
};
struct Cmd {
    Op op;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    size_t at = 0, at2 = 0;  // into the batch's bytes, or its lists
};
struct ClearArgs {
    float rgba[4];
    float depth;
};
// A draw as queued: the command, its pointers made offsets into the batch's
// bytes (kNone: as it was, or none).
struct DrawRec {
    explicit DrawRec(const DrawCmd& c) : cmd(c) {}
    DrawCmd cmd;
    size_t attributes[16];
    size_t indices = kNone, indices_u16 = kNone, vs_uniforms = kNone, vs_uniforms_before = kNone, fs_uniforms = kNone;
};
struct Copy {
    std::vector<Renderer::CopyRegion> regions;
    uint32_t samples_x = 1, samples_y = 1;
};

struct Batch {
    std::vector<Cmd> cmds;
    Bytes bytes;
    std::vector<DrawRec> draws;
    std::vector<TextureData> textures;
    std::vector<Image> images;
    std::vector<Copy> copies;
    std::vector<std::function<void(void*)>> overlays;
    uint32_t presents = 0, draw_count = 0;
    size_t texels = 0;  // bytes in textures and images
    size_t last_fs = kNone;  // the last draw's pixel uniforms in bytes (a draw with the same takes them)
    size_t last_vs = kNone;  // and the last vertex uniforms copied there, of which last_vs_held (a bit a vec4)
    std::array<uint64_t, 4> last_vs_held{};
    uint64_t last_vs_id = 0, last_fs_id = 0, same_fs_id = 0;  // their numbers (DrawCmd); same_fs_id: another with last_fs's bytes
    void clear() {
        cmds.clear(), bytes.clear(), draws.clear(), textures.clear(), images.clear(), copies.clear(), overlays.clear();
        presents = draw_count = 0;
        texels = 0;
        last_fs = last_vs = kNone;
    }
};

class ThreadedRenderer final : public Renderer {
public:
    explicit ThreadedRenderer(std::unique_ptr<Renderer> inner) : r_(std::move(inner)) {
        mirror_card();
        back_ = r_->back_index(), front_ = r_->front_index();
        frames_ = r_->frames_presented();
        resync();
        stats_ = std::getenv("QILIN_DRAW_STATS") != nullptr;
        cur_ = std::make_unique<Batch>();
    }
    // Its thread. False, and `inner` given back, where the system has none to give.
    bool start(std::unique_ptr<Renderer>& inner) {
        try {
            worker_ = std::thread([this] { work(); });
        } catch (const std::system_error&) {
            inner = std::move(r_);
            return false;
        }
        g_render_thread = reinterpret_cast<void*>(worker_.native_handle());
        return true;
    }
    ~ThreadedRenderer() override {
        if (!worker_.joinable()) return;
        submit();
        {
            std::unique_lock<std::mutex> hold(m_);
            stop_ = true;
            to_worker_.notify_one();
            wait_answering(to_producer_, hold, [&] { return ended_; });  // after the queue's last batch
        }
        g_render_thread = nullptr;
        worker_.join();
        if (stats_) print_stats();
    }

    const std::string& device_name() const override { return device_name_; }
    const std::vector<std::string>& cards() const override { return cards_; }
    const std::string& card_refused() const override { return card_refused_; }  // (said once, as it is made)
    // (This side's copy: the render thread lowers the resolution where a target the game makes has no room at it.)
    const Config& config() const override { return config_; }

    void clear(const Rect* rects, uint32_t count, uint32_t flags, const float rgba[4], float depth, uint32_t stencil) override {
        Batch& b = *cur_;
        ClearArgs args{{rgba[0], rgba[1], rgba[2], rgba[3]}, depth};
        Cmd k{Op::Clear, count, flags, stencil};
        k.at = b.bytes.put(&args, sizeof args);
        k.at2 = count ? b.bytes.put(rects, sizeof(Rect) * count) : kNone;
        b.cmds.push_back(k);
    }

    void copy_back_to_front() override { cur_->cmds.push_back({Op::CopyBackToFront}); }
    void present(bool flip, bool shown) override {
        cur_->cmds.push_back({Op::Present, (flip ? 1u : 0u) | (shown ? 2u : 0u)});
        if (flip) front_ = back_, back_ = (back_ + 1) % buffers_;
        ++frames_;
        queue_present();
    }
    void present_again() override {
        cur_->cmds.push_back({Op::PresentAgain});
        queue_present();
    }
    void park(bool parked) override {
        direct("park", [&] { r_->park(parked); });
    }
    bool acquire_early() override { return false; }  // (the render thread takes the window's image at the present)
    uint64_t frames_presented() const override { return frames_; }
    void set_picture(const Picture& p) override {
        picture_ = p;
        Cmd k{Op::SetPicture};
        k.at = cur_->bytes.put(&p, sizeof p);
        cur_->cmds.push_back(k);
    }
    const Picture& picture() const override { return picture_; }
    void end_scene(const SceneEnd& s) override {
        Cmd k{Op::EndScene};
        k.at = cur_->bytes.put(&s, sizeof s);
        cur_->cmds.push_back(k);
    }
    void set_anisotropy(uint32_t level) override { cur_->cmds.push_back({Op::SetAnisotropy, anisotropy_ = level}); }
    uint32_t max_anisotropy() const override { return max_anisotropy_; }
    bool overlay(Overlay& out) const override {
        return const_cast<ThreadedRenderer*>(this)->answer("overlay", [&] { return r_->overlay(out); });
    }
    uint32_t window_format() const override { return lost_ ? 0 : r_->window_format(); }
    void set_overlay(std::function<void(void* command_buffer)> draw) override {
        cur_->cmds.push_back({Op::SetOverlay, 0, 0, 0, 0, cur_->overlays.size()});
        cur_->overlays.push_back(std::move(draw));
    }
    void finish_overlay() override {
        submit();
        std::unique_lock<std::mutex> hold(m_);
        wait_answering(to_producer_, hold, [&] { return presents_done_ == presents_queued_; });
    }

    uint32_t back_index() const override { return back_; }
    uint32_t front_index() const override { return front_; }
    // As the renderer does it: the two resolved display buffers swapped
    // under a packed back buffer that stays buffer 0.
    void rotate_packed_display() override {
        cur_->cmds.push_back({Op::RotatePackedDisplay});
        if (config_.packed_2x_back_buffer && buffers_ == 3 && back_ == 0) front_ = 3 - front_;
    }
    // (Its answer reads the device's limits, which don't change.)
    bool supports_frame_buffers(uint32_t width, uint32_t height, uint32_t back_buffers, bool packed_2x) const override {
        return r_->supports_frame_buffers(width, height, back_buffers, packed_2x);
    }
    FrameBufferStatus reconfigure_frame_buffers(uint32_t width, uint32_t height, uint32_t back_buffers, bool depth_stencil, bool packed_2x,
                                                bool quincunx) override {
        const FrameBufferStatus status = answer("reconfigure_frame_buffers", [&] {
            return r_->reconfigure_frame_buffers(width, height, back_buffers, depth_stencil, packed_2x, quincunx);
        });
        if (!lost_) {
            resync();
            back_ = r_->back_index(), front_ = r_->front_index();
            return status;
        }
        // On a lost device: the next one's.
        config_.width = width, config_.height = height, config_.back_buffers = back_buffers;
        config_.depth_stencil = depth_stencil, config_.packed_2x_back_buffer = packed_2x, config_.quincunx_resolve = packed_2x && quincunx;
        buffers_ = back_buffers + 1, back_ = 0, front_ = back_buffers;
        return FrameBufferStatus::Ready;
    }
    // In order with the rest: the renderer submits what it has when the
    // render thread gets to it.
    void flush() override { cur_->cmds.push_back({Op::Flush}); }
    void finish() override {
        direct("finish", [&] { r_->finish(); });
    }
    void block_until_idle() override { cur_->cmds.push_back({Op::FlushOneBehind}); }
    // Busy while anything is queued; else the renderer's own answer.
    bool busy() const override {
        auto* self = const_cast<ThreadedRenderer*>(this);
        if (!self->idle_now()) return true;
        return self->answer("busy", [&] { return r_->busy(); });
    }

    // Begin and End answer from what this side knows (the device's precise
    // occlusion queries, a test open). A result is the render thread's: it
    // asks the renderer for the tests it has ended after each batch with a
    // present (submitted by then) and posts those done, each with the End it
    // answers (an index can be ended again before the last answer is
    // read). Until then the result is pending, or, the render thread being
    // idle, the renderer's own answer.
    bool begin_visibility_test() override {
        visibility_open_ = true;
        cur_->cmds.push_back({Op::BeginVisibilityTest});
        return true;
    }
    bool end_visibility_test(uint32_t index) override {
        if (!visibility_open_) return false;
        visibility_open_ = false;
        const uint64_t end = ++visibility_ends_;
        visibility_ended_[index] = end;
        Cmd k{Op::EndVisibilityTest, index};
        k.at = size_t(end);
        cur_->cmds.push_back(k);
        return true;
    }
    VisibilityStatus visibility_test_result(uint32_t index, uint64_t& samples) override {
        const auto ended = visibility_ended_.find(index);
        if (ended == visibility_ended_.end()) return VisibilityStatus::Missing;
        {
            std::lock_guard<std::mutex> hold(m_);
            if (const auto it = visibility_done_.find(index); it != visibility_done_.end() && it->second.end == ended->second) {
                samples = it->second.samples;
                return VisibilityStatus::Ready;
            }
        }
        if (!idle_now()) return VisibilityStatus::Pending;
        const VisibilityStatus got = answer("visibility_test_result", [&] { return r_->visibility_test_result(index, samples); });
        if (!lost_ && ended->second > visibility_lost_) return got;
        samples = 0;  // the answer went with its device: nothing was seen
        return VisibilityStatus::Ready;
    }
    bool counts_visibility() const override { return counts_visibility_; }

    Image read_front_buffer() override { return sized(answer("read_front_buffer", [&] { return r_->read_front_buffer(); })); }
    Image read_back_buffer() override { return sized(answer("read_back_buffer", [&] { return r_->read_back_buffer(); })); }
    Image read_front_buffer_full() override { return sized(answer("read_front_buffer_full", [&] { return r_->read_front_buffer_full(); })); }
    Image read_shown(uint32_t width, uint32_t height) override {
        return answer("read_shown", [&] { return r_->read_shown(width, height); });
    }
    Image read_presented(uint32_t width, uint32_t height, bool with_overlay) override {
        return answer("read_presented", [&] { return r_->read_presented(width, height, with_overlay); });
    }
    Image read_frame_buffer(uint32_t index) override { return sized(answer("read_frame_buffer", [&] { return r_->read_frame_buffer(index); })); }
    void write_frame_buffer(uint32_t index, const Image& image) override {
        cur_->cmds.push_back({Op::WriteFrameBuffer, index, 0, 0, 0, cur_->images.size()});
        cur_->images.push_back(image);
        queued_texels(image.rgba.size());
    }
    void write_frame_buffer_rect(uint32_t index, uint32_t x, uint32_t y, const Image& image) override {
        cur_->cmds.push_back({Op::WriteFrameBufferRect, index, x, y, 0, cur_->images.size()});
        cur_->images.push_back(image);
        queued_texels(image.rgba.size());
    }
    Image read_back_buffer_samples() override {
        Image im = answer("read_back_buffer_samples", [&] { return r_->read_back_buffer_samples(); });
        return im.rgba.empty() && lost_ ? black(config_.width * (config_.packed_2x_back_buffer ? 2 : 1), config_.height) : im;
    }
    void write_back_buffer_samples(uint32_t x, uint32_t y, const Image& image) override {
        cur_->cmds.push_back({Op::WriteBackBufferSamples, x, y, 0, 0, cur_->images.size()});
        cur_->images.push_back(image);
        queued_texels(image.rgba.size());
    }
    void show_front() override {
        cur_->cmds.push_back({Op::ShowFront});
        queue_present();
    }
    void set_gamma_ramp(const uint8_t ramp[3][256]) override {
        Cmd k{Op::SetGammaRamp};
        k.at = cur_->bytes.put(ramp, 3 * 256);
        cur_->cmds.push_back(k);
        std::memcpy(gamma_, ramp, sizeof gamma_), gamma_set_ = true;
    }

    uint32_t create_texture(const TextureData& data) override {
        if (!data.has_complete_data() || (data.blocks != Blocks::None && (!takes_blocks_ || data.depth > 1))) return 0;
        const uint32_t id = next_id_++;
        made_[id] = {Kind::Texture, data.width, data.height};
        cur_->cmds.push_back({Op::CreateTexture, id, 0, 0, 0, cur_->textures.size()});
        cur_->textures.push_back(data);
        queued_texels(data.rgba.size());
        return id;
    }
    bool takes_blocks() const override { return takes_blocks_; }
    bool wide_lines() const override { return wide_lines_; }
    // Another valid shape is made again under the same id on the render
    // thread, as the caller would have done with a new one.
    bool update_texture(uint32_t id, const TextureData& data) override {
        const auto found = made_.find(id);
        if (found == made_.end() || found->second.kind != Kind::Texture || !data.has_complete_data() ||
            (data.blocks != Blocks::None && (!takes_blocks_ || data.depth > 1)))
            return false;
        cur_->cmds.push_back({Op::UpdateTexture, id, 0, 0, 0, cur_->textures.size()});
        cur_->textures.push_back(data);
        queued_texels(data.rgba.size());
        return true;
    }
    void destroy_texture(uint32_t id) override {
        if (made_.erase(id)) cur_->cmds.push_back({Op::DestroyTexture, id});
    }

    // The arena's allocations are the renderer's own, under its lock; a free
    // goes in order with the draws, as the renderer frees after what was
    // recorded before it.
    bool arena_alloc(uint32_t vertices, uint32_t* first) override {
        if (lost_ || vertices > kMostInArena || !r_->arena_alloc(vertices, first)) return false;
        arena_given_ = std::max(arena_given_, vertices);
        return true;
    }
    float* arena_attribute(uint32_t attribute, uint32_t first) override {
        if (!lost_) {
            const Catching with(Catches::Loss);
            try {
                return r_->arena_attribute(attribute, first);
            } catch (const DeviceLost& l) {
                lose(l);
            }
        }
        // Given room before the loss, and written for nothing.
        nowhere_.resize(std::max(nowhere_.size(), size_t(std::max(arena_given_, 1u)) * 4));
        return nowhere_.data();
    }
    void arena_free(uint32_t first, uint32_t vertices) override { cur_->cmds.push_back({Op::ArenaFree, first, vertices}); }

    void draw(const DrawCmd& c) override {
        Batch& b = *cur_;
        DrawRec& rec = b.draws.emplace_back(c);
        // What the renderer may read again at any later draw (a new
        // pipeline's), kept here by key for good: the caller's may not last.
        rec.cmd.vs_code = codes_[0].keep(c.vs_key, c.vs_code);
        rec.cmd.fs_code = codes_[1].keep(c.fs_key, c.fs_code);
        rec.cmd.vs_program = programs_.keep(c.vs_key, c.vs_program);
        rec.cmd.fs_setup = setups_.keep(c.fs_key, c.fs_setup);
        for (uint32_t n = 0; n < 16; ++n) {
            rec.attributes[n] = kNone;
            if (!(c.inputs >> n & 1) || !c.attributes[n]) continue;
            if (c.constant_inputs >> n & 1) rec.attributes[n] = b.bytes.put(c.attributes[n], 16);
            else if (c.arena[n] == DrawCmd::kNoArena) rec.attributes[n] = b.bytes.put(c.attributes[n], size_t(c.vertex_count) * 16);
        }
        if (c.indices) rec.indices = b.bytes.put(c.indices, size_t(c.index_count) * 4);
        else if (c.indices_u16) rec.indices_u16 = b.bytes.put(c.indices_u16, size_t(c.index_count) * 2);
        if (c.vs_uniforms) {
            // Only the vec4s the program reads (a few dozen of the 194): the
            // renderer looks at no others (put_vertex_uniforms).
            Read& read = read_[(c.vs_key ^ c.vs_key >> 29 ^ c.vs_key >> 47) & 63];
            if (!read.valid || read.key != c.vs_key) read.set(c.vs_key, vs_uniforms_read(rec.cmd.vs_program));
            const auto copy = [&](const float* uniforms, size_t* at_bytes) {
                std::byte* to = b.bytes.take(size_t(nv2a::kVsUniformVec4s) * 16, at_bytes);
                const auto* from = reinterpret_cast<const std::byte*>(uniforms);
                for (uint32_t k = 0; k < read.runs; ++k) {
                    const size_t at = size_t(read.run[k].first) * 16, end = at + size_t(read.run[k].count) * 16;
                    // (Most are a matrix or less: without a call for each.)
                    if (end - at > 8 * 16) {
                        std::memcpy(to + at, from + at, end - at);
                        continue;
                    }
                    for (size_t vec = at; vec < end; vec += 16) std::memcpy(to + vec, from + vec, 16);
                }
            };
            // The copy before's when the vec4s it reads are the same there
            // (six draws in ten of a race's): read, never written, by the
            // render thread.
            const auto there = [&] {
                if (b.last_vs == kNone) return false;
                for (size_t w = 0; w < 4; ++w)
                    if (read.mask[w] & ~b.last_vs_held[w]) return false;
                const std::byte* last = b.bytes.at(b.last_vs);
                const auto* now = reinterpret_cast<const std::byte*>(c.vs_uniforms);
                for (uint32_t k = 0; k < read.runs; ++k)
                    if (std::memcmp(last + size_t(read.run[k].first) * 16, now + size_t(read.run[k].first) * 16, size_t(read.run[k].count) * 16) != 0) return false;
                return true;
            };
            if (there()) {
                rec.vs_uniforms = b.last_vs;
            } else {
                copy(c.vs_uniforms, &rec.vs_uniforms);
                b.last_vs = rec.vs_uniforms, b.last_vs_held = read.mask, b.last_vs_id = ++vs_copies_;
            }
            rec.cmd.vs_uniforms_id = b.last_vs_id;
            if (c.vs_uniforms_before) copy(c.vs_uniforms_before, &rec.vs_uniforms_before);
        }
        if (c.fs_uniforms) {
            // The draw before's when the same (most are): read, never
            // written, by the render thread.
            constexpr size_t kFsBytes = size_t(nv2a::kFsUniformVec4s) * 16;
            const uint64_t id = c.fs_uniforms_id;
            const bool named = b.last_fs != kNone && id && (id == b.last_fs_id || id == b.same_fs_id);
            if (named || (b.last_fs != kNone && std::memcmp(b.bytes.at(b.last_fs), c.fs_uniforms, kFsBytes) == 0)) {
                rec.fs_uniforms = b.last_fs, rec.cmd.fs_uniforms_id = b.last_fs_id;
                if (!named) b.same_fs_id = id;
            } else {
                rec.fs_uniforms = b.last_fs = b.bytes.put(c.fs_uniforms, kFsBytes);
                b.last_fs_id = id, b.same_fs_id = 0;
            }
        }
        b.cmds.push_back({Op::Draw, 0, 0, 0, 0, b.draws.size() - 1});
        if (++b.draw_count >= kBatchDraws) submit();
    }
    // The shader translations: the renderer's shader cache is under its own
    // lock, and the translation itself reads nothing else of it.
    std::vector<uint32_t> vertex_shader(const vsh::Program& program, uint32_t inputs) override { return r_->vertex_shader(program, inputs); }
    std::vector<uint32_t> fragment_shader(const nv2a::CombinerSetup& setup) override { return r_->fragment_shader(setup); }

    uint32_t create_render_target(uint32_t width, uint32_t height) override {
        const uint32_t id = next_id_++;
        made_[id] = {Kind::RenderTarget, width, height};
        cur_->cmds.push_back({Op::CreateRenderTarget, id, width, height});
        return id;
    }
    uint32_t create_depth_target(uint32_t width, uint32_t height) override {
        const uint32_t id = next_id_++;
        made_[id] = {Kind::DepthTarget, width, height};
        cur_->cmds.push_back({Op::CreateDepthTarget, id, width, height});
        return id;
    }
    void set_render_target(uint32_t id, uint32_t depth) override { cur_->cmds.push_back({Op::SetRenderTarget, id, depth}); }
    // Between targets made here, the renderer's answer is known here: whether
    // it samples depth, and the two targets' kinds and sizes. With the
    // device's depth buffer it is asked.
    bool pack_depth(uint32_t depth_target, uint32_t render_target) override {
        if (depth_target == kDeviceDepth)
            return answer("pack_depth", [&] { return r_->pack_depth(depth_target, real(render_target)); });
        const auto dt = made_.find(depth_target), rt = made_.find(render_target);
        if (!packs_depth_ || dt == made_.end() || rt == made_.end() || dt->second.kind != Kind::DepthTarget ||
            rt->second.kind != Kind::RenderTarget || dt->second.width < rt->second.width || dt->second.height < rt->second.height)
            return false;
        cur_->cmds.push_back({Op::PackDepth, depth_target, render_target});
        return true;
    }
    bool packs_depth() const override { return packs_depth_; }
    bool unpack_depth(uint32_t render_target, uint32_t depth_target) override {
        const bool done = answer("unpack_depth", [&] { return r_->unpack_depth(real(render_target), real(depth_target)); });
        return done || lost_;  // (both are empty then: the game goes on to the end of its frame)
    }
    Image read_render_target(uint32_t id) override {
        Image im = answer("read_render_target", [&] { return r_->read_render_target(real(id)); });
        const auto it = made_.find(id);
        return im.rgba.empty() && lost_ && it != made_.end() ? black(it->second.width, it->second.height) : im;
    }
    void write_render_target(uint32_t id, const Image& image) override {
        cur_->cmds.push_back({Op::WriteRenderTarget, id, 0, 0, 0, cur_->images.size()});
        cur_->images.push_back(image);
        queued_texels(image.rgba.size());
    }
    bool copy_between_frame_buffers(uint32_t source, uint32_t destination, std::span<const CopyRegion> regions) override {
        return answer("copy_between_frame_buffers", [&] { return r_->copy_between_frame_buffers(source, destination, regions); });
    }
    void copy_frame_to_target(uint32_t frame_index, uint32_t target_id, std::span<const CopyRegion> regions, uint32_t samples_x,
                              uint32_t samples_y) override {
        cur_->cmds.push_back({Op::CopyFrameToTarget, frame_index, target_id, 0, 0, cur_->copies.size()});
        cur_->copies.push_back({std::vector<CopyRegion>(regions.begin(), regions.end()), samples_x, samples_y});
    }

    Counts counts() const override {
        return const_cast<ThreadedRenderer*>(this)->answer("counts", [&] { return r_->counts(); });
    }
    uint32_t validation_errors() const override {
        return const_cast<ThreadedRenderer*>(this)->answer("validation_errors", [&] { return r_->validation_errors(); });
    }
    // What the render thread has taken from the renderer after each batch (a batch late at most).
    Costs take_costs() override {
        std::lock_guard<std::mutex> hold(m_);
        return std::exchange(costs_, Costs{});
    }
    void set_resolution_scale(uint32_t x, uint32_t y) override {
        direct("set_resolution_scale", [&] { r_->set_resolution_scale(x, y); });
        if (!lost_) return resync();
        config_.scale_x = std::clamp(x, 1u, 8u), config_.scale_y = std::clamp(y, 1u, 8u);  // the next one's
        std::lock_guard<std::mutex> hold(m_);  // (nor taken back at the next present: take_posted)
        posted_.scale_x = now_.scale_x = config_.scale_x, posted_.scale_y = now_.scale_y = config_.scale_y;
    }
    uint32_t resolution_scale_x() const override { return config_.scale_x; }
    uint32_t resolution_scale_y() const override { return config_.scale_y; }
    // As the render thread had them a present ago.
    Refusals refusals() const override { return now_.refusals; }

    bool lost() const override { return lost_; }
    std::string lost_why() const override {
        std::lock_guard<std::mutex> hold(m_);
        return lost_why_;
    }
    bool lost_elsewhere() const override {
        std::lock_guard<std::mutex> hold(m_);
        return elsewhere_;
    }
    bool renew(bool any_card, std::string* error) override {
        wait_idle("renew");  // (what was queued since is passed over)
        if (!lost_) return true;
        r_.reset();  // first: a window has one surface at a time
        Config want = config_;
        want.only_card = any_card ? std::string() : device_name_;
        want.no_software = any_card, want.card_before = device_name_;
        if (any_card) want.gpu = -1, want.card.clear();
        const Catching with(Catches::AnyFailure);
        try {
            std::unique_ptr<Renderer> made = Renderer::create(want, error);
            if (!made) return false;
            for (uint32_t k = 0; k < buffers_ && made->back_index() != back_; ++k) made->present(true, false);
            if (made->front_index() != front_) made->rotate_packed_display();
            made->set_picture(picture_);
            made->set_anisotropy(anisotropy_);
            if (gamma_set_) made->set_gamma_ramp(gamma_);
            std::ranges::fill(real_, 0);
            for (const auto& [id, m] : made_) {
                if (m.kind == Kind::RenderTarget) set_real(id, made->create_render_target(m.width, m.height));
                else if (m.kind == Kind::DepthTarget) set_real(id, made->create_depth_target(m.width, m.height));
            }
            r_ = std::move(made);
        } catch (const DeviceLost& l) {
            if (error) *error = l.text;
            return false;
        }
        nowhere_ = {}, arena_given_ = 0;
        visibility_lost_ = visibility_ends_, visibility_asked_.clear();
        if (visibility_open_) r_->begin_visibility_test();
        mirror_card();
        lost_ = false;
        resync();
        return true;
    }

private:
    enum class Kind : uint8_t { Texture, RenderTarget, DepthTarget };
    struct Made {
        Kind kind;
        uint32_t width, height;
    };

    // ---- the game's thread
    // The copy kept of what `from` points to, by key: the first one seen
    // (a key names its code, as the renderer's own caches have it).
    template <class T>
    struct Kept {
        std::unordered_map<uint64_t, T> by_key;
        uint64_t last_key = 0;
        const T* last = nullptr;  // the last key's, most draws asking for the same again
        const T* keep(uint64_t key, const T* from) {
            if (!from) return nullptr;
            if (last && last_key == key) return last;
            auto [it, fresh] = by_key.try_emplace(key);
            if (fresh) it->second = *from;
            last_key = key, last = &it->second;
            return last;  // (a node: it stays where it is as the map grows, read by the render thread)
        }
    };
    // The vertex uniforms programs read (vs_uniforms_read), by their keys:
    // the last few (the game switches between a handful of programs from
    // draw to draw).
    // As the runs of vec4s next to one another.
    struct Read {
        struct Run {
            uint8_t first, count;
        };
        bool valid = false;
        uint64_t key = 0;
        uint32_t runs = 0;
        std::array<Run, (nv2a::kVsUniformVec4s + 1) / 2> run;
        std::array<uint64_t, 4> mask{};  // the same, a bit each
        void set(uint64_t k, const std::array<uint64_t, 4>& bits) {
            valid = true, key = k, runs = 0, mask = bits;
            for (uint32_t n = 0; n < nv2a::kVsUniformVec4s; ++n) {
                if (!(bits[n / 64] >> (n % 64) & 1)) continue;
                if (runs && uint32_t(run[runs - 1].first) + run[runs - 1].count == n) ++run[runs - 1].count;
                else run[runs++] = {uint8_t(n), 1};
            }
        }
    };
    std::array<Read, 64> read_{};
    uint64_t vs_copies_ = 0;  // vertex uniforms queued so far: their numbers
    void queued_texels(size_t bytes) {
        if ((cur_->texels += bytes) >= kBatchTexels) submit();
    }
    void submit() {
        if (cur_->cmds.empty()) return;
        const size_t texels = cur_->texels;
        std::unique_ptr<Batch> next;
        {
            std::unique_lock<std::mutex> hold(m_);
            wait_answering(to_producer_, hold, [&] { return queue_.size() < kMostQueued && (!texels_waiting_ || texels_waiting_ + texels <= kMostTexels); });
            texels_waiting_ += texels;
            queue_.push_back(std::move(cur_));
            if (!spare_.empty()) next = std::move(spare_.back()), spare_.pop_back();
        }
        to_worker_.notify_one();
        cur_ = next ? std::move(next) : std::make_unique<Batch>();
    }
    // A present (or a showing of the front buffer) queued: the batch goes, and
    // this thread waits until the present before it is done.
    void queue_present() {
        ++cur_->presents;
        submit();
        ++presents_queued_;
        std::unique_lock<std::mutex> hold(m_);
        // One present ahead of the render thread, or two with
        // QILIN_FRAMES_AHEAD=2 (more lag, for measuring).
        static const uint64_t ahead = [] { const char* e = std::getenv("QILIN_FRAMES_AHEAD"); return e && *e == '2' ? 2ull : 1ull; }();
        wait_answering(to_producer_, hold, [&] { return presents_queued_ - presents_done_ <= ahead; });
        take_posted();
        if (stats_ && presents_queued_ % 600 == 0) print_stats_locked();
    }
    // Everything queued done, and the render thread waiting for more: the
    // renderer is this thread's until the next call that queues.
    void wait_idle(const char* why) {
        submit();
        std::unique_lock<std::mutex> hold(m_);
        wait_answering(to_producer_, hold, [&] { return queue_.empty() && !busy_; });
        ++waits_[why];
    }
    // The same without waiting: what's recorded handed over, and whether
    // the render thread has done it all (then the renderer is this thread's
    // until the next call that queues, as after wait_idle). For polls.
    bool idle_now() {
        submit();
        std::lock_guard<std::mutex> hold(m_);
        return queue_.empty() && !busy_;
    }
    template <class F>
    auto answer(const char* why, F&& f) -> decltype(f()) {  // (declared, not deduced: used above its body)
        wait_idle(why);
        if (lost_) return {};
        const Catching with(Catches::Loss);
        try {
            return f();
        } catch (const DeviceLost& l) {
            lose(l);
        }
        return {};
    }
    template <class F>
    void direct(const char* why, F&& f) {
        (void)answer(why, [&] { return f(), true; });
    }
    static Image black(uint32_t width, uint32_t height) { return {width, height, std::vector<uint8_t>(size_t(width) * height * 4)}; }
    // A frame read back; from a lost device a black one of the game's size (its callers count on that).
    Image sized(Image&& im) const { return im.rgba.empty() && lost_ ? black(config_.width, config_.height) : std::move(im); }
    void mirror_card() {
        device_name_ = r_->device_name(), cards_ = r_->cards(), card_refused_ = r_->card_refused();
        takes_blocks_ = r_->takes_blocks(), wide_lines_ = r_->wide_lines(), packs_depth_ = r_->packs_depth();
        counts_visibility_ = r_->counts_visibility();
        max_anisotropy_ = r_->max_anisotropy();
    }
    // The device is gone: the renderer is called no more. (On the thread that met it: the
    // render thread, or the game's with that one idle or, for the arena, at work.)
    void lose(const DeviceLost& l) {
        std::lock_guard<std::mutex> hold(m_);
        if (lost_) return;
        lost_why_ = l.text, elsewhere_ = l.elsewhere;
        lost_ = true;
    }
    // What this side mirrors, as the renderer has it (on this thread, the render thread idle).
    // The frame buffers' numbers and the count of frames are this side's own from the start on:
    // a renderer made anew begins its own.
    void resync() {
        config_ = r_->config();
        {
            std::lock_guard<std::mutex> hold(m_);  // (or a batch's older answer would be taken at the next present)
            posted_ = now_ = {config_.scale_x, config_.scale_y, r_->refusals()};
        }
        buffers_ = config_.back_buffers + 1;
        picture_ = r_->picture();
    }
    // What the render thread last posted (under m_).
    void take_posted() {
        now_ = posted_;
        config_.scale_x = now_.scale_x, config_.scale_y = now_.scale_y;
    }
    void print_stats() {
        std::lock_guard<std::mutex> hold(m_);
        print_stats_locked();
    }
    void print_stats_locked() {
        std::string why;
        for (const auto& [name, n] : waits_) why += " " + std::string(name) + " " + std::to_string(n);
        qilin::log_error("qilin: render thread: %llu presents, the game's thread waited for it to be idle %s\n",
                     (unsigned long long)presents_queued_, why.empty() ? "never" : ("for" + why).c_str());
    }

    // ---- the render thread
    void work() {
        const Catching with(Catches::Loss);
#if defined(_WIN32)
        // Above the game's thread: it mostly waits for the GPU, and when the
        // GPU is done its next frame shouldn't wait behind a busy machine's
        // other programs.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#else
        host::raise_this_thread(host::ThreadRole::game);  // (a picture waits for it as for the game's own)
#endif
        for (;;) {
            std::unique_ptr<Batch> b;
            {
                std::unique_lock<std::mutex> hold(m_);
                to_worker_.wait(hold, [&] { return !queue_.empty() || stop_; });
                if (queue_.empty()) {  // stopping, and nothing left
                    ended_ = true;
                    to_producer_.notify_all();
                    return;
                }
                b = std::move(queue_.front());
                queue_.pop_front();
                busy_ = true;
            }
            done_now_.clear();
            Costs k;
            std::optional<Posted> posted;
            if (!lost_) {
                try {
                    run(*b);
                    k = r_->take_costs();
                    posted = Posted{r_->resolution_scale_x(), r_->resolution_scale_y(), r_->refusals()};
                    if (b->presents) ask_visibility();
                } catch (const DeviceLost& l) {
                    lose(l);
                }
            }  // (else passed over: renew has what counts of it from the game's side)
            // Emptied before the lock is taken: its textures' megabytes are
            // freed here, and the game's thread wants the lock at each batch.
            const uint32_t presents = b->presents;
            const size_t texels = b->texels;
            b->clear();
            {
                std::lock_guard<std::mutex> hold(m_);
                for (const auto& [index, done] : done_now_) visibility_done_[index] = done;
                costs_.pipelines += k.pipelines, costs_.textures += k.textures;
                costs_.pipeline_ms += k.pipeline_ms, costs_.texture_ms += k.texture_ms, costs_.card_wait_ms += k.card_wait_ms;
                if (posted) posted_ = *posted;
                presents_done_ += presents;
                texels_waiting_ -= texels;
                busy_ = false;
                spare_.push_back(std::move(b));
            }
            to_producer_.notify_all();
        }
    }
    // The answers to the visibility tests that are there.
    void ask_visibility() {
        for (auto it = visibility_asked_.begin(); it != visibility_asked_.end();) {
            uint64_t samples = 0;
            const VisibilityStatus st = r_->visibility_test_result(it->first, samples);
            if (st == VisibilityStatus::Pending) {
                ++it;
                continue;
            }
            if (st == VisibilityStatus::Ready) done_now_.push_back({it->first, {it->second, samples}});
            it = visibility_asked_.erase(it);
        }
    }
    // What this side's id became (0, kDeviceDepth and kBackBufferTexture as they are).
    uint32_t real(uint32_t id) const {
        if (id == 0 || id == kDeviceDepth || id == DrawCmd::kBackBufferTexture) return id;
        return id < real_.size() ? real_[id] : 0;
    }
    void set_real(uint32_t id, uint32_t to) {
        if (id >= real_.size()) real_.resize(std::max<size_t>(id + 1, real_.size() * 2), 0);
        real_[id] = to;
    }
    void run(Batch& b) {
        for (const Cmd& k : b.cmds) {
            switch (k.op) {
            case Op::Clear: {
                ClearArgs args;
                std::memcpy(&args, b.bytes.at(k.at), sizeof args);
                const Rect* rects = k.at2 == kNone ? nullptr : reinterpret_cast<const Rect*>(b.bytes.at(k.at2));
                r_->clear(rects, k.a, k.b, args.rgba, args.depth, k.c);
                break;
            }
            case Op::CopyBackToFront: r_->copy_back_to_front(); break;
            case Op::Present: r_->present((k.a & 1) != 0, (k.a & 2) != 0); break;
            case Op::PresentAgain: r_->present_again(); break;
            case Op::ShowFront: r_->show_front(); break;
            case Op::RotatePackedDisplay: r_->rotate_packed_display(); break;
            case Op::Flush: r_->flush(); break;
            case Op::FlushOneBehind: r_->flush_one_behind(); break;
            case Op::SetPicture: {
                Picture p;
                std::memcpy(static_cast<void*>(&p), b.bytes.at(k.at), sizeof p);
                r_->set_picture(p);
                break;
            }
            case Op::SetAnisotropy: r_->set_anisotropy(k.a); break;
            case Op::EndScene: {
                SceneEnd s;
                std::memcpy(static_cast<void*>(&s), b.bytes.at(k.at), sizeof s);
                r_->end_scene(s);
                break;
            }
            case Op::SetOverlay: r_->set_overlay(std::move(b.overlays[k.at])); break;
            case Op::WriteFrameBuffer: r_->write_frame_buffer(k.a, b.images[k.at]); break;
            case Op::WriteFrameBufferRect: r_->write_frame_buffer_rect(k.a, k.b, k.c, b.images[k.at]); break;
            case Op::WriteBackBufferSamples: r_->write_back_buffer_samples(k.a, k.b, b.images[k.at]); break;
            case Op::SetGammaRamp: {
                uint8_t ramp[3][256];
                std::memcpy(ramp, b.bytes.at(k.at), sizeof ramp);
                r_->set_gamma_ramp(ramp);
                break;
            }
            case Op::CreateTexture: set_real(k.a, r_->create_texture(b.textures[k.at])); break;
            case Op::UpdateTexture:
                if (const uint32_t id = real(k.a); !id || !r_->update_texture(id, b.textures[k.at])) {
                    if (id) r_->destroy_texture(id);
                    set_real(k.a, r_->create_texture(b.textures[k.at]));
                }
                break;
            case Op::DestroyTexture:
                if (const uint32_t id = real(k.a)) r_->destroy_texture(id), set_real(k.a, 0);
                break;
            case Op::ArenaFree: r_->arena_free(k.a, k.b); break;
            case Op::Draw: {
                DrawRec& rec = b.draws[k.at];
                DrawCmd& c = rec.cmd;
                for (uint32_t n = 0; n < 16; ++n)
                    if (rec.attributes[n] != kNone) c.attributes[n] = reinterpret_cast<const float*>(b.bytes.at(rec.attributes[n]));
                if (rec.indices != kNone) c.indices = reinterpret_cast<const uint32_t*>(b.bytes.at(rec.indices));
                if (rec.indices_u16 != kNone) c.indices_u16 = b.bytes.at(rec.indices_u16);
                if (rec.vs_uniforms != kNone) c.vs_uniforms = reinterpret_cast<const float*>(b.bytes.at(rec.vs_uniforms));
                if (rec.vs_uniforms_before != kNone) c.vs_uniforms_before = reinterpret_cast<const float*>(b.bytes.at(rec.vs_uniforms_before));
                if (rec.fs_uniforms != kNone) c.fs_uniforms = reinterpret_cast<const float*>(b.bytes.at(rec.fs_uniforms));
                for (uint32_t& t : c.textures) t = real(t);
                r_->draw(c);
                break;
            }
            case Op::CreateRenderTarget: set_real(k.a, r_->create_render_target(k.b, k.c)); break;
            case Op::CreateDepthTarget: set_real(k.a, r_->create_depth_target(k.b, k.c)); break;
            case Op::SetRenderTarget: r_->set_render_target(real(k.a), real(k.b)); break;
            case Op::PackDepth: r_->pack_depth(real(k.a), real(k.b)); break;
            case Op::WriteRenderTarget: r_->write_render_target(real(k.a), b.images[k.at]); break;
            case Op::CopyFrameToTarget: {
                const Copy& cp = b.copies[k.at];
                r_->copy_frame_to_target(k.a, real(k.b), cp.regions, cp.samples_x, cp.samples_y);
                break;
            }
            case Op::BeginVisibilityTest: r_->begin_visibility_test(); break;
            case Op::EndVisibilityTest:
                if (r_->end_visibility_test(k.a)) visibility_asked_[k.a] = uint64_t(k.at);
                break;
            }
        }
    }

    // What the renderer may change by itself: the resolution in use, what it refused.
    struct Posted {
        uint32_t scale_x = 1, scale_y = 1;
        Refusals refusals;
    };
    std::unique_ptr<Renderer> r_;
    // The game's thread's: what it mirrors, and its batch.
    std::string device_name_;
    std::vector<std::string> cards_;
    bool takes_blocks_ = false, wide_lines_ = false, packs_depth_ = false, counts_visibility_ = false, stats_ = false;
    bool visibility_open_ = false;
    // Indices tests have ended with (else the result is Missing), and the
    // End's number, counting them all.
    std::unordered_map<uint32_t, uint64_t> visibility_ended_;
    uint64_t visibility_ends_ = 0;
    uint32_t max_anisotropy_ = 1, buffers_ = 2, back_ = 0, front_ = 0;
    Config config_;
    Posted now_;
    uint64_t frames_ = 0, presents_queued_ = 0;
    Picture picture_;
    // And what a renderer made anew is told again (renew).
    std::string card_refused_;
    uint32_t anisotropy_ = 1;
    uint8_t gamma_[3][256] = {};
    bool gamma_set_ = false;
    std::vector<float> nowhere_;  // arena_attribute's on a lost device
    uint32_t arena_given_ = 0;    // the most vertices given room for at once
    uint64_t visibility_lost_ = 0;  // tests ended up to this one went with a lost device
    uint32_t next_id_ = 1;
    std::unordered_map<uint32_t, Made> made_;  // live textures and targets by producer-side id
    Kept<std::vector<uint32_t>> codes_[2];  // vertex, fragment: by key
    Kept<vsh::Program> programs_;
    Kept<nv2a::CombinerSetup> setups_;
    std::unique_ptr<Batch> cur_;
    std::unordered_map<std::string, uint64_t> waits_;  // why the game's thread waited for the render thread to be idle
    // The render thread's: what each id became, and the visibility tests
    // ended and not yet answered (by index: the End's number).
    std::vector<uint32_t> real_;
    struct VisibilityDone {
        uint64_t end = 0, samples = 0;
    };
    std::unordered_map<uint32_t, uint64_t> visibility_asked_;
    std::vector<std::pair<uint32_t, VisibilityDone>> done_now_;
    // Between them, under m_.
    mutable std::mutex m_;
    std::condition_variable to_worker_, to_producer_;
    std::deque<std::unique_ptr<Batch>> queue_;
    std::vector<std::unique_ptr<Batch>> spare_;
    uint64_t presents_done_ = 0;
    Posted posted_;
    size_t texels_waiting_ = 0;  // bytes of texels in the batches queued and the one being done
    std::unordered_map<uint32_t, VisibilityDone> visibility_done_;  // by index
    bool busy_ = false, stop_ = false, ended_ = false;
    std::atomic<bool> lost_{false};
    std::string lost_why_;
    bool elsewhere_ = false;
    Costs costs_;
    std::thread worker_;
};

}  // namespace

// The vertex uniforms' vec4s a program reads, a bit each (all of them for
// none, or one that addresses them relatively), the renderer's own two
// (nv2a::kVsScreen, kVsPixels) always: the renderer compares and copies no
// others (its constants_read), so only these need be queued.
std::array<uint64_t, 4> vs_uniforms_read(const vsh::Program* program) {
    std::array<uint64_t, 4> read{};
    bool all = !program;
    if (program)
        for (const vsh::Instruction& in : program->code) {
            const bool reads = (in.uses_a() && in.a.kind == vsh::Src::Const) ||
                               (in.uses_b() && in.b.kind == vsh::Src::Const) ||
                               (in.uses_c() && in.c.kind == vsh::Src::Const);
            if (reads) {
                if (in.relative || in.constant >= nv2a::kVsConstants) all = true;
                else read[in.constant / 64] |= uint64_t(1) << (in.constant % 64);
            }
            if (in.final || all) break;
        }
    if (all) read = {~0ull, ~0ull, ~0ull, ~0ull};
    for (const uint32_t own : {nv2a::kVsScreen, nv2a::kVsPixels}) read[own / 64] |= uint64_t(1) << (own % 64);
    return read;
}

void* render_thread_handle() { return g_render_thread.load(); }

std::unique_ptr<Renderer> make_threaded(std::unique_ptr<Renderer> inner) {
    if (!inner) return inner;
    auto threaded = std::make_unique<ThreadedRenderer>(std::move(inner));
    if (!threaded->start(inner)) {
        qilin::log_error("qilin: the system can't start the render thread: the picture is drawn on the game's (slower)\n");
        return inner;
    }
    return threaded;
}

}  // namespace qilin::gfx
