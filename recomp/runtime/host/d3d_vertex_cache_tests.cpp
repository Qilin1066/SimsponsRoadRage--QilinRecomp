// Exercise the actual internal stream cache, including GPU-deferred frees,
// without a disc or a test-only API in the runtime. This translation unit
// supplies d3d.cpp's symbols in place of the library's copy.
#include "d3d.cpp"

#include <chrono>
#include <fstream>
#include <iterator>

#define REQUIRE(condition)                                                                        \
    do {                                                                                          \
        if (!(condition)) {                                                                       \
            std::fprintf(stderr, "vertex cache line %d: %s\n", __LINE__, #condition);                \
            return 1;                                                                             \
        }                                                                                         \
    } while (0)

int main() {
    using namespace qilin;
    // Texture packs (no GPU needed): damaged and refused PNG files in the
    // load folder are said in the log and leave the game's texture, without
    // stopping the worker; a good one beside them is still read, its
    // pixels as written.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() /
                             ("qilin-pack-robustness-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        gfx::Image good{4, 2, {}};
        for (uint8_t i = 0; i < 32; ++i) good.rgba.push_back(uint8_t(i * 7 + 1));
        const std::string name_good = host::pack_name(4, 2, 1), name_cut = host::pack_name(4, 2, 2), name_empty = host::pack_name(4, 2, 3),
                          name_huge = host::pack_name(4, 2, 4), name_zero = host::pack_name(4, 2, 5);
        REQUIRE(gfx::write_png(utf8_path(dir / name_good), good));
        std::string bytes;
        {
            std::ifstream in(dir / name_good, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        REQUIRE(bytes.size() > 40);
        std::ofstream(dir / name_cut, std::ios::binary) << bytes.substr(0, bytes.size() - 20);  // its pixels cut short
        std::ofstream(dir / name_empty, std::ios::binary).flush();
        std::string huge = bytes, zero = bytes;  // the header's width: 16385, then 0
        huge[16] = 0, huge[17] = 0, huge[18] = 0x40, huge[19] = 0x01;
        zero[16] = zero[17] = zero[18] = zero[19] = 0;
        std::ofstream(dir / name_huge, std::ios::binary) << huge;
        std::ofstream(dir / name_zero, std::ios::binary) << zero;
        {
            host::TexturePacks packs;
            packs.configure(dir, {});
            REQUIRE(packs.update());
            for (const std::string* name : {&name_cut, &name_empty, &name_huge, &name_zero, &name_good}) {
                REQUIRE(packs.has(*name));
                REQUIRE(packs.replacement(*name, false) == nullptr);  // asked for
            }
            packs.wait_idle();
            REQUIRE(!packs.update());
            for (const std::string* name : {&name_cut, &name_empty, &name_huge, &name_zero}) REQUIRE(!packs.ready(*name));
            const host::PackImage* p = packs.replacement(name_good, false);
            REQUIRE(p && p->width == 4 && p->height == 2 && p->levels == 1 && p->pixels.size() == 8);
            REQUIRE(std::memcmp(p->pixels.data(), good.rgba.data(), good.rgba.size()) == 0);
            // Past the memory allowed, one already drawn is let go, and read
            // again when asked for; one not drawn yet is kept.
            packs.keep_at_most(16);
            REQUIRE(!packs.update() && !packs.ready(name_good));
            REQUIRE(packs.replacement(name_good, false) == nullptr);
            packs.wait_idle();
            REQUIRE(!packs.update() && packs.ready(name_good));
            REQUIRE(!packs.update() && packs.replacement(name_good, false) != nullptr);
            // The system short of memory: let go at once whatever the budget, and read again when wanted.
            packs.keep_at_most(size_t{1} << 30), packs.low_memory();
            REQUIRE(!packs.ready(name_good) && packs.replacement(name_good, false) == nullptr);
            packs.wait_idle();
            REQUIRE(!packs.update() && packs.ready(name_good));
        }
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    // A run converted at once is bit for bit each vertex converted alone:
    // floats of every size, both colour orders, the signed and packed kinds.
    {
        std::vector<uint8_t> bytes(64 * 7);
        for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 37 + 11);
        for (uint32_t format : {0x12u, 0x22u, 0x32u, 0x42u, 0x72u, 0x40u, 0x30u, 0x44u, 0x21u, 0x31u, 0x25u, 0x16u}) {
            const uint32_t stride = 28, count = 13;
            std::vector<float> run(count * 4, -7.0f), one(4);
            host::convert_attribute_run(bytes.data() + 3, stride, count, format, run.data());
            for (uint32_t i = 0; i < count; ++i) {
                host::convert_attribute(bytes.data() + 3 + i * stride, format, one.data());
                REQUIRE(std::memcmp(one.data(), &run[i * 4], 16) == 0);
            }
        }
    }
    // Immediate mode: registers written out only when they change give each
    // vertex what copying all sixteen at every position gives it, through
    // values set before Begin, between vertices, for the first time in the
    // middle and after the last vertex, over several batches of any size.
    {
        host::Device t;
        std::array<std::array<float, 4>, 16> now;
        now.fill({0.0f, 0.0f, 0.0f, 1.0f});
        uint32_t seed = 7, written = 0;
        const auto next = [&](uint32_t below) { return (seed = seed * 1664525u + 1013904223u, (seed >> 8) % below); };
        const auto set = [&](uint32_t slot) {
            const std::array<float, 4> value = {float(next(100)), float(next(100)), float(next(100)), float(next(100))};
            now[slot] = value, written |= 1u << slot;
            host::set_immediate_attribute(t, "test", slot, value);
        };
        for (uint32_t batch = 0; batch < 12; ++batch) {
            if (batch) set(1 + batch);  // outside Begin and End: the register alone
            t.immediate_primitive = 5;
            t.immediate_vertices.count = t.immediate_vertices.mask = 0;
            t.immediate_filled.fill(0);
            std::vector<float> expected[16];
            const uint32_t vertices = next(90);
            for (uint32_t i = 0; i < vertices; ++i) {
                for (uint32_t k = next(4); k; --k) set(1 + next(batch < 6 ? 5 : 15));
                set(0);
                for (uint32_t reg = 0; reg < 16; ++reg) expected[reg].insert(expected[reg].end(), now[reg].begin(), now[reg].end());
            }
            const uint32_t mask = vertices ? written : 0;
            set(3);  // after the last vertex: the next batch's
            t.immediate_primitive = 0;
            host::finish_immediate_attributes(t);
            REQUIRE(t.immediate_vertices.count == vertices && t.immediate_vertices.mask == mask);
            for (uint32_t reg = 0; reg < 16; ++reg)
                if (mask & (1u << reg)) REQUIRE(t.immediate_vertices.attr[reg] == expected[reg]);
                else REQUIRE(t.immediate_vertices.attr[reg].empty());
        }
    }
    host::Device d;
    // Memory another thread locked is compared once a frame until the
    // resource there is destroyed and the drawing thread locks a new one.
    {
        host::Device t;
        t.track.page_gen.assign(16, 0);
        const auto since = [&](uint64_t seen) { return host::texture_since(t, 0x2000, 0x1000, seen); };
        host::track_write(t, 0x2000, 0x1000, false, true);
        REQUIRE(since(t.track.gen - 1) == host::Since::EachFrame);
        host::track_write(t, 0x2000, 0x1000, false, false);
        REQUIRE(since(t.track.gen - 1) == host::Since::EachFrame);  // the other thread may still write
        host::track_write(t, 0x2000, 0x1000, true, false);
        REQUIRE(since(t.track.gen - 1) == host::Since::EachFrame);  // freed: anyone's
        host::track_write(t, 0x2000, 0x1000, false, false);
        REQUIRE(since(t.track.gen - 1) == host::Since::Compare && since(t.track.gen) == host::Since::Same);
    }
    // The write events' count past 32 bits (days of locks at a high frame
    // rate): a write after it still says compare, and what was compared
    // after it is still the same.
    {
        host::Device t;
        t.track.page_gen.assign(16, 0);
        t.track.gen = t.track.paged = (uint64_t(1) << 32) - 1;
        const uint64_t compared = t.track.gen;
        host::track_write(t, 0x2000, 0x1000, false, false);
        REQUIRE(t.track.gen > compared && host::texture_since(t, 0x2000, 0x1000, compared) == host::Since::Compare);
        REQUIRE(host::texture_since(t, 0x2000, 0x1000, t.track.gen) == host::Since::Same);
        REQUIRE(host::texture_since(t, 0x5000, 0x1000, t.track.gen) == host::Since::Same);
    }
    gfx::Config config;
    config.width = 64; config.height = 48; config.validation = true;
    std::string error;
    d.renderer = gfx::Renderer::create(config, &error);
    if (!d.renderer) {
        std::printf("Vertex cache test skipped: %s\n", error.c_str());
        const char* required = std::getenv("QILIN_REQUIRE_VULKAN");
        return required && std::string(required) == "1" ? 1 : 77;
    }
    auto ram = std::make_unique<uint8_t[]>(16u << 20);
    rt::Context c{};
    c.mem = ram.get(); c.mem_size = 16u << 20;
    rt::g_ram_aliases = false;
    host::VertexDeclaration decl;
    decl.slots[0] = {0, 0, 0x42, 16};  // FLOAT4 positions
    decl.streams[0].first = 0, decl.streams[0].end = 16, decl.streams[0].attributes = 1;
    decl.attributes = 1;
    auto stream = [&](uint32_t at, uint32_t count) {
        host::Vertices vertices;
        return host::stream_from_arena(c, d, decl, 0, at, at, 16, count, vertices);
    };
    // A run takes room in the arena only when it's drawn again in a later
    // frame than its first: before that it's converted for its draw alone.
    const uint32_t live_at = 0x1000;
    d.swaps = 0;
    REQUIRE(!stream(live_at, 256));
    REQUIRE(!stream(live_at, 256));  // again in the same frame: still not kept
    d.swaps = 1;
    REQUIRE(stream(live_at, 256));
    REQUIRE(d.runs_admitted == 1 && d.runs_turned_away == 2);
    // Fill the real arena with distinct cached runs, as dynamic meshes do,
    // each seen once in an earlier frame; and small runs, seen once too.
    // 1,024 vertices each, overlapping in guest memory: more than the
    // largest arena (2,097,152 vertices) holds.
    const uint32_t small_at = 12u << 20;
    for (uint32_t a = 0x2000; a < (12u << 20); a += 4096) {
        REQUIRE(!stream(a, 1024));
        REQUIRE(!stream(a, 16));
    }
    for (uint32_t draw = 0; draw < 1024; ++draw) REQUIRE(!stream(small_at + draw * 256, 16));
    d.swaps = 2;
    uint32_t at = 0x2000;
    for (; at < (12u << 20) && stream(at, 1024); at += 4096) {}
    REQUIRE(at < (12u << 20) && d.vertex_runs.size() >= 100);
    // What the large runs leave, filled with small ones.
    for (uint32_t a = 0x2000; a < (12u << 20) && stream(a, 16); a += 4096) {}
    for (uint32_t frame = 3; frame < 7; ++frame) {
        d.swaps = frame;
        // A live cached run still works when the arena has no free space.
        REQUIRE(stream(live_at, 256));
        const auto before = d.vertex_pressure_sweeps;
        for (uint32_t draw = 0; draw < 1024; ++draw) {
            REQUIRE(!stream(small_at + draw * 256, 16));
        }
        const auto sweeps = d.vertex_pressure_sweeps - before;
        if (sweeps > 1) {
            std::fprintf(stderr, "vertex cache: %llu full-cache sweeps in one frame\n", static_cast<unsigned long long>(sweeps));
            return 1;
        }
    }
    // By now the idle runs have been freed, but their space must remain
    // unavailable until the GPU submission retires. It is reusable afterwards.
    (void)d.renderer->read_back_buffer();  // submit and wait for its fence
    ++d.swaps;
    REQUIRE(stream(small_at, 16));
    REQUIRE(stream(live_at, 256));
    d.track.page_gen.assign(size_t(c.mem_size >> host::kTrackPageBits), 0);
    // A frame buffer locked a second time with no draw between keeps what
    // the CPU wrote after the first lock.
    {
        const uint32_t surfaces[2] = {0x100, 0x120}, data[2] = {0x100000, 0x110000}, pitch = 256;
        for (int i = 0; i < 2; ++i) {
            host::st(c, surfaces[i], host::kTypeSurface | 1);
            host::st(c, surfaces[i] + 4, data[i]);
            host::st(c, surfaces[i] + 12, host::kFmtLinX8R8G8B8 << 8 | 0x10029);
            host::st(c, surfaces[i] + 16, (pitch / 64 - 1) << 24 | 47u << 12 | 63u);
        }
        d.width = 64, d.height = 48;
        d.frame_buffers = {surfaces[0], surfaces[1]};
        host::g_device = &d;
        const uint32_t back = d.renderer->back_index();
        host::cpu_may_write(c, surfaces[back], false);
        host::st(c, data[back], 0xFF336699);
        host::cpu_may_write(c, surfaces[back], false);
        const uint32_t kept = host::ld(c, data[back]);
        host::g_device = nullptr;
        d.cpu_frames.clear(), d.frame_buffers.clear();
        REQUIRE((kept & 0xFFFFFF) == 0x336699);
    }
    // A drawn texture's memory is looked at again after a write event over
    // it, not after a lock of something else.
    {
        const uint32_t drawn = 0x200000;
        std::memset(ram.get() + drawn, 0x11, 16 * 16 * 4);
        const uint64_t first = host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64).guest;
        host::st(c, drawn, 0x12345678);
        ++d.memory_epoch;
        REQUIRE(host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64).guest == first);
        host::track_write(d, drawn, 16 * 16 * 4, false, false);
        const uint64_t second = host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64).guest;
        REQUIRE(second != first);
        // Freed memory anything may write: after any lock, and each frame.
        host::track_write(d, drawn, 16 * 16 * 4, true, false);
        (void)host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64);
        host::st(c, drawn, 0x9ABCDEF0);
        REQUIRE(host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64).guest == second);
        ++d.memory_epoch;
        REQUIRE(host::texture_target(c, d, drawn, 16, 16, host::kFmtLinA8R8G8B8, 64).guest != second);
    }
    // Textures not drawn lately leave the cache: soon when their memory was
    // written since, else much later; one still drawn stays.
    {
        const uint32_t places[3] = {0x300000, 0x310000, 0x320000};
        gfx::TextureData t;
        t.width = t.height = 1, t.levels = 1;
        t.rgba.assign(4, 255);
        for (uint32_t i = 0; i < 3; ++i) {
            auto& e = d.textures_front.get(d.textures, i + 1);
            e.id = d.renderer->create_texture(t);
            e.data = places[i], e.used = d.swaps, e.seen = d.track.gen;
            e.texels.assign(64, 0);
        }
        host::track_write(d, places[0], 64, true, false);
        d.swaps += host::kStaleTextureSwaps;
        host::sweep_textures(d);
        REQUIRE(d.textures.size() == 3);
        ++d.swaps;
        d.textures[3].used = d.swaps;
        host::sweep_textures(d);
        REQUIRE(d.textures.size() == 2 && !d.textures.contains(1));
        REQUIRE(!d.textures_front.find(d.textures, 1));
        d.swaps += host::kIdleTextureSwaps;
        host::sweep_textures(d);
        REQUIRE(d.textures.size() == 1 && d.textures.contains(3));
    }
    std::puts("Direct3D memory: a second frame-buffer lock keeps the first's pixels; targets compared by their own writes; idle textures freed");
    std::puts("Vertex arena: runs admitted on a later frame; full: bounded sweeps, live runs retained, deferred space reused");
    return 0;
}
