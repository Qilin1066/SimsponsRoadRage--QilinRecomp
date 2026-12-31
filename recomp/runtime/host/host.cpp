#include "host.hpp"
#include "build_line.hpp"
#include "clock.hpp"
#include "stop_notice.hpp"
#include "strf.hpp"
#include "log.hpp"

#include <atomic>
#include <chrono>
#include <initializer_list>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>
#include <span>
#if defined(QILIN_IOS)
#include "ios.hpp"
#endif

namespace qilin::host {
namespace {

constexpr KernelExport kExports[] = {
#include "kernel_exports.inc"
#include "kernel_exports_alpha.inc"
};

struct Hle {
    const char* name;
    HleFn fn;
};
// Looked up on every call from lifted code to a native function: hashed,
// not a tree (nothing iterates it in order).
std::unordered_map<uint32_t, Hle>& registry() {
    static std::unordered_map<uint32_t, Hle> r = [] {
        std::unordered_map<uint32_t, Hle> m;
        m.reserve(1024);
        return m;
    }();
    return r;
}
std::vector<Region>& regions() {
    static std::vector<Region> r;
    return r;
}
thread_local rt::Context* g_current = nullptr;
std::atomic<void (*)()> g_at_stop{nullptr};

}  // namespace

const KernelExport* kernel_export(uint32_t ordinal) {
    const auto it = std::ranges::lower_bound(kExports, ordinal, {}, &KernelExport::ordinal);
    return it != std::end(kExports) && it->ordinal == ordinal ? &*it : nullptr;
}

void register_hle(uint32_t guest_addr, const char* name, HleFn fn) { registry()[guest_addr] = {name, fn}; }

namespace {
struct MmioReg {
    const char* name;
    MmioRead read;
};
std::map<uint32_t, MmioReg>& mmio() {
    static std::map<uint32_t, MmioReg> r;
    return r;
}
}  // namespace
void register_mmio_read(uint32_t addr, const char* name, MmioRead fn) { mmio()[addr] = {name, fn}; }
size_t hle_count() { return registry().size(); }

uint32_t arg(const rt::Context& c, int i) {
    const rt::Mem m{c.mem, c.mem_size};
    return rt::ld32(m, c.esp + 4u + 4u * uint32_t(i), 0);
}

void ret(rt::Context& c, uint32_t eax, uint32_t arg_bytes) {
    const rt::Mem m{c.mem, c.mem_size};
    c.ret_to = rt::ld32(m, c.esp, 0);
    c.esp += 4u + arg_bytes;
    c.eax = eax;
}

// Physical addresses are 28 bits on the Xbox (D3D masks resource addresses to
// them), so contiguous memory stays below 256 MB whatever the RAM size.
uint32_t contiguous(uint32_t bytes, uint32_t lowest, uint32_t highest, uint32_t align, uint32_t protect, bool report_failure) {
    VirtualMemory& v = vm();
    const uint32_t a = std::max<uint32_t>(align, VirtualMemory::kPage);
    uint32_t at = physical_room((uint64_t(bytes) + VirtualMemory::kPage - 1) & ~uint64_t(VirtualMemory::kPage - 1))
                      ? v.reserve(0, bytes, protect, true, a & (a - 1) ? VirtualMemory::kPage : a, lowest & 0x0FFFFFFFu,
                                  std::min<uint32_t>(highest, kPhysicalLimit - 1))
                      : 0;
    if (at) v.commit(at, v.region_size(at), protect);
    else if (report_failure && bytes) out_of_memory("contiguous memory", bytes);  // (0 bytes gets 0, as from the kernel: not a lack of memory)
    return at;
}

// The title gets 0 or STATUS_NO_MEMORY, as from the Xbox's own kernel, and
// many titles don't check (they don't run out on the hardware): said on the
// console, with what's in use, since what follows may be a fault elsewhere.
void out_of_memory(const char* what, uint32_t bytes) {
    const VirtualMemory& v = vm();
    qilin::log_out("qilin_run: %s: no room for %u bytes (%llu KB of contiguous memory, %llu KB of virtual memory committed, of %u KB)\n", what, bytes,
                static_cast<unsigned long long>(v.reserved_bytes() / 1024),
                static_cast<unsigned long long>(virtual_memory().committed_bytes() / 1024), (v.hi() - v.lo()) / 1024);
    std::fflush(stdout);
}

bool physical_room(uint64_t bytes) {
    const VirtualMemory& v = vm();
    return v.reserved_bytes() + virtual_memory().committed_bytes() + bytes <= uint64_t(v.hi() - v.lo());
}

void VirtualMemory::init(uint8_t* ram, uint32_t lo, uint32_t hi, bool host_backed) {
    ram_ = ram;
    lo_ = lo;
    hi_ = hi;
    host_backed_ = host_backed;
    regions_.clear();
    used_.clear();
    reserved_ = committed_ = 0;
}

uint32_t VirtualMemory::reserve(uint32_t base, uint32_t size, uint32_t protect, bool top_down, uint32_t align, uint32_t lowest,
                               uint32_t highest) {
    if (!size || hi_ <= lo_ || !align || (align & (align - 1))) return 0;
    // A fixed base is rounded down to 64 KB, and the reservation still covers
    // every page of [base, base + size): 0x51001 + 0x1000 is 0x50000..0x53000.
    const uint64_t first = base ? base & ~(kGranularity - 1) : 0;
    const uint64_t end = (uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1);
    const uint64_t bytes = base ? end - first : end;
    if (bytes > uint64_t(hi_) - lo_) return 0;
    const uint64_t lim_lo = std::max<uint64_t>(lo_, lowest), lim_hi = std::min<uint64_t>(hi_, uint64_t(highest) + 1);
    if (lim_hi <= lim_lo || bytes > lim_hi - lim_lo) return 0;
    uint64_t at = 0;
    bool found = false;
    if (base) {
        at = first;
        const auto next = used_.upper_bound(uint32_t(at));
        found = at >= lim_lo && at + bytes <= lim_hi && (next == used_.end() || next->first >= at + bytes) &&
                (next == used_.begin() || std::prev(next)->second <= at);
    } else if (!top_down) {
        // The lowest place, at the alignment asked for (a smaller one than
        // 64 KB leaves no 64 KB gap), in the gap before each extent in use
        // and after the last.
        uint64_t gap = lim_lo;
        const auto fits = [&](uint64_t end_of_gap) {
            at = (gap + align - 1) & ~uint64_t(align - 1);
            return at + bytes <= std::min(end_of_gap, lim_hi);
        };
        for (auto it = used_.begin(); it != used_.end() && !found; ++it)
            if (!(found = fits(it->first))) gap = std::max<uint64_t>(gap, it->second);
        found = found || fits(lim_hi);
    } else {
        // The highest: the gap after each extent, from the last, and before the first.
        uint64_t gap = lim_hi;
        const auto fits = [&](uint64_t start_of_gap) {
            if (gap < bytes) return false;
            at = (gap - bytes) & ~uint64_t(align - 1);
            return at >= std::max(start_of_gap, lim_lo);
        };
        for (auto it = used_.rbegin(); it != used_.rend() && !found; ++it)
            if (!(found = fits(it->second))) gap = std::min<uint64_t>(gap, it->first);
        found = found || fits(lim_lo);
    }
    if (!found) return 0;
    regions_[uint32_t(at)] = Region{uint32_t(bytes), protect, std::vector<uint32_t>(size_t(bytes / kPage), 0)};
    reserved_ += bytes;
    // Joined to the extents it touches.
    uint32_t from = uint32_t(at), to = uint32_t(at + bytes);
    auto next = used_.upper_bound(from);
    if (next != used_.end() && next->first == to) to = next->second, next = used_.erase(next);
    if (next != used_.begin() && std::prev(next)->second == from) std::prev(next)->second = to;
    else used_.emplace_hint(next, from, to);
    return uint32_t(at);
}

const std::pair<const uint32_t, VirtualMemory::Region>* VirtualMemory::find(uint32_t addr) const {
    auto it = regions_.upper_bound(addr);
    if (it == regions_.begin()) return nullptr;
    --it;
    return addr - it->first < it->second.size ? &*it : nullptr;
}

bool VirtualMemory::commit(uint32_t base, uint32_t size, uint32_t protect) {
    if (!size) return false;
    const uint32_t first = base & ~(kPage - 1);
    const uint64_t end = (uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1);
    const auto* r = find(first);
    if (!r || end > uint64_t(r->first) + r->second.size || end == first) return false;
    auto& pages = const_cast<Region&>(r->second).page_protect;
    if (host_backed_) commit_guest_pages(first, uint32_t(end - first));
    for (uint64_t a = first; a < end; a += kPage) {
        uint32_t& p = pages[size_t((a - r->first) / kPage)];
        if (!p) std::memset(ram_ + a, 0, kPage), committed_ += kPage;
        p = protect ? protect : 4;
    }
    return true;
}

bool VirtualMemory::decommit(uint32_t base, uint32_t size) {
    const uint32_t first = base & ~(kPage - 1);
    const auto* r = find(first);
    if (!r || (!size && base != r->first)) return false;  // size 0: the whole reservation, from its base only
    const uint64_t end = size ?(uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1) : uint64_t(r->first) + r->second.size;
    if (end > uint64_t(r->first) + r->second.size) return false;
    auto& pages = const_cast<Region&>(r->second).page_protect;
    for (uint64_t a = first; a < end; a += kPage)
        if (std::exchange(pages[size_t((a - r->first) / kPage)], 0u)) committed_ -= kPage;
    if (host_backed_) free_guest_pages(first, uint32_t(end - first));
    return true;
}

bool VirtualMemory::release(uint32_t base) {
    const auto it = regions_.find(base);
    if (it == regions_.end()) return false;
    if (host_backed_) free_guest_pages(base, it->second.size);
    const uint32_t end = base + it->second.size;
    for (const uint32_t p : it->second.page_protect) committed_ -= p ? kPage : 0;
    reserved_ -= it->second.size;
    regions_.erase(it);
    // Out of the extent it was in: what is left on either side.
    const auto in = std::prev(used_.upper_bound(base));
    const uint32_t in_end = in->second;
    if (in->first == base) used_.erase(in);
    else in->second = base;
    if (end < in_end) used_[end] = in_end;
    return true;
}

uint64_t VirtualMemory::uncommitted_bytes(uint32_t base, uint32_t size) const {
    const uint32_t first = base & ~(kPage - 1);
    const uint64_t end = (uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1);
    const auto* r = find(first);
    if (!r || end > uint64_t(r->first) + r->second.size) return 0;
    uint64_t n = 0;
    for (uint64_t a = first; a < end; a += kPage) n += r->second.page_protect[size_t((a - r->first) / kPage)] ? 0 : kPage;
    return n;
}

uint32_t VirtualMemory::region_size(uint32_t base) const {
    const auto it = regions_.find(base);
    return it == regions_.end() ? 0 : it->second.size;
}

std::optional<VirtualMemory::Info> VirtualMemory::query(uint32_t addr) const {
    if (addr < lo_ || addr >= hi_) return std::nullopt;
    const uint32_t page = addr & ~(kPage - 1);
    if (const auto* r = find(page)) {
        const auto& pages = r->second.page_protect;
        size_t k = (page - r->first) / kPage;
        const uint32_t p = pages[k];
        size_t e = k;
        while (e < pages.size() && (pages[e] != 0) == (p != 0) && (!p || pages[e] == p)) ++e;
        return Info{page, r->first, r->second.protect, uint32_t((e - k) * kPage), p ? kMemCommit : kMemReserve, p, kMemPrivate};
    }
    // Free: up to the next reservation or the end of the range.
    const auto next = regions_.upper_bound(page);
    const uint32_t end = next == regions_.end() ? hi_ : next->first;
    return Info{page, 0, 0, end - page, kMemFree, 1, 0};  // PAGE_NOACCESS
}

VirtualMemory& vm() {
    static VirtualMemory v;
    return v;
}
VirtualMemory& virtual_memory() {
    static VirtualMemory v;
    return v;
}

namespace {
MemoryMap g_map{kRetailRamMb << 20};
bool g_describe_with_road_rage_symbols = false;
}
const MemoryMap& memory_map() { return g_map; }
void set_memory_map(MemoryMap m) { g_map = m; }

void set_regions(std::vector<Region> r, bool use_road_rage_symbols) {
    regions() = std::move(r);
    g_describe_with_road_rage_symbols = use_road_rage_symbols;
}
void set_current(rt::Context* c) { g_current = c; }
namespace {
void stop_notice(const char* why) {
    // The files the game wrote, closed, and the save history's copies still
    // queued, written: a save the game has just begun rewriting is otherwise
    // lost with its copy (kernel_io.cpp's Closer).
    finish_file_work();
    // (Once: the action itself, or another thread meanwhile, may stop too.)
    if (const auto action = g_at_stop.exchange(nullptr)) action();
    show_stop_reason(why);
}
}  // namespace

void at_stop(void (*action)()) {
    g_at_stop.store(action);
    g_stop_notice.store(action ? stop_notice : nullptr);
}
rt::Context* current_context() { return g_current; }

namespace {
// The XDK library symbols XbSymbolDatabase found in this build when it was
// lifted, then those game.hpp identifies by reading them (which the
// database lacks), found by their byte patterns: gen::kXdkSymbols. A deque:
// the tests' tables grow while pointers into them are held.
struct BuildTables {
    std::deque<XdkSymbol> symbols;
    std::deque<std::string> names;  // the tests' made-up symbols' names
    std::vector<BuildAddress> addresses;
    bool test = false;
};
BuildTables& build_tables() {
    static BuildTables t;
    return t;
}
}  // namespace

void set_build_tables(std::vector<XdkSymbol> symbols, std::vector<BuildAddress> addresses) {
    BuildTables& t = build_tables();
    t.symbols.assign(symbols.begin(), symbols.end());
    t.addresses = std::move(addresses);
    t.test = false;
}

void use_test_build_tables() {
    BuildTables& t = build_tables();
    // D3D's variables, which the replacements read and write: where the
    // pinned build has them, inside the tests' guest memory.
    t.symbols = {
        {0x001788C0, "D3D8", "D3D_g_DeferredTextureState"}, {0x00178AC0, "D3D8", "D3D_g_RenderState"},
        {0x00178C94, "D3D8", "D3D_g_ComplexRenderState"},   {0x001786B0, "D3D8", "D3D_g_pDevice"},
        {0x001786C0, "D3D8", "D3D_g_Stream"},               {0x001B021C, "XAPILIB", "g_DeviceType_Gamepad"},
    };
    t.names.clear();
    t.addresses.clear();
    t.test = true;
}

uint32_t find_build_address(std::string_view name) {
    BuildTables& t = build_tables();
    for (const BuildAddress& a : t.addresses)
        if (a.name == name) return a.address;
    if (t.test) {
        t.addresses.push_back({std::string(name), 0x00F80000u + 16u * uint32_t(t.addresses.size())});
        return t.addresses.back().address;
    }
    return 0;
}

uint32_t build_address(std::string_view name) {
    if (const uint32_t a = find_build_address(name)) return a;
    static std::string why;
    why = strf("the lift didn't record where this build has %.*s (gen/build.cpp): lift the game again with this qilin",
               int(name.size()), name.data());
    rt::trap(0, why.c_str());
}

const XdkSymbol* xdk_symbol(uint32_t a) {
    for (const XdkSymbol& s : build_tables().symbols)
        if (s.address == a) return &s;
    return nullptr;
}
const XdkSymbol* xdk_symbol(std::string_view name, bool made_up) {
    BuildTables& t = build_tables();
    for (const XdkSymbol& s : t.symbols)
        if (name == s.name) return &s;
    if (t.test && made_up) {
        const std::string& kept = t.names.emplace_back(name);
        t.symbols.push_back({0x00F00000u + 16u * uint32_t(t.names.size() - 1), "TEST", kept.c_str()});
        return &t.symbols.back();
    }
    return nullptr;
}

namespace {
std::atomic<uint64_t> g_frames_shown{0};
}
uint64_t frames_shown() { return g_frames_shown.load(std::memory_order_relaxed); }
void frame_shown() { g_frames_shown.fetch_add(1, std::memory_order_relaxed); }

int xdk_ret_bytes(std::string_view name) {
    struct Pops {
        const char* name;
        int bytes;
    };
    static constexpr Pops kPops[] = {
        {"", -1},
#include "xdk_ret_bytes.inc"
    };
    for (const Pops& p : kPops)
        if (name == p.name) return p.bytes;
    return -1;
}

std::string describe(uint32_t a) {
    if (a >= 0x80000000u && a < 0x80001000u) {
        const KernelExport* e = kernel_export(a & 0xFFFu);
        return e ? strf("kernel %s (ordinal %u)", e->name, unsigned(e->ordinal)) : strf("kernel ordinal %u", a & 0xFFFu);
    }
    if (g_describe_with_road_rage_symbols)
        if (const XdkSymbol* s = xdk_symbol(a)) return strf("%s %s (%08X)", s->library, s->name, a);
    for (const Region& r : regions())
        if (a >= r.lo && a < r.hi) return strf("%s code at %08X", r.name.c_str(), a);
    return strf("%08X", a);
}

}  // namespace qilin::host

namespace qilin::rt {

namespace {
// QILIN_TRACE_HLE=1 logs every replacement call: caller, arguments, result.
bool trace_hle() {
    static const bool trace = [] {
        const char* v = std::getenv("QILIN_TRACE_HLE");
        return v && *v && *v != '0';
    }();
    return trace;
}
}  // namespace

void call_unlifted(Context& c, uint32_t target) {
    // The replacement by a small direct-mapped cache before the hash map
    // (GBTGhoulies' 0.51.0: thousands of calls a frame, the Direct3D state,
    // textures and draws, made the look-up 3.5% of its game thread). The
    // map's nodes stay where they are as it grows, and a registration again
    // at an address writes the same node.
    struct Cached {
        uint32_t target = 0;
        const host::Hle* hle = nullptr;
    };
    thread_local Cached cache[1024];
    Cached& slot = cache[(target * 0x9E3779B1u) >> 22];
    const host::Hle* hle = slot.target == target ? slot.hle : nullptr;
    if (!hle) {
        const auto& r = host::registry();
        if (const auto it = r.find(target); it != r.end()) hle = &it->second, slot = {target, hle};
    }
    if (hle) {
        if (trace_hle()) [[unlikely]] {
            const Mem m{c.mem, c.mem_size};
            qilin::log_error("hle %08X %s(%08X %08X %08X %08X %08X %08X)", ld32(m, c.esp, 0), hle->name,
                         host::arg(c, 0), host::arg(c, 1), host::arg(c, 2), host::arg(c, 3), host::arg(c, 4), host::arg(c, 5));
            hle->fn(c);
            qilin::log_error(" = %08X\n", c.eax);
            return;
        }
        hle->fn(c);
        return;
    }
    const Mem m{c.mem, c.mem_size};
    const uint32_t caller = c.esp + 4 <= c.mem_size ? ld32(m, c.esp, 0) : 0;
    static std::string why;
    why = strf("no replacement for %s, called from %08X", host::describe(target).c_str(), caller);
    trap(target, why.c_str());
}

uint32_t mmio_read32(uint32_t addr, uint32_t at) {
    const auto it = host::mmio().find(addr);
    if (it == host::mmio().end() || !it->second.read) {
        static std::string why;
        why = strf("read of device register %08X, which isn't modelled", addr);
        trap(at, why.c_str());
    }
    return it->second.read();
}

void mmio_write32(uint32_t addr, uint32_t value, uint32_t at) {
    (void)value;
    static std::string why;
    why = strf("write to device register %08X, which isn't modelled", addr);
    trap(at, why.c_str());
}

[[noreturn]] void trap(uint32_t guest_addr, const char* why) {
    std::fflush(stdout);
    say_build_line(stderr);
    qilin::log_error("qilin: stopped at %08X: %s\n", guest_addr, why);
    if (const Context* c = host::g_current) {
        qilin::log_error("  eax %08X ecx %08X edx %08X ebx %08X esp %08X ebp %08X esi %08X edi %08X\n", c->eax,
                     c->ecx, c->edx, c->ebx, c->esp, c->ebp, c->esi, c->edi);
        // Which guest thread was running (the KPCR's CurrentThread, its
        // ETHREAD's UniqueThread): the number the log's "thread N started"
        // lines give it. Read by hand, as a checked access could stop again.
        const auto word = [c](uint32_t a, uint32_t& v) {
            if (!c->mem || uint64_t(a) + 4 > c->mem_size) return false;
            std::memcpy(&v, c->mem + a, 4);
            return true;
        };
        uint32_t thread = 0, id = 0;
        if (c->fs_base && word(c->fs_base + 0x28, thread) && thread && word(thread + 0x12C, id) && id)
            qilin::log_error("  on guest thread %u\n", id);
    }
    std::fflush(stderr);
#if defined(QILIN_IOS)
    // Shown too: nobody sees an app's output (the log has the rest).
    platform::ios::show_fatal(strf("The game reached something this port doesn't do yet (at %08X): %s", guest_addr, why).c_str());
#endif
    host::finish_file_work();  // (without a window too, where there's no notice)
    notify_stop(strf("The game stopped at %08X: %s", guest_addr, why).c_str());
    std::_Exit(3);  // other guest threads may be blocked: no static destructors
}

}  // namespace qilin::rt

namespace qilin::host {
namespace {
std::vector<void (*)(rt::Context&)>& idle_hooks() {
    static std::vector<void (*)(rt::Context&)> v;
    return v;
}
}  // namespace

void add_idle_hook(void (*hook)(rt::Context&)) { idle_hooks().push_back(hook); }

void idle(rt::Context& c) {
    static auto last = clock::now();
    const auto now = clock::now();
    if (now - last < std::chrono::milliseconds(16)) return;
    last = now;
    for (auto hook : idle_hooks()) hook(c);
}

}  // namespace qilin::host
