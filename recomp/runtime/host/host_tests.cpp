// Tests for the runtime's host side; no game files needed.
#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>
#include <vector>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <random>
#include <span>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <cstdarg>
#include <cstdio>
#include <string>

#if !defined(_WIN32)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef near  // (names used below)
#undef far
#endif

#include <SDL3/SDL.h>

#include "audio_out.hpp"
#include "car_steps.hpp"
#include "clock.hpp"
#include "crypto.hpp"
#include "dds_read.hpp"
#include "disc_order.hpp"
#include "earlier_saves.hpp"
#include "log.hpp"
#include "path.hpp"
#include "sched.hpp"
#include "start_up.hpp"
#include "short_memory.hpp"
#include "surface_memory.hpp"
#include "texcoord_routes.hpp"
#include "stop_notice.hpp"
#include "strf.hpp"
#include "time.hpp"
#include "build_line.hpp"
#include "flat_shape.hpp"
#include "host.hpp"
#include "held_save.hpp"
#include "input.hpp"
#include "frame_share.hpp"
#include "hud_placement.hpp"
#include "mods.hpp"
#include "found_files.hpp"
#include "road_rage_pages.hpp"
#include "multisample_scale.hpp"
#include "rcf_archive.hpp"
#include "road_rage_extras.hpp"
#include "scene_motion.hpp"
#include "test_crash.hpp"
#include "texture_packs.hpp"
#include "xapi_startup.hpp"

using namespace qilin;

namespace {
int failures = 0;
#define CHECK(cond)                                                                      \
    do {                                                                                 \
        host::test::at_check(__LINE__, #cond);                                           \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                                  \
        }                                                                                \
    } while (0)

// A guest with 1 MB of RAM for the I/O manager's tests: a bump allocator for
// strings and structures, and stdcall calls into the kernel replacements.
struct Guest {
    std::unique_ptr<uint8_t[]> ram = std::make_unique<uint8_t[]>(0x100000);
    rt::Context c{};
    uint32_t next = 0x1000;
    Guest() {
        std::memset(ram.get(), 0, 0x100000);
        c.mem = ram.get();
        c.mem_size = 0x100000;
    }
    uint32_t alloc(uint32_t n) {
        const uint32_t at = next;
        next = (next + n + 15) & ~15u;
        return at;
    }
    uint32_t u32(uint32_t a) const {
        uint32_t v;
        std::memcpy(&v, ram.get() + a, 4);
        return v;
    }
    void put32(uint32_t a, uint32_t v) { std::memcpy(ram.get() + a, &v, 4); }
    uint32_t bytes(const void* p, uint32_t n) {
        const uint32_t at = alloc(n);
        std::memcpy(ram.get() + at, p, n);
        return at;
    }
    uint32_t object_string(const std::string& s) {  // Length, MaximumLength, Buffer
        const uint32_t buf = bytes(s.c_str(), uint32_t(s.size() + 1)), str = alloc(8);
        const uint16_t len = uint16_t(s.size()), max = uint16_t(s.size() + 1);
        std::memcpy(ram.get() + str, &len, 2);
        std::memcpy(ram.get() + str + 2, &max, 2);
        put32(str + 4, buf);
        return str;
    }
    uint32_t attributes(const std::string& name, uint32_t root = 0) {  // OBJECT_ATTRIBUTES
        const uint32_t oa = alloc(12);
        put32(oa, root);
        put32(oa + 4, object_string(name));
        put32(oa + 8, 0x40);  // OBJ_CASE_INSENSITIVE
        return oa;
    }
    uint32_t call_xdk(const char* fn, std::initializer_list<uint32_t> args) {
        const auto* symbol = host::xdk_symbol(fn);
        CHECK(symbol != nullptr);
        if (!symbol) return UINT32_MAX;
        c.esp = 0xF0000 - 4 * uint32_t(args.size() + 1);
        put32(c.esp, 0x5555);
        uint32_t k = 4;
        for (uint32_t a : args) put32(c.esp + (k += 4) - 4, a);
        rt::call_unlifted(c, symbol->address);
        CHECK(c.ret_to == 0x5555 && c.esp == 0xF0000);
        return c.eax;
    }
    uint32_t call(const char* fn, std::initializer_list<uint32_t> args) {
        const host::KernelExport* e = host::kernel_export(std::string_view(fn));
        c.esp = 0xF0000 - 4 * uint32_t(args.size() + 1);
        put32(c.esp, 0x5555);
        uint32_t k = 4;
        for (uint32_t a : args) put32(c.esp + (k += 4) - 4, a);
        rt::call_unlifted(c, host::kernel_addr(e->ordinal));
        CHECK(c.ret_to == 0x5555 && c.esp == 0xF0000);  // stdcall: every argument popped
        return c.eax;
    }
};

// A folder of this run's own under the system's temporary one, for the
// tests' scratch files: two runs at once (several build folders, ctest -j)
// shared fixed names there and removed each other's files mid-test.
// Removed, with what the tests left in it, as main ends.
const std::filesystem::path& scratch() {
    static const std::filesystem::path folder = [] {
        std::random_device random;
        auto f = std::filesystem::temp_directory_path() / strf("qilin_host_tests-%08x%08x", unsigned(random()), unsigned(random()));
        std::filesystem::create_directories(f);
        return f;
    }();
    return folder;
}

uint32_t g_seen = 0;
std::vector<uint32_t> g_io_completion;
// XAudioCalculatePitch (DSOUND 0x18183E, stdcall, one argument): lifted in
// the game, so absent here; the DirectSound test below creates buffers, which
// ask it for their pitch. 4096 x log2(rate / 48000), as the library computes it.
void fake_calculate_pitch(rt::Context& c) {
    const double rate = double(host::arg(c, 0));
    host::ret(c, uint32_t(int32_t(std::lround(4096.0 * std::log2(rate / 48000.0)))), 4);
}
void fake_create_file(rt::Context& c) {  // stdcall, two arguments: returns their sum
    g_seen = host::arg(c, 0) + host::arg(c, 1);
    host::ret(c, g_seen, 8);
}

// By the real clock, in a run of its own (--real-time: the other tests turn
// virtual time on, for good): while a thread's file is being read off the
// processor, the game's others run, and the reader comes back by itself.
int real_time_tests() {
    host::use_test_build_tables();
    host::register_kernel();
    Guest g;
    const host::MemoryMap map{uint32_t(g.c.mem_size)};
    host::set_memory_map(map);
    host::vm().init(g.ram.get(), 0x10000, 0x80000);
    host::init_main_thread(g.c, map.kpcr(), map.kthread(), map.stack_top(), 0x10000, 0);
    static std::atomic<int> ran{0};
    host::sched::init_main(g.c, map.kthread(), [](rt::Context&, uint32_t, std::initializer_list<uint32_t>) { ++ran; });
    const uint32_t out = g.alloc(4);
    CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, 0x12340000, 0, 0, 0, 0}) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(ran == 0);  // one processor, and this thread has it
#if defined(_WIN32)
    // The clock's thread sleeps between its looks, a millisecond apart: with
    // the C++ library's own timed wait it kept a core of the computer busy
    // (fine_condition.hpp).
    const auto worked = [] {
        FILETIME made, gone, kernel, user;
        GetProcessTimes(GetCurrentProcess(), &made, &gone, &kernel, &user);
        const auto ms = [](FILETIME t) { return ((int64_t(t.dwHighDateTime) << 32) | int64_t(t.dwLowDateTime)) / 10000; };
        return ms(kernel) + ms(user);
    };
    const int64_t before = worked();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const int64_t busy = worked() - before;
    if (busy > 300) std::printf("the clock's thread worked %lld ms in a second\n", static_cast<long long>(busy));
    CHECK(busy <= 300);
#endif
    int seen = -1;
    host::sched::off_processor([&] {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ran && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        seen = ran;
    });
    CHECK(seen == 1);
    CHECK(ran == 1);
    // The clock's thread rests while no guest thread has the processor, not a
    // look each millisecond; KeTickCount is right as soon as one has it again,
    // and goes on.
    {
        const uint32_t ticks = g.alloc(4);
        host::sched::set_data_export(156, ticks);  // KeTickCount
        const auto now = [] { return std::chrono::steady_clock::now(); };
        host::sched::sleep_until(now() + std::chrono::milliseconds(30));
        uint64_t looked = 0;
        for (int tries = 0; tries < 3 && !(looked >= 1 && looked <= 30); ++tries) {  // (a busy computer can spoil one; a clock that looks each millisecond fails them all)
            const uint32_t first = g.u32(ticks);
            const auto from = now();
            const uint64_t looks = host::sched::clock_looks();
            host::sched::sleep_until(from + std::chrono::milliseconds(400));
            looked = host::sched::clock_looks() - looks;
            CHECK(g.u32(ticks) - first >= 399);
        }
        if (!(looked >= 1 && looked <= 30)) std::printf("the clock's thread looked %llu times in 400 ms\n", static_cast<unsigned long long>(looked));
        CHECK(looked >= 1 && looked <= 30);  // (400 before)
        const uint32_t held = g.u32(ticks);
        for (int k = 0; k < 1000 && g.u32(ticks) - held < 20; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(g.u32(ticks) - held >= 20);  // this thread has the processor: the ticks go on by themselves
    }
    // A thread that polls with zero waits, nobody else ready, rests between its looks (it had a core to itself); one
    // that works between them doesn't; and once another thread has run it looks again at once.
    {
        const uint32_t zero = g.alloc(8);
        const auto now = [] { return std::chrono::steady_clock::now(); };
        const auto looks_in = [&](std::chrono::milliseconds time, uint32_t work) {
            const auto end = now() + time;
            unsigned looks = 0;
            for (; now() < end; ++looks) {
                g.c.ebx += work;
                CHECK(g.call("KeDelayExecutionThread", {1, 0, zero}) == 0);
            }
            return looks;
        };
        const unsigned polled = looks_in(std::chrono::milliseconds(300), 0), worked_at = looks_in(std::chrono::milliseconds(300), 1);
        if (polled * 4 > worked_at) std::printf("polling: %u looks in 300 ms, working %u\n", polled, worked_at);
        CHECK(polled > 50 && polled * 4 < worked_at);
        // (A second guest thread runs for a millisecond now and then: a look comes as soon as it is done.)
        static std::atomic<int64_t> ended{0};
        static std::atomic<int> turns{0};
        static const auto steady = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        host::sched::init_main_call_for_tests([](rt::Context&, uint32_t, std::initializer_list<uint32_t>) {
            for (int k = 0; k < 40; ++k) {
                host::sched::sleep_until(std::chrono::steady_clock::now() + std::chrono::microseconds(7300));
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                ended = steady();
                ++turns;
            }
        });
        CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, 0x12340000, 0, 0, 0, 0}) == 0);
        std::vector<int64_t> late;
        const auto give_up = now() + std::chrono::seconds(20);
        for (int seen_turns = 0; turns < 40 && now() < give_up;) {
            CHECK(g.call("KeDelayExecutionThread", {1, 0, zero}) == 0);
            if (turns != seen_turns) seen_turns = turns, late.push_back(steady() - ended);
        }
        std::ranges::sort(late);
        CHECK(late.size() >= 30);
        if (!late.empty() && late[late.size() / 2] >= 500) std::printf("polling: a look %lld us after the other thread\n", static_cast<long long>(late[late.size() / 2]));
        CHECK(!late.empty() && late[late.size() / 2] < 500);
        // Boosted by what it waited for, it stood above the other thread, which was ready, and polled until its quantum
        // ended, 20 ms: a poller gives way.
        static uint32_t event = 0;
        static std::vector<int64_t> away;
        event = g.alloc(16);
        g.put32(event, 1);  // a synchronization event, not set
        turns = 0;
        host::sched::init_main_call_for_tests([](rt::Context&, uint32_t, std::initializer_list<uint32_t>) {
            for (int k = 0; k < 20; ++k) {
                host::sched::sleep_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(2));
                host::sched::set_event(event, 1);
                const int64_t from = steady();
                host::sched::yield_ready();  // (the waiter, boosted, runs)
                away.push_back(steady() - from);
                ++turns;
            }
        });
        CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, 0x12340000, 0, 0, 0, 0}) == 0);
        for (int k = 0; k < 20; ++k) {
            CHECK(g.call("KeWaitForSingleObject", {event, 0, 0, 0, 0}) == 0);
            for (const auto end = now() + std::chrono::seconds(2); turns <= k && now() < end;) g.call("KeDelayExecutionThread", {1, 0, zero});
        }
        CHECK(turns == 20);
        std::ranges::sort(away);
        if (away[away.size() / 2] >= 8000) std::printf("polling: a ready thread waited %lld us\n", static_cast<long long>(away[away.size() / 2]));
        CHECK(away[away.size() / 2] < 8000);
    }
#if defined(_WIN32)
    // A graphics driver sends the window a message from the render thread and
    // waits for its answer, the game's thread keeps the processor waiting for
    // that thread, and the window's thread waits for the processor: it answers
    // from there. (The game stood still for good: the full screen, issue 8.)
    {
        static HWND window = nullptr;
        static std::atomic<int> answered{-1};
        window = CreateWindowExW(0, L"STATIC", L"window", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        CHECK(window != nullptr);
        host::sched::init_main_call_for_tests([](rt::Context&, uint32_t, std::initializer_list<uint32_t>) {
            std::thread([] {
                int length = 0;
                for (int k = 0; k < 3; ++k) {
                    DWORD_PTR said = 0;
                    if (SendMessageTimeoutW(window, WM_GETTEXTLENGTH, 0, 0, SMTO_NORMAL, 3000, &said)) length += int(said);
                }
                answered = length;
            }).join();
        });
        CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, 0x12340000, 0, 0, 0, 0}) == 0);
        const auto from = std::chrono::steady_clock::now();
        while (answered < 0 && std::chrono::steady_clock::now() - from < std::chrono::seconds(20))
            host::sched::sleep_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
        if (answered != 18 || took >= 2000) std::printf("the window's messages: %d answered in %lld ms\n", answered / 6, static_cast<long long>(took));
        CHECK(answered == 18 && took < 2000);
        DestroyWindow(window);
    }
#endif
    if (!failures) std::printf("real-time scheduler tests passed\n");
    std::fflush(stdout);
    std::_Exit(failures != 0);  // (the clock's thread is still running)
}
}  // namespace

// The program main's test below runs: it ends by an exception on a thread of
// its own, which report_crashes says something about on every system.
[[noreturn]] void end_on_a_thread() {
#if defined(_WIN32)
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);  // no error report for a test's own end
#endif
    host::report_crashes();
    std::thread([] { throw std::bad_alloc(); }).join();
    std::_Exit(0);  // not reached
}

int main(int argc, char** argv) {
    host::test::tell_crashes();
    if (argc > 1 && std::string_view(argv[1]) == "--fall") {  // (this program again: see below)
#if defined(_WIN32)
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // meant to fall: no box of Windows', and no wait for its report
#endif
        if (argc > 2) host::keep_crash_report(argv[2]);
        const volatile uintptr_t nowhere = 16;
        CHECK(nowhere == 16);
        *reinterpret_cast<volatile int*>(nowhere) = 1;
        std::_Exit(0);
    }
    if (argc > 1 && std::string_view(argv[1]) == "--real-time") return real_time_tests();
    if (argc > 1 && std::string_view(argv[1]) == "--end-on-a-thread") end_on_a_thread();
    if (argc > 1 && std::string_view(argv[1]) == "--failed-check") {  // (this program again: see below)
        host::use_test_build_tables();
        host::register_kernel();
        Guest g;
        host::note_guest_message("a check failed");
        g.call("DbgBreakPoint", {});
        std::_Exit(0);
    }
#if !defined(QILIN_TEST_ASAN)  // (which reports falls itself)
    // A fall of this program names the check it had come to (test_crash.hpp).
    {
#if defined(_WIN32)
        std::FILE* const f = _popen((std::string("\"\"") + argv[0] + "\" --fall 2>&1\"").c_str(), "r");
#else
        std::FILE* const f = popen((std::string("'") + argv[0] + "' --fall 2>&1").c_str(), "r");
#endif
        std::string said;
        char part[256];
        while (f && std::fgets(part, sizeof part, f)) said += part;
        // Its report is kept for the next start, which takes it once.
        namespace fs = std::filesystem;
        const fs::path folder = fs::temp_directory_path() / ("qilin-crash-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(folder);
        CHECK(host::take_crash_report(folder).empty());
#if defined(_WIN32)
        (void)std::system((std::string("\"\"") + argv[0] + "\" --fall \"" + folder.string() + "\" >NUL 2>&1\"").c_str());
#else
        [[maybe_unused]] const int fell = std::system((std::string("'") + argv[0] + "' --fall '" + folder.string() + "' >/dev/null 2>&1").c_str());
#endif
        CHECK(host::take_crash_report(folder) == "crash-report.txt" && host::take_crash_report(folder).empty());
        {
            std::ifstream kept(folder / "crash-report.txt");
            const std::string report((std::istreambuf_iterator<char>(kept)), {});
            CHECK(report.find("crashed: ") != std::string::npos);
        }
        fs::remove_all(folder);
#if defined(_WIN32)
        CHECK(f && _pclose(f) != 0);
        CHECK(said.find("exception C0000005 on the tests' own thread") != std::string::npos);
#else
        CHECK(f && pclose(f) != 0);
#endif
        CHECK(said.find("the test fell at or after its checks in lines ") != std::string::npos && said.find(": nowhere == 16") != std::string::npos);
    }
#endif
    // The game's own failed check (DbgBreakPoint) stops the run with its caller and its last message.
    {
#if defined(_WIN32)
        std::FILE* const f = _popen((std::string("\"\"") + argv[0] + "\" --failed-check 2>&1\"").c_str(), "r");
#else
        std::FILE* const f = popen((std::string("\"") + argv[0] + "\" --failed-check 2>&1").c_str(), "r");
#endif
        CHECK(f != nullptr);
        std::string text;
        char buf[256];
        while (f && std::fgets(buf, sizeof buf, f)) text += buf;
#if defined(_WIN32)
        if (f) _pclose(f);
#else
        if (f) pclose(f);
#endif
        CHECK(text.find("called from 00005555); its last message: a check failed") != std::string::npos);
    }
    // No memory on a thread that isn't the program's first ends it with a
    // reason (on Windows the terminate handler belongs to one thread alone).
    {
#if defined(_WIN32)
        std::FILE* f = _popen((std::string("\"\"") + argv[0] + "\" --end-on-a-thread 2>&1\"").c_str(), "r");
#else
        std::FILE* f = popen((std::string("\"") + argv[0] + "\" --end-on-a-thread 2>&1").c_str(), "r");
#endif
        CHECK(f != nullptr);
        std::string text;
        char buf[256];
        while (f && std::fgets(buf, sizeof buf, f)) text += buf;
#if defined(_WIN32)
        if (f) CHECK(_pclose(f) != 0);
#else
        if (f) CHECK(pclose(f) != 0);
#endif
        const size_t said = text.find("qilin: stopped by an exception nobody caught: ");
        CHECK(said != std::string::npos && text.find("no memory left", said) != std::string::npos);
        CHECK(text.find("qilin: stopped", said + 1) == std::string::npos);  // once
    }
    {   // An allocation refused: tried again with the reserve given back; what is only made ahead fails at once.
        const std::new_handler before = std::get_new_handler();
        host::watch_memory();
        const std::new_handler refused = std::get_new_handler();
        const auto throws = [&] {
            try {
                refused();
                return false;
            } catch (const std::bad_alloc&) {
                return true;
            }
        };
        CHECK(refused != nullptr);
        if (refused) {
            {
                const host::MayFail ahead;
                CHECK(throws());
            }
            CHECK(!throws());
        }
        std::set_new_handler(before);
    }
    // No lifted build here: the replacements find made-up addresses for what they look up.
    host::use_test_build_tables();
    // The build's line (build_line.hpp), the log's first: the game, the
    // project's version, the system and processor; made by the first call.
    {
        host::announce_build("Test Game");
        const std::string line = std::string("Test Game QilinRecomp ") + QILIN_VERSION + " (" + qilin::kBuildSystem + " " +
                                 qilin::kBuildProcessor + ")";
        CHECK(qilin::g_build_line == line && qilin::g_build_line_size == line.size());
        CHECK(!line.contains("unknown"));
        host::announce_build("Another Game");
        CHECK(qilin::g_build_line == line);
    }
    // What the cars' update multiplies by a factor once an update leaves as much
    // after the same time however short the updates are, and the console's own
    // updates (8 ms, 8.5) are left exactly as they were.
    {
        namespace steps = host::car_steps;
        for (const float factor : {0.85f, 0.985f}) {
            CHECK(steps::decay(factor, 0.008f) == factor && steps::decay(factor, 0.0085f) == factor && steps::decay(factor, 0.0f) == factor);
            const float console = std::pow(factor, 25.0f);  // 0.2 s
            for (const int updates : {40, 50, 100, 200}) {
                float left = 1.0f;
                for (int i = 0; i < updates; ++i) left *= steps::decay(factor, 0.2f / float(updates));
                CHECK(std::fabs(left - console) < 1e-4f);
            }
        }
        CHECK(steps::share(0.004f) == 0.5f && steps::share(0.0085f) == 1.0f && steps::share(0.0f) == 1.0f);
        // A traffic car closing on another: halved in a 16 ms frame, and as much in four of 4 ms.
        CHECK(steps::following(10.0f, 5.0f, 16) == 5.0f && steps::following(10.0f, -1.0f, 4) == -1.0f && steps::following(0.0f, 0.0f, 4) == 0.0f);
        float speed = 10.0f;
        for (int i = 0; i < 4; ++i) speed = steps::following(speed, speed * 0.5f, 4);
        CHECK(std::fabs(speed - 5.0f) < 1e-4f);
        // A skid mark gets as many pieces in a second whatever the frame rate,
        // and one every frame at the console's; a clock put back doesn't stop it.
        for (const int hz : {120, 240, 480}) {
            uint32_t pieces = 0, last = 0, before = 0;
            for (int i = 1; i <= hz; ++i) {
                const uint32_t now = uint32_t(i * 1000 / hz);
                if (steps::mark_due(now, last, now - before)) ++pieces, last = now;
                before = now;
            }
            CHECK(pieces >= 58 && pieces <= 64);
        }
        // The driver's spring, pulled by the car's way in a frame: over the same
        // hump it is stretched as far at 240 frames a second as at the console's rate.
        const auto bob = [](int hz) {
            const auto ground = [](double t) { return t < 0.5 ? 0.0 : 0.3 * (1.0 - std::cos(8.0 * (t - 0.5))); };
            double at = 0.0, pace = 0.0, most = 0.0;
            for (int i = 1; i <= hz; ++i) {
                const double step = 1.0 / hz, way = ground(i * step) - ground((i - 1) * step);
                const double missing = hz > 60 ? 1.0 / 60.0 / step - 1.0 : 0.0;
                pace += (150.0 * (way * (1.0 + missing) - at) - 8.0 * pace) * step;
                at += pace * step;
                most = std::max(most, std::fabs(at));
            }
            return most;
        };
        CHECK(std::fabs(bob(240) / bob(60) - 1.0) < 0.1);
        CHECK(steps::way_missing(15) == 0.0f && steps::way_missing(17) == 0.0f && steps::way_missing(0) == 0.0f && std::fabs(steps::way_missing(4) - 3.1708f) < 1e-3f);
        CHECK(steps::mark_due(100, 85, 15) && steps::mark_due(100, 100, 16) && steps::mark_due(4, 90000, 4) && !steps::mark_due(100, 92, 8));
        // An emitter by the game's own rule (past 1 the sum is emitted, rounded,
        // and the rest dropped) gives as many particles whatever the frame rate.
        const auto emitted = [](float rate, int hz) {
            float sum = 0.0f;
            int particles = 0;
            for (int i = 1, before = 0; i <= 10 * hz; ++i) {
                const int now = int(int64_t(i) * 1000 / hz), step = now - before;
                before = now;
                sum += steps::particles_due(rate * float(step) / 1000.0f, uint32_t(now), uint32_t(step));
                if (sum > 1.0f) particles += int(std::lround(sum)), sum = 0.0f;
            }
            return float(particles) / 10.0f;
        };
        for (const int hz : {72, 90, 120, 144, 240, 480}) {
            CHECK(std::fabs(emitted(105.0f, hz) - 120.0f) < 2.0f);
            CHECK(std::fabs(emitted(375.0f, hz) - 360.0f) < 6.0f);
            CHECK(std::fabs(emitted(20.0f, hz) - 15.0f) < 6.0f);
        }
        // A knocked object slowed to 0.8 a frame, or that several times over,
        // glides as far whatever the frame rate; one stopped stays stopped.
        const auto glide = [](int hz, float factor) {
            float going = 10.0f, way = 0.0f;
            for (int i = 1, before = 0; i <= 2 * hz; ++i) {
                const int now = int(int64_t(i) * 1000 / hz), step = now - before;
                before = now;
                way += going * float(step) / 1000.0f;
                const float after = going * factor;
                going = after * steps::slowed_too_much(going, after, uint32_t(step));
            }
            return way;
        };
        for (const float factor : {0.8f, 0.8f * 0.8f, 0.9f})
            for (const int hz : {72, 120, 144, 240, 480}) CHECK(std::fabs(glide(hz, factor) / glide(60, factor) - 1.0f) < 0.25f);
        CHECK(steps::slowed_too_much(5.0f, 4.0f, 16) == 1.0f && steps::slowed_too_much(5.0f, 4.0f, 15) == 1.0f && steps::slowed_too_much(5.0f, 4.0f, 0) == 1.0f);
        CHECK(steps::slowed_too_much(0.0f, 0.0f, 4) == 1.0f && steps::slowed_too_much(5.0f, 0.0f, 4) == 1.0f && steps::slowed_too_much(5.0f, 5.0f, 4) == 1.0f);
        CHECK(std::fabs(-4.0f * steps::slowed_too_much(-5.0f, -4.0f, 8) + 5.0f * std::sqrt(0.8f)) < 1e-5f);
        // A body turning slowly turns as fast however short the updates are, by
        // the game's own rule (none at a squared length of 1e-7 or less) and the hook.
        const auto turned = [](float spin, float update) {
            float angle = 0.0f;
            for (int i = 0; i < int(std::lround(1.0f / update)); ++i) {
                const float turn = spin * update;
                if (turn * turn > 1e-7f) angle += turn;
                else if (const auto made = steps::small_turn({0.0f, turn, 0.0f}, update)) angle += 2.0f * std::asin((*made)[2]);
            }
            return angle;
        };
        for (const float spin : {0.05f, 0.07f, 0.2f})
            for (const float update : {0.008f, 0.007f, 0.005f, 0.004f, 0.002f}) CHECK(std::fabs(turned(spin, update) / spin - 1.0f) < 0.01f);
        for (const float update : {0.008f, 0.005f, 0.004f, 0.002f}) CHECK(turned(0.035f, update) == 0.0f);
        CHECK(!steps::small_turn({1.0f, 0.0f, 0.0f}, 0.0085f) && !steps::small_turn({1.0f, 0.0f, 0.0f}, 0.0f) && !steps::small_turn({0.0f, 0.0f, 0.0f}, 0.004f));
        // The ground's box reaches deeper than anything falls between two tests
        // (at the game's top speed, 139 m/s); a box that has a height keeps it.
        CHECK(steps::ground_depth(0.0f) == steps::kGroundDepth && steps::kGroundDepth > 139.0f * 0.0085f && steps::ground_depth(5e8f) == 5e8f);
        // Ten speeds noted go back 80 ms, on the console's updates and on shorter ones.
        for (const float update : {0.0085f, 0.008f, 0.0075f, 0.007f, 0.006f, 0.005f, 0.004f, 0.002f}) {
            float since = 0.0f;
            int noted = 0;
            const int updates = int(std::lround(8.0f / update));
            for (int i = 0; i < updates; ++i) noted += steps::sample_due(since, update);
            CHECK(update >= 0.008f ? noted == updates : std::abs(noted - 1000) <= 1);
        }
        // What keeps 0.2 a frame comes as near in as long, whatever the frame rate.
        const auto aim = [](int step) {
            float at = 10.0f;
            for (int i = 0; i < 48 / step; ++i) at = 0.2f * steps::eased_from(at, 2.0f, 0.2f, uint32_t(step)) + 0.8f * 2.0f;
            return at;
        };
        for (const int step : {2, 4, 6, 8, 12}) CHECK(std::fabs(aim(step) - aim(16)) < 1e-4f);
        CHECK(steps::eased_from(5.0f, 1.0f, 0.2f, 15) == 5.0f && steps::eased_from(5.0f, 1.0f, 0.2f, 0) == 5.0f);
        // The chase camera stays as far behind a car as in the console's updates of
        // 8 ms, at an even speed and as the car speeds up and brakes, and is as
        // quick when its target jumps; by its own short steps it was further behind.
        for (const double pace : {0.1, 0.2, 0.3}) {  // a camera's, by 16 ms
            const auto drive = [&](int ms, bool shared, bool jump, auto&& seen) {
                steps::Spring s{};
                double was = 0.0, going = 0.0, car = 0.0;
                for (int now = 1; now <= 4000; ++now) {
                    going = std::clamp(going + (now < 2500 ? 0.04 : -0.08), 0.0, 80.0);  // m/s, by the ms
                    car += jump ? 0.0 : going / 1000.0;
                    if (now % ms) continue;
                    const double target = jump && now > 1000 ? 5.0 : car, t = pace * ms / 16.0;
                    const auto part = shared ? steps::spring_share(s, target, target - was, t, float(ms) / 1000.0f) : std::nullopt;
                    CHECK(part.has_value() == (shared && ms < 8));
                    s = part ? *part : steps::spring_step(s, target, t);
                    was = target;
                    if (now % 56 == 0) seen(target - s.at);
                }
            };
            for (const bool jump : {false, true}) {
                std::vector<double> console;
                drive(8, true, jump, [&](double behind) { console.push_back(behind); });
                for (const int ms : {1, 2, 4, 7}) {
                    double worst = 0.0, worst_own = 0.0;
                    size_t i = 0, j = 0;
                    drive(ms, true, jump, [&](double behind) { worst = std::max(worst, std::fabs(behind - console[i++])); });
                    drive(ms, false, jump, [&](double behind) { worst_own = std::max(worst_own, std::fabs(behind - console[j++])); });
                    // A jump of 5 m is seen within an update of when
                    // the console sees it, and no more is asked of it.
                    CHECK(jump ? worst < 5.0 * 0.4 * pace + (ms == 7 ? 5.0 * 0.3 * pace : 0.0) : worst < 0.001 && worst_own > 0.05);
                    CHECK(i == console.size());
                }
            }
        }
        CHECK(!steps::spring_share({1.0, 1.0}, 0.0, 0.0, 0.1, 0.0085f) && !steps::spring_share({1.0, 1.0}, 0.0, 0.0, 0.0, 0.004f));
        CHECK(steps::particles_due(1.75f, 1000, 16) == 1.75f && steps::particles_due(1.75f, 1000, 15) == 1.75f && steps::particles_due(0.0f, 1000, 0) == 0.0f);
    }
    // Destination texture stages select source UV sets independently of TEXn.
    {
        const auto identity = host::TexcoordRoutes::make(2, {0, 1, 2, 3});
        const auto swapped = host::TexcoordRoutes::make(2, {1, 0, 2, 3});
        constexpr uint32_t fvf = 0x202 | (1u << 18);  // set 0 has two components, set 1 has three
        CHECK(identity.invalid_stage == 4 && identity.key_delta() == 0);
        CHECK(identity.width(fvf, 0) == 2 && identity.width(fvf, 1) == 3);
        CHECK(swapped.invalid_stage == 4 && swapped.key_delta() != identity.key_delta());
        CHECK(swapped.width(fvf, 0) == 3 && swapped.width(fvf, 1) == 2);
        const auto reused = host::TexcoordRoutes::make(1, {0, 0, 2, 3});
        CHECK(reused.source[0] == 0 && reused.source[1] == 0 && reused.source[2] == host::TexcoordRoutes::absent);
        CHECK(reused.width(0x102 | (3u << 16), 1) == 1 && reused.key_delta() != 0);
        CHECK(host::TexcoordRoutes::make(2, {7, 1, 2, 3}).invalid_stage == 0);
        CHECK(host::TexcoordRoutes::make(2, {0x10000, 1, 2, 3}).invalid_stage == 0);
        CHECK(host::TexcoordRoutes::make(1, {0, 1, 0x10000, 3}).invalid_stage == 4);
    }
    // Padded render surfaces track every pixel without consuming row padding.
    {
        const host::SurfaceMemory padded{17, 3, 128, true};
        CHECK(padded.bytes() == 324 && padded.fits(64, 388) && !padded.fits(64, 387));
        std::vector<uint8_t> pixels(324, 0xCC), expected;
        for (uint32_t row = 0; row < 3; ++row)
            for (uint32_t column = 0; column < 68; ++column) {
                const uint8_t value = uint8_t(row * 68 + column);
                pixels[row * 128 + column] = value;
                expected.push_back(value);
            }
        const auto read_pixels = [&] {
            std::vector<uint8_t> result;
            padded.rows(pixels.data(), [&](const uint8_t* row, size_t count) { result.insert(result.end(), row, row + count); });
            return result;
        };
        CHECK(read_pixels() == expected);
        pixels[100] ^= 0xFF;  // padding is not a CPU pixel update
        CHECK(read_pixels() == expected);
        pixels[323] ^= 0xFF;  // the final pixel was beyond the old tightly packed span
        CHECK(read_pixels() != expected);
        const host::SurfaceMemory tightly_packed{17, 3, 68, true}, swizzled{16, 4, 0, false};
        CHECK(tightly_packed.bytes() == 204 && tightly_packed.fits(0, 204));
        CHECK(swizzled.bytes() == 256 && swizzled.fits(0, 256));
        CHECK((!host::SurfaceMemory{17, 3, 64, true}.fits(0, 1024)));
        CHECK((!host::SurfaceMemory{0, 3, 64, true}.fits(0, UINT64_MAX)));
        CHECK((!host::SurfaceMemory{0x40000000, 1, 0, false}.fits(0, UINT64_MAX)));
    }
    // NT time arithmetic (time.hpp): relative and absolute due times, the
    // extremes saturating, a periodic timer's missed expirations run together.
    {
        namespace t = host::time;
        CHECK(t::interval_ticks(-7, 100) == 7);
        CHECK(t::interval_ticks(INT64_MIN, 100) == (uint64_t{1} << 63));
        CHECK(t::interval_ticks(99, 100) == 0);   // an absolute time already past
        CHECK(t::interval_ticks(107, 100) == 7);  // and one to come
        CHECK(t::add(UINT64_MAX - 1, 10) == UINT64_MAX);
        const auto now = t::Clock::time_point{} + std::chrono::seconds(1);
        CHECK(t::deadline(now, 0) == now);
        CHECK(t::deadline(now, 10) == now + std::chrono::nanoseconds(1000));
        CHECK(t::deadline(now, uint64_t{1} << 63) == t::Clock::time_point::max());
        CHECK(t::deadline(t::Clock::time_point::max() - std::chrono::nanoseconds(50), 1) == t::Clock::time_point::max());
        CHECK(t::next_period(100, 100, 1550) == 1600);  // the phase kept, 14 missed run together
        CHECK(t::next_period(100, 100, 100) == 200);
        CHECK(t::next_period(100, 100, 50) == 100);
        CHECK(t::next_period(UINT64_MAX - 10, 100, UINT64_MAX - 5) == UINT64_MAX);
    }
    // fist, fistp and cvtss2si against their definition (guest.hpp takes the
    // host's own conversions on x86-64): the ranges' edges, halves, NaNs,
    // infinities, denormals and a spread of magnitudes, in every mode.
    {
        std::vector<double> values = {0.0, 0x1p-1074, 0.5, 1.5, 2.5, 0x1.fffffffffffffp-2, 32766.5, 32767.0, 32767.4, 32767.5, 32768.0, 32768.5,
                                      32769.0, 65536.0, 2147483646.5, 2147483647.0, 2147483647.4, 2147483647.5, 2147483648.0, 2147483648.5,
                                      2147483649.0, 4294967296.0, 0x1p52, 0x1p52 + 1, 0x1p53, 0x1.fffffffffffffp62, 0x1p63, 0x1p64, 1e300,
                                      std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()};
        uint64_t seed = 0x9E3779B97F4A7C15ull;
        for (int k = 0; k < 4000; ++k) {
            seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
            values.push_back(std::ldexp(double(seed >> 11), int(seed & 63) - 54));
        }
        const auto rounded = [](uint32_t mode, double a) {
            return mode == 0 ? std::nearbyint(a) : mode == 1 ? std::floor(a) : mode == 2 ? std::ceil(a) : std::trunc(a);
        };
        bool same = true;
        for (const double magnitude : values)
            for (const double a : {magnitude, -magnitude}) {
                for (uint32_t mode = 0; mode < 4; ++mode) {
                    const uint32_t cw = 0x027F | mode << 10;
                    const double r = rounded(mode, a);
                    same = same && rt::fist16(cw, a) == (r >= -32768.0 && r <= 32767.0 ? uint16_t(int16_t(r)) : uint16_t(0x8000));
                    same = same && rt::fist32(cw, a) == (r >= -0x1p31 && r < 0x1p31 ? uint32_t(int32_t(r)) : 0x80000000u);
                    same = same && rt::fist64(cw, a) == (r >= -0x1p63 && r < 0x1p63 ? uint64_t(int64_t(r)) : 1ull << 63);
                }
                const float f = float(a);
                const float r = std::nearbyint(f);
                same = same && rt::cvt_f32_i32(f) == (r >= -0x1p31f && r < 0x1p31f ? uint32_t(int32_t(r)) : 0x80000000u);
            }
        CHECK(same);
    }
    // The player's time zone from a system that only says its offset at a
    // moment (time.hpp), 2026's rules.
    {
        namespace t = host::time;
        using namespace std::chrono;
        const auto at = [](year_month_day day, int64_t second) { return int64_t(sys_seconds(sys_days(day)).time_since_epoch().count()) + second; };
        const int64_t summer = at(2026y / July / 1, 0), winter = at(2026y / December / 22, 0);
        const auto between = [](int64_t from, int64_t to, int32_t inside, int32_t outside) {
            return [=](int64_t when) { return when >= from && when < to ? inside : outside; };
        };
        // London: the last Sundays of March and October, 01:00 UTC.
        const auto london = between(at(2026y / March / 29, 3600), at(2026y / October / 25, 3600), 3600, 0);
        const t::Zone uk{0, 0, -60, {10, 5, 0, 2}, {3, 5, 0, 1}};
        CHECK(t::zone_from_offsets(london, summer) == uk && t::zone_from_offsets(london, winter) == uk);
        // New York: the second Sunday of March and the first of November, 02:00 local.
        const auto york = between(at(2026y / March / 8, 7 * 3600), at(2026y / November / 1, 6 * 3600), -4 * 3600, -5 * 3600);
        CHECK((t::zone_from_offsets(york, winter) == t::Zone{300, 0, -60, {11, 1, 0, 2}, {3, 2, 0, 2}}));
        // Sydney, south of the equator: daylight saving over the new year.
        const auto sydney = between(at(2026y / April / 4, 16 * 3600), at(2026y / October / 3, 16 * 3600), 10 * 3600, 11 * 3600);
        CHECK((t::zone_from_offsets(sydney, winter) == t::Zone{-600, 0, -60, {4, 1, 0, 3}, {10, 1, 0, 2}}));
        // India, no change, and a half hour; a year of four changes: the offset now.
        CHECK((t::zone_from_offsets([](int64_t) { return 19800; }, summer) == t::Zone{-330, 0, 0, {}, {}}));
        const auto four = [&](int64_t when) { return (when / 86400 / 80) % 2 ? 3600 : 0; };
        CHECK(t::zone_from_offsets(four, summer).standard == t::ZoneDate{});
        CHECK((t::zone_date(2026y / February / 28, 1) == t::ZoneDate{2, 5, 6, 1}));
    }
    // KeSetTimer on a guest KTIMER, without the scheduler's clock thread: an
    // absolute due time (a system time) becomes the interrupt clock's, and
    // INT64_MIN neither wraps nor stops.
    {
        Guest guest;
        const uint32_t timer = guest.alloc(0x28);
        const uint64_t before = host::sched::interrupt_time();
        const int64_t due = host::clock::system_time() + 10000000;  // a second from now
        CHECK(host::sched::set_timer(guest.c, timer, due, 0, 0) == 0);
        const uint64_t stored = uint64_t(guest.u32(timer + 0x10)) | (uint64_t(guest.u32(timer + 0x14)) << 32);
        CHECK(stored >= before && stored <= host::sched::interrupt_time() + 10000000);
        CHECK(guest.ram[timer + 3] == 1);  // inserted
        CHECK(host::sched::cancel_timer(guest.c, timer));
        CHECK(guest.ram[timer + 3] == 0 && !host::sched::cancel_timer(guest.c, timer));
        CHECK(host::sched::set_timer(guest.c, timer, INT64_MIN, 0, 0) == 0);
        CHECK(host::sched::cancel_timer(guest.c, timer));
    }

    // The kernel export table: names, argument sizes, data exports, fastcall.
    const host::KernelExport* e = host::kernel_export(190);
    CHECK(e && std::string(e->name) == "NtCreateFile" && e->arg_bytes == 36 && !e->data);
    e = host::kernel_export(156);
    CHECK(e && std::string(e->name) == "KeTickCount" && e->data);
    e = host::kernel_export(160);
    CHECK(e && std::string(e->name) == "KfRaiseIrql" && e->fastcall);
    CHECK(host::kernel_export(0) == nullptr && host::kernel_export(4000) == nullptr);
    // The alpha kernel's own, after them, and its counter, whose one function gives the frequency too.
    e = host::kernel_export(1180);
    CHECK(e && e->data);
    e = host::kernel_export(1122);
    CHECK(e && e->arg_bytes == 4 && !e->data);
    CHECK(host::describe(host::kernel_addr(190)) == "kernel NtCreateFile (ordinal 190)");
    // qilin_run --press: scripted controller presses.
    {
        std::string why;
        CHECK(host::set_input_script("2300:start/10,2700:a+up,10:rt/1,20:lu+rl/30", &why));
        CHECK(!host::set_input_script("2300:jump", &why) && why.find("jump") != std::string::npos);
        CHECK(!host::set_input_script("start", &why));
        CHECK(!host::set_input_script("5:a/0", &why));
        CHECK(!host::set_input_script("5:", &why));
        CHECK(!host::set_input_script("5:a,", &why) && !why.empty());
        CHECK(!host::set_input_script("5:a+/2", &why) && !why.empty());
        CHECK(!host::set_input_script("5:unknown", nullptr));
        CHECK(host::set_input_script("5:a+up/2", &why) && why.empty());
        CHECK(host::set_input_script("", &why));  // none: no scripted controller
    }
    host::set_regions({{0x11000, 0x14A840, "game"}}, true);
    CHECK(host::describe(0x12345) == "game code at 00012345");
    host::set_regions({{0x150000, 0x160000, "XDK"}}, false);
    CHECK(host::describe(0x15B0C0) == "XDK code at 0015B0C0");
    host::set_regions({{0x11000, 0x14A840, "game"}}, true);

    // A registered replacement runs through rt::call_unlifted with stdcall
    // conventions: arguments from the stack, ret pops them and the return address.
    auto ram = std::make_unique<uint8_t[]>(0x10000);
    rt::Context c{};
    c.mem = ram.get();
    c.mem_size = 0x10000;
    c.esp = 0x8000 - 12;
    const uint32_t frame[3] = {0x1234u, 40u, 2u};  // return address, then the arguments
    std::memcpy(ram.get() + c.esp, frame, sizeof frame);
    host::register_hle(host::kernel_addr(190), "NtCreateFile", fake_create_file);
    CHECK(host::hle_count() == 1);
    rt::call_unlifted(c, host::kernel_addr(190));
    CHECK(g_seen == 42 && c.eax == 42 && c.ret_to == 0x1234u && c.esp == 0x8000);

    {  // disc_order.hpp: what the game opened first is read ahead first, from run to run
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / strf("qilin-disc-order-%u", unsigned(std::random_device{}()));
        const fs::path disc = root / "disc", list = root / "disc-order.txt";
        std::error_code ec;
        fs::create_directories(root, ec);
        host::DiscOrder order;
        order.opened(disc / "a", disc);
        order.keep();  // (no list: nothing kept)
        CHECK(!fs::exists(list));
        order.begin(list);
        for (const char* f : {"Levels/L2.rcf", "levels/l2.RCF", "menu.rcf"}) order.opened(disc / f, disc);
        order.keep();
        using Names = std::vector<std::string>;
        CHECK((host::DiscOrder::read(list) == Names{"levels/l2.rcf", "menu.rcf"}));
        order.begin(list);  // another run: its own first, then the earlier one's
        order.keep();
        CHECK((host::DiscOrder::read(list) == Names{"levels/l2.rcf", "menu.rcf"}));
        for (const char* f : {"intro", "menu.rcf"}) order.opened(disc / f, disc);
        order.keep();
        const Names names = host::DiscOrder::read(list);
        CHECK((names == Names{"intro", "menu.rcf", "levels/l2.rcf"}));
        std::vector<fs::path> files{disc / "z", disc / "MENU.rcf", disc / "b", disc / "Levels" / "L2.rcf"};
        CHECK(host::DiscOrder::arrange(files, disc, names) == 2);  // (as many as the list has)
        CHECK((files == std::vector<fs::path>{disc / "MENU.rcf", disc / "Levels" / "L2.rcf", disc / "b", disc / "z"}));
        fs::remove_all(root, ec);
    }
    // The earlier save picked in the menu, put back as the game starts; what was there goes into the history.
    {
        namespace fs = std::filesystem;
        const fs::path root = scratch() / "qilin_host_tests_earlier";
        std::error_code ec;
        fs::remove_all(root, ec);
        const fs::path name = fs::path("UDATA") / "4541000d" / "1" / "game.sav";
        const fs::path save = root / "partition1" / name, history = root / "save-history" / "partition1" / name;
        fs::create_directories(save.parent_path());
        fs::create_directories(history);
        std::ofstream(save, std::ios::binary) << "new";
        std::ofstream(history / "1.bin", std::ios::binary) << "old";
        fs::last_write_time(history / "1.bin", fs::file_time_type::clock::now() - std::chrono::hours(2));
        const auto list = platform::earlier_saves(root);
        CHECK(list.size() == 1 && platform::ask_restore(root, list.at(0)));
        host::register_kernel_io({root, root});
        const auto bytes_of = [](const fs::path& p) {
            std::ifstream in(p, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        CHECK(bytes_of(save) == "old" && bytes_of(history / "1.bin") == "new" && bytes_of(history / "2.bin") == "old");
        CHECK(qilin::saves::unread_saves().take_note().contains(" is back as it was until 20"));  // (told on the screen)
        CHECK(!platform::restore_asked(root));
        host::register_kernel_io({root, root});
        CHECK(bytes_of(save) == "old");
        fs::remove_all(root, ec);
    }

    // Hardware-only media verification is available only after executable
    // validation. Its no-argument ABI must preserve the caller's stack/registers.
    {
        Guest g;
        constexpr uint32_t media_helper = 0x12673E;
        const auto before = host::hle_count();
        CHECK(!host::register_xapi_mounted_disc(media_helper, false));
        CHECK(!host::register_xapi_mounted_disc(0, true));
        CHECK(host::hle_count() == before);
        CHECK(host::register_xapi_mounted_disc(media_helper, true));
        CHECK(host::hle_count() == before + 1);
        g.c.esp = 0xF0000 - 4;
        g.put32(g.c.esp, 0x5555);
        g.put32(0xF0000, 0xAABBCCDD);  // first caller-owned stack word
        g.c.eax = 0xC0000010;
        g.c.ebx = 0x12345678; g.c.ebp = 0x23456789;
        g.c.esi = 0x3456789A; g.c.edi = 0x456789AB;
        rt::call_unlifted(g.c, media_helper);
        CHECK(g.c.eax == 0 && g.c.ret_to == 0x5555 && g.c.esp == 0xF0000);
        CHECK(g.u32(0xF0000) == 0xAABBCCDD);
        CHECK(g.c.ebx == 0x12345678 && g.c.ebp == 0x23456789);
        CHECK(g.c.esi == 0x3456789A && g.c.edi == 0x456789AB);
    }

    // Virtual memory: 64 KB reservations, committed pages zeroed, queries.
    host::VirtualMemory v;
    auto vram = std::make_unique<uint8_t[]>(0x100000);
    std::memset(vram.get(), 0xAB, 0x100000);
    v.init(vram.get(), 0x10000, 0x100000);
    const uint32_t r1 = v.reserve(0, 0x3000, 4, false), r2 = v.reserve(0, 0x1000, 4, false), r3 = v.reserve(0, 0x1000, 4, true);
    CHECK(r1 == 0x10000 && r2 == 0x20000 && r3 == 0xFF000 - 0xF000);  // granularity 64 KB; top down from the end
    CHECK(v.reserve(0x20000, 0x1000, 4, false) == 0);                 // taken
    CHECK(v.commit(r1 + 0x1800, 0x10, 4) && vram[r1 + 0x1000] == 0 && vram[r1] == 0xAB);  // only the touched page, zeroed
    auto q = v.query(r1 + 0x1004);
    CHECK(q && q->base == r1 + 0x1000 && q->size == 0x1000 && q->state == host::VirtualMemory::kMemCommit && q->allocation_base == r1);
    q = v.query(r1);
    CHECK(q && q->state == host::VirtualMemory::kMemReserve && q->size == 0x1000);
    q = v.query(0x30000);
    CHECK(q && q->state == host::VirtualMemory::kMemFree && q->size == r3 - 0x30000);
    CHECK(!v.commit(r1 + 0x2000, 0x2000, 4));  // runs past the reservation
    CHECK(v.committed_bytes() == 0x1000 && v.reserved_bytes() == 0x5000);
    vram[r1 + 0x1000] = 7;
    CHECK(v.decommit(r1 + 0x1000, 0x1000) && v.commit(r1 + 0x1000, 1, 4) && vram[r1 + 0x1000] == 0);  // recommitted: zero again
    CHECK(v.release(r1) && !v.release(r1) && v.reserve(0, 0x1000, 4, false) == 0x10000);

    // A fixed base's reservation covers the whole range asked for, not just
    // `size` bytes from the base rounded down; what's refused changes nothing.
    {
        host::VirtualMemory ranges;
        ranges.init(vram.get(), 0x10000, 0x100000);
        const uint32_t at = ranges.reserve(0x51001, 0x1000, 4, false);
        CHECK(at == 0x50000 && ranges.region_size(at) == 0x3000);
        CHECK(ranges.commit(0x51001, 0x1000, 4));
        CHECK(ranges.query(0x52000)->state == host::VirtualMemory::kMemCommit);
        vram[0x52000] = 0x77;
        CHECK(ranges.commit(0x52000, 1, 4) && vram[0x52000] == 0x77);  // already committed: kept
        CHECK(!ranges.commit(0x52001, 0, 4));                           // nothing to commit
        const uint64_t committed = ranges.committed_bytes();
        CHECK(!ranges.decommit(0x51000, 0) && ranges.committed_bytes() == committed);  // size 0 only from the base
        CHECK(!ranges.commit(0xFFFFFFF0u, 0x100, 4));
        CHECK(!ranges.decommit(at, 0xFFFFFFFFu));
        CHECK(ranges.committed_bytes() == committed);
        CHECK(ranges.decommit(at, 0) && ranges.committed_bytes() == 0);
        CHECK(ranges.commit(0x52000, 1, 4) && vram[0x52000] == 0);
        CHECK(!ranges.reserve(0xFFFFF000u, 0x2000, 4, false));
        CHECK(!ranges.reserve(0x50001, 0, 4, false));
        CHECK(!ranges.reserve(0, 0x1000, 4, false, 3));
        CHECK(!ranges.reserve(0, 0x1000, 4, false, 0x1000, 0x90000, 0x80000));  // lowest above highest
        CHECK(ranges.region_size(at) == 0x3000 && ranges.reserved_bytes() == 0x3000);
        // A smaller alignment packs reservations without 64 KB gaps.
        host::VirtualMemory dense;
        dense.init(vram.get(), 0x10000, 0x100000);
        CHECK(dense.reserve(0, 0x1000, 4, false, 0x1000) == 0x10000);
        CHECK(dense.reserve(0, 0x1000, 4, false, 0x1000) == 0x11000);
    }

    // Where a reservation goes, and the totals, against a search of every
    // page: 3000 random reservations, commits and releases (the seed fixed).
    {
        constexpr uint32_t kPage = host::VirtualMemory::kPage, kLo = 0x10000, kHi = 0x100000;
        host::VirtualMemory quick;
        quick.init(vram.get(), kLo, kHi);
        std::map<uint32_t, uint32_t> made;  // base to size
        std::map<uint32_t, bool> committed;  // the pages
        std::minstd_rand random(20);
        const auto pick = [&](uint32_t n) { return uint32_t(random() % n); };
        const auto free_at = [&](uint64_t at, uint32_t bytes) {
            for (const auto& [b, s] : made)
                if (at < uint64_t(b) + s && b < at + bytes) return false;
            return true;
        };
        bool same = true;
        for (int step = 0; step < 3000 && same; ++step) {
            if (!made.empty() && pick(100) < 45) {
                const auto it = std::next(made.begin(), pick(uint32_t(made.size())));
                if (pick(4) == 0) {
                    const uint32_t page = it->first + pick(it->second / kPage) * kPage;
                    const bool on = pick(2) != 0;
                    same &= on ? quick.commit(page, 1, 4) : quick.decommit(page, 1);
                    committed[page] = on;
                } else {
                    same &= quick.release(it->first);
                    for (uint32_t a = it->first; a < it->first + it->second; a += kPage) committed.erase(a);
                    made.erase(it);
                }
            } else {
                const uint32_t bytes = (1 + pick(12)) * kPage, align = kPage << pick(5);
                const bool top_down = pick(2) != 0, limits = pick(3) == 0;
                const uint32_t lowest = limits ? pick(0x80) * kPage : 0, highest = limits ? 0x80000 + pick(0x90) * kPage - 1 : 0xFFFFFFFFu;
                const uint64_t from = std::max(kLo, lowest), to = std::min<uint64_t>(kHi, uint64_t(highest) + 1);
                uint32_t want = 0;
                for (uint64_t at = kLo; at < kHi && (!want || top_down); at += kPage)
                    if (!(at & (align - 1)) && at >= from && at + bytes <= to && free_at(at, bytes)) want = uint32_t(at);
                same &= quick.reserve(0, bytes, 4, top_down, align, lowest, highest) == want;
                if (want) made[want] = bytes;
            }
            uint64_t reserved = 0, pages = 0;
            for (const auto& [b, s] : made) reserved += s;
            for (const auto& [a, on] : committed) pages += on;
            same &= quick.reserved_bytes() == reserved && quick.committed_bytes() == pages * kPage;
        }
        CHECK(same);
    }

#if !defined(_WIN32)
    // Run before the parent's first mapping: retain a pre-existing handler
    // across two maps. A self-chained handler recurses instead of reaching it.
    for (const int sig : {SIGSEGV, SIGBUS}) {
        const pid_t child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            alarm(5);  // a broken signal chain must not hang the suite
            struct sigaction previous{};
            previous.sa_flags = SA_SIGINFO;
            previous.sa_sigaction = [](int, siginfo_t*, void*) { std::_Exit(42); };
            sigemptyset(&previous.sa_mask);
            if (sigaction(sig, &previous, nullptr) != 0) std::_Exit(10);
            std::string error;
            if (!host::map_guest_ram(0x100000, &error) || !host::map_guest_ram(0x100000, &error)) std::_Exit(11);
            raise(sig);  // outside the guest reservation: forwarded exactly once
            std::_Exit(12);
        }
        if (child > 0) {
            int status = 0;
            CHECK(waitpid(child, &status, 0) == child);
            CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 42);
        }
    }
#endif

    // Guest RAM: the same pages at 0, 0x80000000 and 0xF0000000, zero to start.
    {
        std::string error;
        uint8_t* g = host::map_guest_ram(0x100000, &error);
        CHECK(g != nullptr);
        if (g) {
            CHECK(g[0x1234] == 0 && g[rt::kRamCachedAlias + 0xFFFFF] == 0);
            g[0x1234] = 0x5A;
            CHECK(g[rt::kRamCachedAlias + 0x1234] == 0x5A && g[rt::kRamWriteCombinedAlias + 0x1234] == 0x5A);
            g[rt::kRamWriteCombinedAlias + 0xFFFF0] = 0xA5;
            CHECK(g[0xFFFF0] == 0xA5);
            // RAM's first 64 KB again at 4 GB: a register + displacement
            // that passes 4 GB reaches what the x86's wrapped sum does.
            uint8_t* const wrap = g + (uint64_t(1) << 32);
            wrap[0x10] = 0x3C;
            CHECK(g[0x10] == 0x3C);
            g[0xFFFF] = 0xC3;
            CHECK(wrap[0xFFFF] == 0xC3);
            const rt::Mem m{g, 0x100000};
            rt::st32(m, 0xFFFFFFF0u, 0x7FF0u, 0x11223344u, 0);  // eax = -16, [eax + 0x7FF0] = 0x7FE0
            uint32_t word = 0;
            std::memcpy(&word, g + 0x7FE0, 4);
            CHECK(word == 0x11223344u);
            std::memcpy(g + 0x20, "\x55\x66\x77\x88", 4);
            CHECK(rt::ld32(m, 0xFFFFFFFCu, 0x24u, 0) == 0x88776655u);
            // The virtual memory above RAM, on the host's pages: committed
            // pages read zero, and again after a decommit (whose pages the
            // host side keeps, to give out again), a release, and a
            // commit across pages kept and pages never used.
            host::VirtualMemory hv;
            hv.init(g, 0x100000, 0x400000, true);
            const uint32_t a = hv.reserve(0, 0x40000, 4, false);
            CHECK(a == 0x100000 && hv.commit(a, 0x8000, 4));
            bool zero = true;
            for (uint32_t k = 0; k < 0x8000; ++k) zero = zero && g[a + k] == 0;
            CHECK(zero);
            std::memset(g + a, 0xEE, 0x8000);
            CHECK(hv.decommit(a + 0x2000, 0x4000) && g[a + 0x1FFF] == 0xEE && g[a + 0x6000] == 0xEE);
            CHECK(hv.commit(a + 0x1000, 0x20000, 4));  // some still committed, some kept, most new
            zero = g[a + 0x1000] == 0xEE && g[a + 0x7FFF] == 0xEE;
            for (uint32_t k = 0x2000; k < 0x6000; ++k) zero = zero && g[a + k] == 0;
            for (uint32_t k = 0x8000; k < 0x21000; ++k) zero = zero && g[a + k] == 0;
            CHECK(zero);
            // A dump of it (QILIN_DUMP_RAM): RAM, then the virtual memory up
            // to its last page in use, pages with no access as zeros.
            CHECK(hv.decommit(a + 0x4000, 0x4000));
            if (std::FILE* f = std::tmpfile()) {
                CHECK(host::write_guest_memory(f));
                CHECK(std::ftell(f) >= long(a + 0x21000) && std::ftell(f) < long(a + 0x40000));
                std::vector<uint8_t> dump(a + 0x21000);
                std::rewind(f);
                CHECK(std::fread(dump.data(), 1, dump.size(), f) == dump.size());
                CHECK(dump[0x20] == 0x55 && dump[a + 0x7FFF] == 0 && dump[a + 0x1000] == 0xEE);
                std::fclose(f);
            }
            CHECK(hv.commit(a + 0x4000, 0x4000, 4));
            std::memset(g + a, 0xDD, 0x21000);
            CHECK(hv.release(a));
            const uint32_t b = hv.reserve(0, 0x40000, 4, false);
            CHECK(b == a && hv.commit(b, 0x40000, 4));
            zero = true;
            for (uint32_t k = 0; k < 0x40000; ++k) zero = zero && g[b + k] == 0;
            CHECK(zero);
            CHECK(hv.release(b));
        } else {
            std::fprintf(stderr, "map_guest_ram: %s\n", error.c_str());
        }
        rt::g_ram_aliases = false;
    }

    // NtAllocateVirtualMemory / NtFreeVirtualMemory: the extents given back
    // to the caller, and a failure (here more committed pages than the
    // console's memory) leaving no reservation behind.
    {
        Guest guest;
        host::register_kernel();
        host::vm().init(guest.ram.get(), 0x10000, 0x80000);
        host::virtual_memory().init(guest.ram.get(), 0x80000, 0x100000);
        const uint32_t base = guest.alloc(4), size = guest.alloc(4);
        guest.put32(base, 0x91001);
        guest.put32(size, 0x1000);
        CHECK(guest.call("NtAllocateVirtualMemory", {base, 0, size, 0x3000, 4}) == 0);  // MEM_COMMIT | MEM_RESERVE
        CHECK(guest.u32(base) == 0x90000 && guest.u32(size) == 0x3000);
        CHECK(host::virtual_memory().query(0x92000)->state == host::VirtualMemory::kMemCommit);
        guest.put32(base, 0x91001);
        guest.put32(size, 1);
        CHECK(guest.call("NtFreeVirtualMemory", {base, size, 0x4000}) == 0);  // MEM_DECOMMIT: its whole page
        CHECK(guest.u32(base) == 0x91000 && guest.u32(size) == 0x1000);
        guest.put32(base, 0x91000);
        guest.put32(size, 0);
        CHECK(guest.call("NtFreeVirtualMemory", {base, size, 0x4000}) == 0xC00000A0);  // size 0 away from the base
        CHECK(guest.u32(base) == 0x91000 && guest.u32(size) == 0);
        guest.put32(base, 0x90000);
        CHECK(guest.call("NtFreeVirtualMemory", {base, size, 0x4000}) == 0);
        CHECK(guest.u32(base) == 0x90000 && guest.u32(size) == 0x3000);
        guest.put32(size, 0);
        CHECK(guest.call("NtFreeVirtualMemory", {base, size, 0x8000}) == 0);  // MEM_RELEASE
        guest.put32(base, 0xFFFFF000u);
        guest.put32(size, 0x2000);
        CHECK(guest.call("NtAllocateVirtualMemory", {base, 0, size, 0x1000, 4}) == 0xC000000D);  // past 4 GB
        CHECK(guest.u32(base) == 0xFFFFF000u && guest.u32(size) == 0x2000);
        guest.put32(base, 0);
        guest.put32(size, 0x80000);
        CHECK(guest.call("NtAllocateVirtualMemory", {base, 0, size, 0x3000, 4}) == 0xC0000017);  // STATUS_NO_MEMORY
        CHECK(host::virtual_memory().reserved_bytes() == 0);
        CHECK(guest.u32(base) == 0 && guest.u32(size) == 0x80000);

        const uint32_t contiguous = guest.call("MmAllocateContiguousMemory", {0x1001});
        CHECK(contiguous != 0);
        CHECK(guest.call("MmQueryAllocationSize", {contiguous}) == 0x2000);
        CHECK(guest.call("MmQueryAllocationSize", {contiguous | rt::kRamCachedAlias}) == 0x2000);
        CHECK(guest.call("MmQueryAllocationSize", {contiguous | rt::kRamWriteCombinedAlias}) == 0x2000);
        const uint32_t physical = contiguous + 0x123;
        CHECK(guest.call("MmGetPhysicalAddress", {physical}) == physical);
        CHECK(guest.call("MmGetPhysicalAddress", {physical | rt::kRamCachedAlias}) == physical);
        CHECK(guest.call("MmGetPhysicalAddress", {physical | rt::kRamWriteCombinedAlias}) == physical);
        guest.call("MmFreeContiguousMemory", {contiguous});
        CHECK(guest.call("MmQueryAllocationSize", {contiguous}) == 0);
        CHECK(guest.call("MmGetPhysicalAddress", {physical}) == 0);
        const uint32_t sys = guest.call("MmAllocateSystemMemory", {0x2500, 4});
        CHECK(sys != 0 && guest.call("MmQueryAllocationSize", {sys}) == 0x3000);
        CHECK(guest.call("MmFreeSystemMemory", {sys, 0x2500}) == 3);

        CHECK(guest.call("MmCreateKernelStack", {0, 0}) == 0);
        CHECK(guest.call("MmCreateKernelStack", {0x3000, 1}) == 0);
        const uint32_t stack_top = guest.call("MmCreateKernelStack", {0x3000, 0});
        CHECK(stack_top > 0x3000);
        const uint32_t stack_limit = stack_top - 0x3000;
        CHECK(host::virtual_memory().query(stack_limit - 1)->state == host::VirtualMemory::kMemReserve);
        CHECK(host::virtual_memory().query(stack_limit)->state == host::VirtualMemory::kMemCommit);
        CHECK(host::virtual_memory().committed_bytes() == 0x3000);
        CHECK(guest.call("MmQueryAllocationSize", {stack_limit}) == 0x3000);
        guest.call("MmDeleteKernelStack", {stack_top, stack_limit});
        CHECK(guest.call("MmQueryAllocationSize", {stack_limit}) == 0);
        CHECK(host::virtual_memory().reserved_bytes() == 0);
        host::vm().init(nullptr, 0, 0);
        host::virtual_memory().init(nullptr, 0, 0);
    }

    // The I/O manager, over a disc and a hard disk in a scratch directory.
    {
        namespace fs = std::filesystem;
        const fs::path root = scratch() / "qilin_host_tests_io";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "disc" / "Bundles");
        std::ofstream(root / "disc" / "Bundles" / "Common.dat", std::ios::binary) << "hello disc";
        std::ofstream(root / "disc" / "Bundles" / "notes.txt", std::ios::binary) << "x";
        host::register_kernel_io({root / "disc", root / "hdd"});
        Guest g;
        constexpr uint32_t kDos = 0xFFFFFFFD;  // ObDosDevicesDirectory()
        const uint32_t handle = g.alloc(4), iosb = g.alloc(8), buf = g.alloc(0x1000), off = g.alloc(8);

        CHECK(g.call("IoCreateSymbolicLink", {g.object_string("\\??\\D:"), g.object_string("\\Device\\CdRom0")}) == 0);
        CHECK(g.call("IoCreateSymbolicLink", {g.object_string("\\??\\D:"), g.object_string("\\Device\\CdRom0")}) == 0xC0000035);
        // Opened by its full name, or as "D:" under ObDosDevicesDirectory().
        CHECK(g.call("NtOpenSymbolicLinkObject", {handle, g.attributes("\\??\\D:", 0)}) == 0 && g.u32(handle));
        CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        CHECK(g.call("NtOpenSymbolicLinkObject", {handle, g.attributes("D:", kDos)}) == 0 && g.u32(handle));
        CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        CHECK(g.call("NtOpenSymbolicLinkObject", {handle, g.attributes("Q:", kDos)}) == 0xC0000034);
        // A link's target as XAPI reads it back (NtOpenSymbolicLinkObject,
        // NtQuerySymbolicLinkObject): without the trailing backslash it was
        // made with; a buffer too short says how long it is; a deleted link is gone.
        {
            CHECK(g.call("IoCreateSymbolicLink", {g.object_string("\\??\\T:"), g.object_string("\\Device\\Harddisk0\\Partition1\\")}) == 0);
            const uint32_t target = g.alloc(8), text = g.alloc(64), length = g.alloc(4);
            CHECK(g.call("NtOpenSymbolicLinkObject", {handle, g.attributes("\\??\\t:")}) == 0);
            const uint32_t link = g.u32(handle);
            g.put32(target, 64u << 16);  // Length 0, MaximumLength 64
            g.put32(target + 4, text);
            CHECK(g.call("NtQuerySymbolicLinkObject", {link, target, length}) == 0);
            CHECK(g.u32(length) == 28 && (g.u32(target) & 0xFFFF) == 28);
            CHECK(std::memcmp(g.ram.get() + text, "\\Device\\Harddisk0\\Partition1", 28) == 0);
            g.put32(target, 8u << 16);
            CHECK(g.call("NtQuerySymbolicLinkObject", {link, target, length}) == 0xC0000023 && g.u32(length) == 28);
            CHECK(g.call("NtQuerySymbolicLinkObject", {0xFFFCu, target, length}) == 0xC0000008);
            CHECK(g.call("NtClose", {link}) == 0);
            CHECK(g.call("IoDeleteSymbolicLink", {g.object_string("\\??\\T:")}) == 0);
            CHECK(g.call("IoDeleteSymbolicLink", {g.object_string("\\??\\T:")}) == 0xC0000034);
            CHECK(g.call("NtOpenSymbolicLinkObject", {handle, g.attributes("\\??\\T:")}) == 0xC0000034);
        }

        // A disc file through the drive letter, matched case-insensitively;
        // reads at an offset and then from the file position, to the end.
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\BUNDLES\\common.DAT", kDos), iosb, 1, 0x60}) == 0);
        const uint32_t h = g.u32(handle);
        CHECK(h != 0 && g.u32(iosb) == 0 && g.u32(iosb + 4) == 1);  // FILE_OPENED
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 4, 7}) == 0 && g.u32(buf) == 0);
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 4, 8}) == 0 && g.u32(buf) == 0x120089);
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 4, 16}) == 0 && g.u32(buf) == 0x20);
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 4, 17}) == 0 && g.u32(buf) == 0);
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 3, 16}) == 0xC0000004 && g.u32(iosb + 4) == 0);
        // Classes and requests not known here are refused, as the kernel does. (They ended the game.)
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 64, 99}) == 0xC0000003 && g.u32(iosb) == 0xC0000003);
        CHECK(g.call("NtSetInformationFile", {h, iosb, buf, 64, 99}) == 0xC0000003);
        CHECK(g.call("NtFsControlFile", {h, 0, 0, 0, iosb, 0x90999, 0, 0, 0, 0}) == 0xC0000010);
        g.put32(off, 0);
        g.put32(off + 4, 0);
        CHECK(g.call("NtReadFile", {h, 0, 0, 0, iosb, buf, 5, off}) == 0 && g.u32(iosb + 4) == 5);
        CHECK(std::memcmp(g.ram.get() + buf, "hello", 5) == 0);
        CHECK(g.call("NtReadFile", {h, 0, 0, 0, iosb, buf, 100, 0}) == 0 && g.u32(iosb + 4) == 5);
        CHECK(std::memcmp(g.ram.get() + buf, " disc", 5) == 0);
        CHECK(g.call("NtReadFile", {h, 0, 0, 0, iosb, buf, 100, 0}) == 0xC0000011);  // STATUS_END_OF_FILE
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 24, 5}) == 0);           // FileStandardInformation
        CHECK(g.u32(buf + 8) == 10 && g.ram[buf + 21] == 0);                              // EndOfFile; not a directory
        // FileInternalInformation (GetFileInformationByHandle's file index):
        // the same for the file opened again by a name of another case, not
        // the same as another file's.
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 8, 6}) == 0 && g.u32(iosb + 4) == 8);
        CHECK(g.call("NtQueryInformationFile", {h, iosb, buf, 4, 6}) == 0xC0000004);  // STATUS_INFO_LENGTH_MISMATCH
        const uint64_t file_index = uint64_t(g.u32(buf + 4)) << 32 | g.u32(buf);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\COMMON.dat", kDos), iosb, 1, 0x60}) == 0);
        const uint32_t again = g.u32(handle);
        CHECK(g.call("NtQueryInformationFile", {again, iosb, buf, 8, 6}) == 0 && (uint64_t(g.u32(buf + 4)) << 32 | g.u32(buf)) == file_index);
        CHECK(g.call("NtClose", {again}) == 0);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\notes.txt", kDos), iosb, 1, 0x60}) == 0);
        const uint32_t other = g.u32(handle);
        CHECK(g.call("NtQueryInformationFile", {other, iosb, buf, 8, 6}) == 0 && (uint64_t(g.u32(buf + 4)) << 32 | g.u32(buf)) != file_index);
        CHECK(g.call("NtClose", {other}) == 0);
        CHECK(g.call("NtClose", {h}) == 0 && g.call("NtClose", {h}) == 0xC0000008);

        // A streamed payload spans the end of the RCF read-ahead window.
        std::string archive(0x8000 + 73, '\0');
        for (size_t i = 0; i < archive.size(); ++i) archive[i] = char((i * 37 + i / 256) & 0x7F);
        std::ofstream(root / "disc" / "Bundles" / "voice.rcf", std::ios::binary).write(archive.data(), std::streamsize(archive.size()));
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\voice.rcf", kDos), iosb, 1, 0x60}) == 0);
        const uint32_t voice = g.u32(handle);
        CHECK(g.call("NtReadFile", {voice, 0, 0, 0, iosb, buf, 4, 0}) == 0 && g.u32(iosb + 4) == 4);
        g.put32(off, 0x7FE0);
        CHECK(g.call("NtReadFile", {voice, 0, 0, 0, iosb, buf, 80, off}) == 0 && g.u32(iosb + 4) == 80);
        CHECK(std::memcmp(g.ram.get() + buf, archive.data() + 0x7FE0, 80) == 0);
        CHECK(g.call("NtReadFile", {voice, 0, 0, 0, iosb, buf, 100, 0}) == 0 && g.u32(iosb + 4) == 25);
        CHECK(std::memcmp(g.ram.get() + buf, archive.data() + 0x8030, 25) == 0);
        CHECK(g.call("NtClose", {voice}) == 0);

        // The disc is read-only; names can't climb out of a device.
        CHECK(g.call("NtOpenFile", {handle, 0x40100000, g.attributes("D:\\bundles\\common.dat", kDos), iosb, 0, 0x60}) == 0xC00000A2);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\..\\x", kDos), iosb, 1, 0x60}) == 0xC000003A);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\missing", kDos), iosb, 1, 0x60}) == 0xC0000034);
        // Nor through a host separator, a drive name, a NUL, a run of dots or
        // a ".." deeper in (STATUS_OBJECT_NAME_INVALID; not found for ".."):
        // "bundles/../../x" would leave the disc.
        fs::create_directories(root / "outside");
        std::ofstream(root / "outside" / "x", std::ios::binary) << "out";
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles/../../outside/x", kDos), iosb, 1, 0x60}) == 0xC0000033);
        CHECK(g.u32(iosb) == 0xC0000033);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\C:x", kDos), iosb, 1, 0x60}) == 0xC0000033);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\...", kDos), iosb, 1, 0x60}) == 0xC0000033);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\..\\..\\outside\\x", kDos), iosb, 1, 0x60}) == 0xC000003A);
        CHECK(g.call("NtQueryFullAttributesFile", {g.attributes("D:\\bundles/../../outside/x", kDos), buf}) == 0xC0000033);
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition1\\a/../../../outside/y"), iosb, 0, 0x80, 0, 5, 0x60}) == 0xC0000033);
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition1\\..\\..\\outside\\y"), iosb, 0, 0x80, 0, 5, 0x60}) == 0xC000003A);
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition1\\D:y"), iosb, 0, 0x80, 0, 5, 0x60}) == 0xC0000033);
        CHECK(!fs::exists(root / "outside" / "y"));
        {
            const char with_nul[] = "D:\\bundles\\common.dat\0.txt";
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes(std::string(with_nul, sizeof with_nul - 1), kDos), iosb, 1, 0x60}) == 0xC0000033);
        }
#if defined(_WIN32)
        // A device name opens the device, not a file, on Windows.
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition1\\nul.txt"), iosb, 0, 0x80, 0, 5, 0x60}) == 0xC0000033);
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("D:\\bundles\\COM1", kDos), iosb, 1, 0x60}) == 0xC0000033);
#endif

        // A directory, enumerated through a mask, one entry per call.
        CHECK(g.call("NtOpenFile", {handle, 0x80100001, g.attributes("\\Device\\CdRom0\\bundles"), iosb, 3, 0x21}) == 0);
        const uint32_t dir = g.u32(handle), mask = g.object_string("*.DAT");
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, mask, 0}) == 0);
        CHECK(g.u32(buf + 40) == 10 && g.u32(buf + 60) == 10 && std::memcmp(g.ram.get() + buf + 64, "Common.dat", 10) == 0);
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, 0, 0}) == 0x80000006);  // STATUS_NO_MORE_FILES
        // A buffer short of the name: what fitted, and its length; one short
        // of the fixed part: refused before anything is read.
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 64 + 4, 1, mask, 1}) == 0x80000005);
        CHECK(g.u32(buf + 60) == 4 && g.u32(iosb + 4) == 68);
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 63, 1, mask, 1}) == 0xC0000004);
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, 0, 0}) == 0x80000006);
        // A mask that matches nothing, in a directory that isn't empty, is no
        // such file (XAPI's FindFirstFile: ERROR_FILE_NOT_FOUND), on the
        // restarted scan and on the calls after it.
        const uint32_t none = g.object_string("*.xyz");
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, none, 1}) == 0xC000000F);  // STATUS_NO_SUCH_FILE
        CHECK(g.u32(iosb) == 0xC000000F);
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, 0, 0}) == 0xC000000F);
        // Restarting with the first mask finds its entry again, then no more.
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, mask, 1}) == 0);
        CHECK(std::memcmp(g.ram.get() + buf + 64, "Common.dat", 10) == 0);
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, 0, 0}) == 0x80000006);
        // Restarting without a mask keeps the one before.
        CHECK(g.call("NtQueryDirectoryFile", {dir, 0, 0, 0, iosb, buf, 0x200, 1, 0, 1}) == 0);
        CHECK(std::memcmp(g.ram.get() + buf + 64, "Common.dat", 10) == 0);
        CHECK(g.call("NtClose", {dir}) == 0);
        // A fresh handle's first query, with a mask that matches nothing: no such file too.
        CHECK(g.call("NtOpenFile", {handle, 0x80100001, g.attributes("\\Device\\CdRom0\\bundles"), iosb, 3, 0x21}) == 0);
        const uint32_t fresh = g.u32(handle);
        CHECK(g.call("NtQueryDirectoryFile", {fresh, 0, 0, 0, iosb, buf, 0x200, 1, none, 0}) == 0xC000000F);
        CHECK(g.call("NtClose", {fresh}) == 0);
        // The host's own files and names no FATX disk holds aren't listed:
        // Finder's, Explorer's, the runtime's temporaries, over 42 characters.
        for (const char* junk : {".DS_Store", "._Common.dat", "desktop.ini", "Thumbs.db", ".qilin.tmp.write.1.2"})
            std::ofstream(root / "disc" / "Bundles" / junk, std::ios::binary) << "x";
        std::ofstream(root / "disc" / "Bundles" / std::string(43, 'n'), std::ios::binary) << "x";
        {
            CHECK(g.call("NtOpenFile", {handle, 0x80100001, g.attributes("\\Device\\CdRom0\\bundles"), iosb, 3, 0x21}) == 0);
            const uint32_t listing = g.u32(handle), all = g.object_string("*");
            std::vector<std::string> names;
            for (uint32_t restart = 1; g.call("NtQueryDirectoryFile", {listing, 0, 0, 0, iosb, buf, 0x200, 1, restart ? all : 0, restart}) == 0; restart = 0)
                names.emplace_back(reinterpret_cast<const char*>(g.ram.get() + buf + 64), g.u32(buf + 60));
            CHECK(std::ranges::find(names, "Common.dat") != names.end());
            CHECK(std::ranges::none_of(names, [](const std::string& n) { return n.starts_with('.') || n == "desktop.ini" || n == "Thumbs.db" || n.size() > 42; }));
            CHECK(g.call("NtClose", {listing}) == 0);
        }

        // The hard disk: create, write, close, and the file is on the host.
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition1\\save.dat"), iosb, 0, 0x80, 0, 5, 0x60}) == 0);
        CHECK(g.u32(iosb + 4) == 2);  // FILE_CREATED
        const uint32_t w = g.u32(handle), text = g.bytes("abc", 3);
        CHECK(g.call("NtWriteFile", {w, 0, 0, 0, iosb, text, 3, 0}) == 0 && g.u32(iosb + 4) == 3);
        // FILE_WRITE_TO_END_OF_FILE, then the maintained file position.
        g.put32(off, 0xFFFFFFFFu);
        g.put32(off + 4, 0xFFFFFFFFu);
        CHECK(g.call("NtWriteFile", {w, 0, 0, 0, iosb, text, 3, off}) == 0 && g.u32(iosb + 4) == 3);
        CHECK(g.call("NtWriteFile", {w, 0, 0, 0, iosb, text, 3, 0}) == 0 && g.u32(iosb + 4) == 3);
        CHECK(g.call("NtFlushBuffersFile", {w, iosb}) == 0 && g.u32(iosb) == 0);
        CHECK(g.call("NtFlushBuffersFile", {0xFFFFFFFFu, iosb}) == 0xC0000008u && g.u32(iosb) == 0xC0000008u);
        CHECK(g.call("NtClose", {w}) == 0);
        std::string saved;
        std::getline(std::ifstream(root / "hdd" / "partition1" / "save.dat", std::ios::binary), saved);
        CHECK(saved == "abcabcabc");
        CHECK(g.call("NtQueryFullAttributesFile", {g.attributes("\\Device\\Harddisk0\\Partition1\\SAVE.DAT"), buf}) == 0);
        CHECK(g.u32(buf + 40) == 9 && g.u32(buf + 48) == 0x80);  // EndOfFile; FILE_ATTRIBUTE_NORMAL
        // A folder on the way that isn't there is the path not found (XAPI's
        // GetFileAttributes: ERROR_PATH_NOT_FOUND), as NtCreateFile answers;
        // a file on the way isn't a folder; only a missing last name is the name.
        for (const char* name : {"\\Device\\Harddisk0\\Partition1\\nofolder\\save.dat", "D:\\nofolder\\common.dat"}) {
            const uint32_t oa = g.attributes(name, name[0] == 'D' ? kDos : 0);
            CHECK(g.call("NtQueryFullAttributesFile", {oa, buf}) == 0xC000003A);
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, oa, iosb, 1, 0x60}) == 0xC000003A);
        }
        CHECK(g.call("NtQueryFullAttributesFile", {g.attributes("\\Device\\Harddisk0\\Partition1\\nosave.dat"), buf}) == 0xC0000034);
        CHECK(g.call("NtQueryFullAttributesFile", {g.attributes("\\Device\\Harddisk0\\Partition1\\save.dat\\x"), buf}) == 0xC0000103);

        // MoveFile (FileRenameInformation): to a free name; onto another only
        // with ReplaceIfExists; never to another partition.
        {
            const auto rename_info = [&](const std::string& to, bool replace) {
                const uint32_t info = g.alloc(16), name = g.object_string(to);
                g.put32(info, replace ? 1 : 0);
                g.put32(info + 4, 0);
                g.put32(info + 8, g.u32(name));
                g.put32(info + 12, g.u32(name + 4));
                return info;
            };
            CHECK(g.call("NtCreateFile", {handle, 0xC0110000, g.attributes("\\Device\\Harddisk0\\Partition1\\move.dat"), iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t mv = g.u32(handle);
            CHECK(g.call("NtWriteFile", {mv, 0, 0, 0, iosb, text, 3, 0}) == 0);
            CHECK(g.call("NtSetInformationFile", {mv, iosb, rename_info("\\Device\\Harddisk0\\Partition1\\save.dat", false), 16, 10}) == 0xC0000035);
            CHECK(g.call("NtSetInformationFile", {mv, iosb, rename_info("\\Device\\Harddisk0\\Partition2\\moved.dat", false), 16, 10}) == 0xC00000D4);
            CHECK(g.call("NtSetInformationFile", {mv, iosb, rename_info("\\Device\\Harddisk0\\Partition1\\moved.dat", false), 16, 10}) == 0);
            CHECK(g.call("NtWriteFile", {mv, 0, 0, 0, iosb, text, 3, 0}) == 0);  // still writes, to the file under its new name
            CHECK(g.call("NtClose", {mv}) == 0);
            host::finish_file_work();
            CHECK(!fs::exists(root / "hdd" / "partition1" / "move.dat"));
            std::string moved;
            std::getline(std::ifstream(root / "hdd" / "partition1" / "moved.dat", std::ios::binary), moved);
            CHECK(moved == "abcabc");
            CHECK(g.call("NtOpenFile", {handle, 0x00110000, g.attributes("\\Device\\Harddisk0\\Partition1\\moved.dat"), iosb, 7, 0x60}) == 0);
            const uint32_t to_rename = g.u32(handle);
            CHECK(g.call("NtSetInformationFile", {to_rename, iosb, rename_info("\\Device\\Harddisk0\\Partition1\\gone.dat", true), 16, 10}) == 0);
            CHECK(g.call("NtClose", {to_rename}) == 0);
            CHECK(fs::exists(root / "hdd" / "partition1" / "gone.dat") && !fs::exists(root / "hdd" / "partition1" / "moved.dat"));
            fs::remove(root / "hdd" / "partition1" / "gone.dat");
        }

        // The save history: five copies from before each change, one per
        // handle however many writes it makes, the newest 1.bin.
        const uint32_t save_name = g.attributes("\\Device\\Harddisk0\\Partition1\\save.dat");
        const fs::path history = root / "hdd" / "save-history" / "partition1" / "save.dat";
        for (uint32_t version = 1; version <= 6; ++version) {
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, save_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t out = g.u32(handle);
            g.ram[text] = uint8_t('0' + version);
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, text, 1, 0}) == 0);
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, text, 1, 0}) == 0);
            CHECK(g.call("NtFlushBuffersFile", {out, iosb}) == 0);
            CHECK(g.call("NtClose", {out}) == 0);
        }
        host::finish_file_work();  // the history's copies (and the closes) on a thread of their own
        std::string kept;
        std::getline(std::ifstream(history / "1.bin", std::ios::binary), kept);
        CHECK(kept == "55");
        std::getline(std::ifstream(history / "5.bin", std::ios::binary), kept);
        CHECK(kept == "11");  // "abcabcabc", before 1, dropped off the end
        CHECK(!fs::exists(history / "6.bin"));
        // A run stopped while publishing (5.bin staged out, the new copy
        // written): the next publication puts the oldest back and the
        // unfinished copy in as the newest, and leaves no staging folder.
        {
            const fs::path stage = history / ".history-1-0";
            fs::create_directories(stage);
            fs::rename(history / "5.bin", stage / "oldest.bin");
            std::ofstream(stage / "incoming.bin", std::ios::binary) << "6x";
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, save_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t out = g.u32(handle);
            g.ram[text] = uint8_t('7');
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, text, 1, 0}) == 0);
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, text, 1, 0}) == 0);
            CHECK(g.call("NtClose", {out}) == 0);
            host::finish_file_work();
            const auto slot = [&](int n) {
                std::string bytes;
                std::getline(std::ifstream(history / (std::to_string(n) + ".bin"), std::ios::binary), bytes);
                return bytes;
            };
            CHECK(slot(1) == "66" && slot(2) == "6x" && slot(3) == "55" && slot(4) == "44" && slot(5) == "33");
            CHECK(!fs::exists(stage));
        }
        // The same bytes saved again, or a change to an empty file, push no
        // older version out of the history.
        {
            const auto rewrite = [&](std::string_view bytes) {
                CHECK(g.call("NtCreateFile", {handle, 0xC0100000, save_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
                const uint32_t out = g.u32(handle);
                if (!bytes.empty()) CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, g.bytes(bytes.data(), uint32_t(bytes.size())), uint32_t(bytes.size()), 0}) == 0);
                CHECK(g.call("NtClose", {out}) == 0);
                host::finish_file_work();
            };
            const auto slot = [&](int n) {
                std::string bytes;
                std::getline(std::ifstream(history / (std::to_string(n) + ".bin"), std::ios::binary), bytes);
                return bytes;
            };
            for (int k = 0; k < 4; ++k) rewrite("77");
            CHECK(slot(1) == "77" && slot(2) == "66" && slot(5) == "44");
            rewrite("");
            rewrite("77");
            CHECK(slot(1) == "77" && slot(2) == "66" && slot(5) == "44");
        }
        // A save marked read-only (copied from a disc) can still be saved.
        fs::permissions(root / "hdd" / "partition1" / "save.dat", fs::perms::owner_write, fs::perm_options::remove);
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);  // written in place
        CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        // A cache partition keeps no history.
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition3\\c.bin"), iosb, 0, 0x80, 0, 5, 0x60}) == 0);
        CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition3\\c.bin"), iosb, 0, 0x80, 0, 5, 0x60}) == 0);
        CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        CHECK(!fs::exists(root / "hdd" / "save-history" / "partition3"));
        // A history that can't be written refuses the change: the save stays.
        fs::remove_all(root / "hdd" / "save-history");
        std::ofstream(root / "hdd" / "save-history", std::ios::binary) << "blocked";
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, save_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0xC0000022);
        CHECK(fs::file_size(root / "hdd" / "partition1" / "save.dat") == 2);
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t guarded = g.u32(handle);
        CHECK(g.call("NtWriteFile", {guarded, 0, 0, 0, iosb, text, 3, 0}) == 0xC0000022 && g.u32(iosb + 4) == 0);
        const uint32_t size_in = g.alloc(8);
        g.put32(size_in, 0);
        g.put32(size_in + 4, 0);
        CHECK(g.call("NtSetInformationFile", {guarded, iosb, size_in, 8, 20}) == 0xC0000022);  // truncating it: refused too
        CHECK(g.call("NtClose", {guarded}) == 0);
        CHECK(fs::file_size(root / "hdd" / "partition1" / "save.dat") == 2);
        fs::remove(root / "hdd" / "save-history");
        // A copy the closer's thread can't publish: that change has gone
        // ahead (stderr says so), and until a copy is published again each
        // later change makes its copy first on the game thread, or is refused.
        fs::create_directories(history / "1.bin" / "blocked");
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t unkept = g.u32(handle);
        CHECK(g.call("NtWriteFile", {unkept, 0, 0, 0, iosb, text, 1, 0}) == 0);
        CHECK(g.call("NtClose", {unkept}) == 0);
        host::finish_file_work();
        CHECK(fs::is_directory(history / "1.bin" / "blocked"));  // the history there was, untouched
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t refused = g.u32(handle);
        CHECK(g.call("NtWriteFile", {refused, 0, 0, 0, iosb, text, 1, 0}) == 0xC0000022 && g.u32(iosb + 4) == 0);
        CHECK(g.call("NtClose", {refused}) == 0);
        fs::remove_all(history / "1.bin");
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t kept_first = g.u32(handle);
        CHECK(g.call("NtWriteFile", {kept_first, 0, 0, 0, iosb, text, 1, 0}) == 0);
        CHECK(fs::is_regular_file(history / "1.bin") && fs::file_size(history / "1.bin") == 2);  // before the write returned
        CHECK(g.call("NtClose", {kept_first}) == 0);
        host::finish_file_work();
        CHECK(fs::file_size(root / "hdd" / "partition1" / "save.dat") == 2);

        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t rw = g.u32(handle);
        // Negative offsets and short structures are refused, the position kept.
        g.put32(off, 0);
        g.put32(off + 4, 0x80000000u);
        CHECK(g.call("NtReadFile", {rw, 0, 0, 0, iosb, buf, 1, off}) == 0xC000000D && g.u32(iosb + 4) == 0);
        CHECK(g.call("NtWriteFile", {rw, 0, 0, 0, iosb, text, 1, off}) == 0xC000000D);
        CHECK(g.call("NtSetInformationFile", {rw, iosb, off, 8, 14}) == 0xC000000D);
        CHECK(g.call("NtSetInformationFile", {rw, iosb, off, 1, 20}) == 0xC0000004);
        CHECK(g.call("NtSetInformationFile", {rw, iosb, off, 0, 13}) == 0xC0000004);
        // Deleting needs DELETE access, by disposition or on close (GBTGhoulies' checks).
        g.put32(buf, 1);
        CHECK(g.call("NtSetInformationFile", {rw, iosb, buf, 1, 13}) == 0xC0000022);
        CHECK(g.call("NtCreateFile", {handle, 0xC0100000, save_name, iosb, 0, 0x80, 0, 3, 0x1060}) == 0xC0000022);
        CHECK(g.call("NtQueryInformationFile", {rw, iosb, buf, 8, 14}) == 0 && g.u32(buf) == 0 && g.u32(buf + 4) == 0);
        // A handle that isn't one: its IO_STATUS_BLOCK says so too.
        CHECK(g.call("NtReadFile", {0xFFFCu, 0, 0, 0, iosb, buf, 1, 0}) == 0xC0000008 && g.u32(iosb) == 0xC0000008);
        // FILE_WRITE_TO_END_OF_FILE is the NT sentinel, not a negative seek.
        g.put32(off, 0xFFFFFFFFu);
        g.put32(off + 4, 0xFFFFFFFFu);
        CHECK(g.call("NtWriteFile", {rw, 0, 0, 0, iosb, text, 1, off}) == 0);
        CHECK(fs::file_size(root / "hdd" / "partition1" / "save.dat") == 3);
        g.put32(off, 0);
        g.put32(off + 4, 0);
        CHECK(g.call("NtReadFile", {rw, 0, 0, 0, iosb, buf, 8, off}) == 0 && g.u32(iosb + 4) == 3);
        CHECK(g.call("NtFlushBuffersFile", {rw, iosb}) == 0);  // a read's EOF on a read/write handle is no failure
        CHECK(g.call("NtClose", {rw}) == 0);
        // A read-only handle on a writable partition sees another's growth.
        CHECK(g.call("NtOpenFile", {handle, 0x80100000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t reader = g.u32(handle);
        CHECK(g.call("NtReadFile", {reader, 0, 0, 0, iosb, buf, 8, 0}) == 0 && g.u32(iosb + 4) == 3);
        {
            std::ofstream grow(root / "hdd" / "partition1" / "save.dat", std::ios::binary | std::ios::app);
            grow << "more";
        }
        CHECK(g.call("NtReadFile", {reader, 0, 0, 0, iosb, buf, 8, 0}) == 0 && g.u32(iosb + 4) == 4);
        CHECK(g.call("NtReadFile", {reader, 0, 0, 0, iosb, buf, 8, 0}) == 0xC0000011);
        CHECK(g.call("NtClose", {reader}) == 0);
        // Deleting a save keeps it in the history first.
        CHECK(g.call("NtOpenFile", {handle, 0xC0110000, save_name, iosb, 0, 0x60}) == 0);
        const uint32_t doomed = g.u32(handle), yes = g.alloc(4);
        g.ram[yes] = 1;
        CHECK(g.call("NtSetInformationFile", {doomed, iosb, yes, 1, 13}) == 0);
        CHECK(g.call("NtClose", {doomed}) == 0);
        CHECK(!fs::exists(root / "hdd" / "partition1" / "save.dat"));
        host::finish_file_work();
        CHECK(fs::file_size(history / "1.bin") == 7);
#if defined(_WIN32)
        {   // A save another program holds without sharing it (a virus scanner, a cloud folder): waited for;
            // held for longer it is refused, and neither made anew nor deleted before the game has read it.
            const fs::path held_file = root / "hdd" / "partition1" / "held.dat";
            std::ofstream(held_file, std::ios::binary) << "progress";
            const auto hold = [&] { return CreateFileW(held_file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };
            const uint32_t held_name = g.attributes("\\Device\\Harddisk0\\Partition1\\held.dat");
            HANDLE scanner = hold();
            CHECK(scanner != INVALID_HANDLE_VALUE);
            std::thread lets_go([scanner] {
                std::this_thread::sleep_for(std::chrono::milliseconds(800));
                CloseHandle(scanner);
            });
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, held_name, iosb, 1, 0x60}) == 0);
            lets_go.join();
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
            CHECK(qilin::saves::unread_saves().take_note().empty());
            qilin::saves::held_wait_ms = 50;
            scanner = hold();
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, held_name, iosb, 1, 0x60}) == 0xC0000022);
            CHECK(qilin::saves::unread_saves().take_note().find("held.dat") != std::string::npos);
            CloseHandle(scanner);
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, held_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0xC0000022);  // made anew
            CHECK(!qilin::saves::unread_saves().take_note().empty());
            qilin::saves::unread_saves().failed("saves/full.dat", "the disk is full");  // (the reason, on screen)
            CHECK(qilin::saves::unread_saves().take_note().starts_with("full.dat couldn't be saved (the disk is full)."));
            {  // An Xbox save's file is "A.SAV" whichever save it is: it is told by the name the player gave it.
                const std::filesystem::path of = scratch() / "qilin_host_tests_named";
                std::filesystem::create_directories(of);
                std::ofstream(of / "SaveMeta.xbx", std::ios::binary) << std::string("\xFF\xFEN\0a\0m\0e\0=\0B\0a\0r\0t\0\r\0\n\0", 24);
                qilin::saves::unread_saves().failed(of / "A.SAV", "the disk is full");
                qilin::saves::unread_saves().failed(of / "SaveMeta.xbx", "the disk is full");
                CHECK(qilin::saves::unread_saves().take_note().starts_with("\"Bart\" couldn't be saved (the disk is full)."));
                std::error_code gone;
                std::filesystem::remove_all(of, gone);
            }
            CHECK(qilin::saves::unread_saves().take_note().empty());
            CHECK(g.call("NtOpenFile", {handle, 0x00010000, held_name, iosb, 7, 0x40}) == 0);  // DELETE
            const uint32_t to_delete = g.u32(handle), set = g.alloc(4);
            g.ram[set] = 1;
            CHECK(g.call("NtSetInformationFile", {to_delete, iosb, set, 1, 13}) == 0xC0000022);
            CHECK(g.call("NtClose", {to_delete}) == 0);
            CHECK(fs::file_size(held_file) == 8);
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, held_name, iosb, 1, 0x60}) == 0);  // read: the game's again
            CHECK(g.call("NtReadFile", {g.u32(handle), 0, 0, 0, iosb, buf, 8, 0}) == 0 && std::memcmp(g.ram.get() + buf, "progress", 8) == 0);
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, held_name, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
            host::finish_file_work();
            CHECK(fs::file_size(held_file) == 0);
            fs::remove(held_file);
            qilin::saves::held_wait_ms = 2000;
        }
#endif
#if !defined(_WIN32)
        // A real write failure is never success, and stays one through the
        // flush, another write and the close.
        if (fs::exists("/dev/full")) {
            fs::create_directories(root / "hdd" / "partition3");
            fs::create_symlink("/dev/full", root / "hdd" / "partition3" / "full", ec);
            CHECK(g.call("NtOpenFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition3\\full"), iosb, 0, 0x60}) == 0);
            const uint32_t full = g.u32(handle);
            // The disk full, by the system's own error: the volume the file
            // is on has room, as one with a quota has.
            CHECK(g.call("NtWriteFile", {full, 0, 0, 0, iosb, text, 1, 0}) == 0xC000007F && g.u32(iosb + 4) == 0);
            CHECK(g.call("NtFlushBuffersFile", {full, iosb}) == 0xC000007F);
            CHECK(g.call("NtWriteFile", {full, 0, 0, 0, iosb, text, 1, 0}) == 0xC000007F);
            CHECK(g.call("NtClose", {full}) == 0xC000007F);
        }
#endif
        // Past the end of a file: a write there fills the gap with zeros, a
        // read there is the end of the file and leaves the position where it
        // was, and the size set on the file (FileEndOfFileInformation) grows
        // it with zeros or cuts it short.
        {
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition3\\gap.bin"), iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t gap = g.u32(handle), at = g.alloc(8), eof = g.alloc(8);
            CHECK(g.call("NtWriteFile", {gap, 0, 0, 0, iosb, g.bytes("abc", 3), 3, 0}) == 0);
            g.put32(at, 8);
            g.put32(at + 4, 0);
            CHECK(g.call("NtWriteFile", {gap, 0, 0, 0, iosb, g.bytes("Z", 1), 1, at}) == 0 && g.u32(iosb + 4) == 1);
            std::memset(g.ram.get() + buf, 0xEE, 16);
            g.put32(at, 0);
            CHECK(g.call("NtReadFile", {gap, 0, 0, 0, iosb, buf, 16, at}) == 0 && g.u32(iosb + 4) == 9);
            CHECK(std::memcmp(g.ram.get() + buf, "abc\0\0\0\0\0Z", 9) == 0);
            g.put32(at, 20);
            CHECK(g.call("NtReadFile", {gap, 0, 0, 0, iosb, buf, 4, at}) == 0xC0000011 && g.u32(iosb + 4) == 0);
            CHECK(g.call("NtQueryInformationFile", {gap, iosb, buf, 8, 14}) == 0 && g.u32(buf) == 9);  // position unmoved
            g.put32(eof, 16);
            g.put32(eof + 4, 0);
            CHECK(g.call("NtSetInformationFile", {gap, iosb, eof, 8, 20}) == 0);
            CHECK(g.call("NtQueryInformationFile", {gap, iosb, buf, 24, 5}) == 0 && g.u32(buf + 8) == 16);
            g.put32(eof, 2);
            CHECK(g.call("NtSetInformationFile", {gap, iosb, eof, 8, 20}) == 0);
            g.put32(at, 0);
            CHECK(g.call("NtReadFile", {gap, 0, 0, 0, iosb, buf, 16, at}) == 0 && g.u32(iosb + 4) == 2);
            CHECK(g.call("NtClose", {gap}) == 0);
            host::finish_file_work();
            CHECK(fs::file_size(root / "hdd" / "partition3" / "gap.bin") == 2);
        }
        g.put32(off, 0);
        g.put32(off + 4, 0);  // later raw-device tests use ordinary offsets

        // Formatting a cache partition: the FATX header empties it and sets
        // its cluster size, which the volume then reports.
        fs::create_directories(root / "hdd" / "partition3" / "old");
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\Partition3"), iosb, 0, 0x18}) == 0);
        const uint32_t raw = g.u32(handle), geo = g.alloc(32);
        CHECK(g.call("NtDeviceIoControlFile", {raw, 0, 0, 0, iosb, 0x74004, 0, 0, geo, 32}) == 0);
        CHECK(g.u32(geo) == 0x80000 && g.u32(geo + 8) == 0x2EE00000 && g.u32(geo + 20) == 3);
        std::memset(g.ram.get() + buf, 0, 0x1000);
        std::memcpy(g.ram.get() + buf, "FATX", 4);
        g.put32(buf + 8, 128);  // SectorsPerCluster: 64 KB clusters
        CHECK(g.call("NtWriteFile", {raw, 0, 0, 0, iosb, buf, 0x1000, off}) == 0);
        CHECK(g.call("NtFsControlFile", {raw, 0, 0, 0, iosb, 0x90020, 0, 0, 0, 0}) == 0 && g.call("NtClose", {raw}) == 0);
        CHECK(!fs::exists(root / "hdd" / "partition3" / "old"));
        CHECK(g.call("NtOpenFile", {handle, 0x80100001, g.attributes("\\Device\\Harddisk0\\Partition3\\"), iosb, 3, 0x21}) == 0);
        CHECK(g.call("NtQueryVolumeInformationFile", {g.u32(handle), iosb, buf, 24, 3}) == 0);
        CHECK(g.u32(buf) == 0x2EE00000 / 0x10000 && g.u32(buf + 16) == 128 && g.u32(buf + 20) == 512);
        CHECK(g.call("NtQueryVolumeInformationFile", {g.u32(handle), iosb, buf, 64, 99}) == 0xC0000003);

        // The disc's size: its files in whole sectors and a sector for each folder, the same each time.
        {
            uint32_t sectors = 0;
            for (const auto& entry : fs::recursive_directory_iterator(root / "disc"))
                sectors += fs::is_directory(entry.path()) ? 1 : uint32_t((fs::file_size(entry.path()) + 2047) / 2048);
            CHECK(sectors > 0);
            CHECK(g.call("NtOpenFile", {handle, 0x80100001, g.attributes("\\Device\\CdRom0\\"), iosb, 3, 0x21}) == 0);
            for (int k = 0; k < 2; ++k) {
                g.put32(buf, 0);
                CHECK(g.call("NtQueryVolumeInformationFile", {g.u32(handle), iosb, buf, 24, 3}) == 0);
                CHECK(g.u32(buf) == sectors && g.u32(buf + 8) == 0 && g.u32(buf + 16) == 1 && g.u32(buf + 20) == 2048);
            }
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
        }

        // The configuration area: sectors read back what was written, and zero before.
        CHECK(g.call("NtOpenFile", {handle, 0xC0100000, g.attributes("\\Device\\Harddisk0\\partition0"), iosb, 3, 0x10}) == 0);
        const uint32_t cfg = g.u32(handle);
        g.put32(off, 0x800);
        CHECK(g.call("NtReadFile", {cfg, 0, 0, 0, iosb, buf, 0x200, off}) == 0 && g.u32(buf) == 0);
        g.put32(buf, 0x97315286);
        CHECK(g.call("NtWriteFile", {cfg, 0, 0, 0, iosb, buf, 0x200, off}) == 0);
        g.put32(buf, 0);
        CHECK(g.call("NtReadFile", {cfg, 0, 0, 0, iosb, buf, 0x200, off}) == 0 && g.u32(buf) == 0x97315286);
        CHECK(g.call("NtClose", {cfg}) == 0);
        host::finish_file_work();  // nothing still open on the closer's thread
        fs::remove_all(root, ec);

    }

    // A line of the log is whole at any length.
    {
        const std::filesystem::path path = scratch() / "qilin_host_tests_log.txt";
        std::FILE* f = qilin::open_file(path, "wb");
        CHECK(f != nullptr);
        const auto log = [&](const char* format, ...) {
            va_list arguments;
            va_start(arguments, format);
            qilin::log_whole(f, format, arguments);
            va_end(arguments);
        };
        const std::string edge(1023, 'e'), longer(3000, 'l');
        log("%s %d\n", "short", 7);
        log("%s", edge.c_str());
        log("%s%c", edge.c_str(), '\n');
        log("%s|%u\n", longer.c_str(), 9u);
        std::fclose(f);
        std::ifstream in(path, std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "short 7\n" + edge + edge + "\n" + longer + "|9\n");
        in.close();
        std::filesystem::remove(path);
    }
    // A run that ended partway through a save (its handles dropped here, as a
    // crash or a power cut drops them): the next start puts the save back if
    // it is cut off, and only then. In a data folder so long that the save
    // history's files pass Windows' 260 characters.
    {
        namespace fs = std::filesystem;
        const fs::path root = scratch() / "qilin_host_tests_cut";
        std::error_code ec;
        fs::remove_all(qilin::long_folder(root / std::string(90, 'a')).parent_path(), ec);
        const fs::path hdd = qilin::long_folder(root / std::string(90, 'a') / std::string(90, 'b'));
        fs::create_directories(hdd, ec);
        CHECK(!ec);
        const auto start = [&] { host::register_kernel_io({root, hdd}); };
        start();
        Guest g;
        const uint32_t handle = g.alloc(4), iosb = g.alloc(8);
        const uint32_t name = g.attributes("\\Device\\Harddisk0\\Partition1\\cut.dat");
        const fs::path save = hdd / "partition1" / "cut.dat", history = hdd / "save-history" / "partition1" / "cut.dat";
        const fs::path note = history / ".changing";
        const auto bytes_of = [](const fs::path& p) {
            std::ifstream in(p, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        const auto note_of = [](std::string_view bytes, bool written) {
            uint64_t h = 14695981039346656037ull;
            for (const char b : bytes) h = (h ^ uint8_t(b)) * 1099511628211ull;
            char line[80];
            std::snprintf(line, sizeof line, "qilin change %s %llu %016llx\n", written ? "written" : "before", (unsigned long long)bytes.size(), (unsigned long long)h);
            return line + std::string(bytes);
        };
        const auto write = [&](std::string_view bytes) {  // opened over the old save, and not closed
            CHECK(g.call("NtCreateFile", {handle, 0xC0100000, name, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t out = g.u32(handle);
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, g.bytes(bytes.data(), uint32_t(bytes.size())), uint32_t(bytes.size()), 0}) == 0);
            host::finish_file_work();
            return out;
        };
        CHECK(g.call("NtClose", {write("first save")}) == 0);
        host::finish_file_work();
        CHECK(!fs::exists(note));  // nothing there before it: nothing to put back
        const uint32_t second = write("second save");
        CHECK(fs::exists(note) && bytes_of(history / "1.bin") == "first save");
        CHECK(g.call("NtClose", {second}) == 0);
        host::finish_file_work();
        CHECK(!fs::exists(note) && bytes_of(save) == "second save");
        write("thi");
        (void)qilin::saves::unread_saves().take_note();  // (the checks' before this)
        start();
        CHECK(bytes_of(save) == "second save" && bytes_of(history / "cut-off.bin") == "thi" && !fs::exists(note));
        CHECK(qilin::saves::unread_saves().take_note() == "cut.dat was cut off as the game ended the last time. Its last whole state is back.");
        // As long as before, but never written: zeros.
        write("third save.");
        host::register_kernel_io({root, root / "elsewhere"});  // (the handle dropped; this folder not looked at)
        std::ofstream(save, std::ios::binary) << std::string(11, '\0');
        start();
        CHECK(bytes_of(save) == "second save" && !fs::exists(note));
        // All of it written, the file still open as the run ended; and a
        // shorter save the game had closed: both stay as they are.
        write("fourth save, whole");
        start();
        CHECK(bytes_of(save) == "fourth save, whole" && !fs::exists(note));
        std::ofstream(save, std::ios::binary) << "short";
        std::ofstream(note, std::ios::binary) << "18 0 5\n";  // (as v0.9.0 wrote it)
        start();
        CHECK(bytes_of(save) == "short" && !fs::exists(note));
        // Cut off before the history had its copy (a power cut between the two).
        const std::string whole = "fifth save, whole";
        CHECK(g.call("NtClose", {write(whole)}) == 0);
        host::finish_file_work();
        write("six");
        for (int n = 1; n <= 5; ++n) fs::remove(history / (std::to_string(n) + ".bin"), ec);
        start();
        CHECK(bytes_of(save) == whole && !fs::exists(note));
        // Closed by the game, the disk without all of it: parts missing at its
        // end or in its middle, its size kept or not. Another whole save, of
        // any size, is left alone, and so is one with a note that is damaged.
        const std::string closed = "a save the game closed";
        const auto left = [&](const std::string& now, const std::string& noted) {
            std::ofstream(save, std::ios::binary) << now;
            std::ofstream(note, std::ios::binary) << noted;
            start();
            return fs::exists(note) ? std::string("(the note is there)") : bytes_of(save);
        };
        std::string holed = closed;
        for (size_t k = 7; k < 12; ++k) holed[k] = '\0';
        for (const std::string& now : {closed, holed, closed.substr(0, 9), std::string(), std::string(closed.size(), '\0')})
            CHECK(left(now, note_of(closed, true)) == closed);
        for (const std::string now : {"short", "the one that was before the other"}) CHECK(left(now, note_of(closed, true)) == now);
        CHECK(left("short", note_of(closed, true).substr(0, 40)) == "short");
        // A note left from before, and the game has made a new, shorter save
        // since: over the empty rest of the old one, or as that was gone.
        std::ofstream(save, std::ios::binary | std::ios::trunc).flush();
        std::ofstream(note, std::ios::binary) << note_of(closed, false);
        CHECK(g.call("NtClose", {write("new")}) == 0);
        host::finish_file_work();
        CHECK(!fs::exists(note) && bytes_of(save) == "new");
        fs::remove(save, ec);
        std::ofstream(note, std::ios::binary) << note_of(closed, false);
        write("n");
        start();
        CHECK(bytes_of(save) == "n" && !fs::exists(note));
        // Replaced by another file of the game's, shorter than it: that stays.
        {
            CHECK(g.call("NtClose", {write("a longer save than the next")}) == 0);
            const uint32_t other = g.attributes("\\Device\\Harddisk0\\Partition1\\cut.new");
            CHECK(g.call("NtCreateFile", {handle, 0xC0110000, other, iosb, 0, 0x80, 0, 5, 0x60}) == 0);
            const uint32_t out = g.u32(handle);
            CHECK(g.call("NtWriteFile", {out, 0, 0, 0, iosb, g.bytes("next", 4), 4, 0}) == 0);
            const uint32_t to = g.alloc(16), text = g.bytes("\\Device\\Harddisk0\\Partition1\\cut.dat", 36);
            g.put32(to, 1);
            g.put32(to + 4, 0);
            g.put32(to + 8, 36 | 36 << 16);
            g.put32(to + 12, text);
            CHECK(g.call("NtSetInformationFile", {out, iosb, to, 16, 10}) == 0);
            host::finish_file_work();
            start();
            CHECK(bytes_of(save) == "next" && !fs::exists(note));
        }
        // Deleted meanwhile: it isn't brought back.
        std::ofstream(note, std::ios::binary) << note_of(closed, false);
        fs::remove(save, ec);
        start();
        CHECK(!fs::exists(save) && !fs::exists(note));
        host::register_kernel_io({root, root / "elsewhere"});
        fs::remove_all(hdd.parent_path(), ec);
        fs::remove_all(root, ec);
    }

    // Sections loaded on demand (XeLoadSection, XeUnloadSection): the first
    // load copies the section's file data in and zeroes the rest, the last
    // unload zeroes it again, each counting the section and its shared pages.
    {
        Guest g;
        constexpr uint32_t va = 0x20000;
        const uint32_t header = g.alloc(0x24), head = g.alloc(2), tail = g.alloc(2);
        g.put32(header + 0x18, 0);
        g.put32(header + 0x1C, head);
        g.put32(header + 0x20, tail);
        std::memset(g.ram.get() + va, 0xCC, 0x100);
        host::set_demand_sections({{header, va, 0x100, {'d', 'a', 't', 'a'}}});
        CHECK(g.call("XeLoadSection", {header}) == 0 && g.u32(header + 0x18) == 1);
        CHECK(std::memcmp(g.ram.get() + va, "data", 4) == 0 && g.ram[va + 4] == 0 && g.ram[va + 0xFF] == 0);
        CHECK(g.ram[head] == 1 && g.ram[tail] == 1);
        g.ram[va + 4] = 0x77;  // the game's own change, kept while the section stays loaded
        CHECK(g.call("XeLoadSection", {header}) == 0 && g.u32(header + 0x18) == 2 && g.ram[va + 4] == 0x77 && g.ram[head] == 1);
        CHECK(g.call("XeUnloadSection", {header}) == 0 && g.u32(header + 0x18) == 1 && g.ram[va] == 'd');
        CHECK(g.call("XeUnloadSection", {header}) == 0 && g.u32(header + 0x18) == 0);
        CHECK(g.ram[va] == 0 && g.ram[va + 4] == 0 && g.ram[head] == 0 && g.ram[tail] == 0);
        CHECK(g.call("XeUnloadSection", {header}) == 0xC000000D);  // STATUS_INVALID_PARAMETER: not loaded
        host::set_demand_sections({});
    }

    // SHA-1 and HMAC-SHA1 (the kernel's XcSHA*, XcHMAC): FIPS 180 and RFC 2202 vectors.
    {
        auto hex = [](const std::array<uint8_t, 20>& d) {
            std::string s;
            for (uint8_t b : d) s += strf("%02x", b);
            return s;
        };
        host::Sha1 s;
        s.update(reinterpret_cast<const uint8_t*>("abc"), 3);
        CHECK(hex(s.final()) == "a9993e364706816aba3e25717850c26c9cd0d89d");
        host::Sha1 m;  // a million 'a's, in uneven pieces across block boundaries
        const std::string chunk(997, 'a');
        size_t left = 1000000;
        while (left) {
            const size_t n = std::min(left, chunk.size());
            m.update(reinterpret_cast<const uint8_t*>(chunk.data()), n);
            left -= n;
        }
        CHECK(hex(m.final()) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
        const uint8_t key[20] = {0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
                                 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b};
        CHECK(hex(host::hmac_sha1(key, 20, reinterpret_cast<const uint8_t*>("Hi "), 3, reinterpret_cast<const uint8_t*>("There"), 5)) ==
              "b617318655057264e28bc0b6fb378c8ef146be00");
        const std::string big(80, '\xaa');  // a key longer than a block is hashed first
        CHECK(hex(host::hmac_sha1(reinterpret_cast<const uint8_t*>(big.data()), 80,
                                  reinterpret_cast<const uint8_t*>("Test Using Larger Than Block-Size Key - Hash Key First"), 54)) ==
              "aa4ae5e15272d00e95705637ce8a3b55ed402112");
    }

    // The MMX helpers WMADEC's lifted code uses: arithmetic shifts (past the
    // width, the sign everywhere), saturating packs, pmaddwd.
    {
        namespace mmx = rt::mmx;
        CHECK(mmx::sar<int16_t>(0x8000'7FFF'FFFE'0004ull, 1) == 0xC000'3FFF'FFFF'0002ull);
        CHECK(mmx::sar<int16_t>(0x8000'7FFF'0001'F000ull, 15) == 0xFFFF'0000'0000'FFFFull);
        CHECK(mmx::sar<int16_t>(0x8000'7FFF'0001'F000ull, 40) == 0xFFFF'0000'0000'FFFFull);
        CHECK(mmx::sar<int32_t>(0x8000'0000'0000'0010ull, 4) == 0xF800'0000'0000'0001ull);
        CHECK(mmx::packssdw(0xFFFF'8000'0001'0000ull, 0x0000'0005'FFFF'FFFFull) == 0x0005'FFFF'8000'7FFFull);
        CHECK(mmx::packuswb(0x0100'FFFF'007F'0080ull, 0) == 0x00000000'FF00'7F80ull);
        CHECK(mmx::pmaddwd(0x0002'0003'FFFF'0004ull, 0x0005'0006'0007'0008ull) == (uint64_t(2 * 5 + 3 * 6) << 32 | uint32_t(-7 + 32)));
        CHECK(mmx::add<uint32_t>(0xFFFF'FFFF'0000'0001ull, 0x0000'0001'0000'0001ull) == 0x0000'0000'0000'0002ull);
        // pmaddwd: 0x8000 x 0x8000 twice is 0x80000000 (the sum wraps, as the CPU's), with no signed overflow on the host.
        CHECK(mmx::scalar::pmaddwd(0x8000'8000'8000'8000ull, 0x8000'8000'8000'8000ull) == 0x8000'0000'8000'0000ull);
        CHECK(mmx::pmaddwd(0x8000'8000'8000'8000ull, 0x8000'8000'8000'8000ull) == 0x8000'0000'8000'0000ull);
        // Each operation's host vector instruction against its definition:
        // the edges of every lane (the saturations, the signs) and 200,000
        // random pairs, with every shift count there is.
        {
            uint64_t x = 0x9E3779B97F4A7C15ull;
            auto next = [&] { return x ^= x << 13, x ^= x >> 7, x ^= x << 17; };
            static const uint16_t edges[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFE, 0x7FFF, 0x8000, 0x8001, 0xFF7F, 0xFF80, 0xFFFE, 0xFFFF};
            auto same = [&](uint64_t a, uint64_t b) {
                namespace s = mmx::scalar;
                bool ok = mmx::paddw(a, b) == s::paddw(a, b) && mmx::paddsw(a, b) == s::paddsw(a, b) && mmx::psubusw(a, b) == s::psubusw(a, b) &&
                          mmx::psubsw(a, b) == s::psubsw(a, b) && mmx::pmullw(a, b) == s::pmullw(a, b) && mmx::pmulhw(a, b) == s::pmulhw(a, b) &&
                          mmx::pmaddwd(a, b) == s::pmaddwd(a, b) && mmx::packssdw(a, b) == s::packssdw(a, b) &&
                          mmx::packsswb(a, b) == s::packsswb(a, b) && mmx::packuswb(a, b) == s::packuswb(a, b) &&
                          mmx::pmulhuw(a, b) == s::pmulhuw(a, b);
                ok = ok && mmx::add<uint8_t>(a, b) == s::add<uint8_t>(a, b) && mmx::add<uint16_t>(a, b) == s::add<uint16_t>(a, b) &&
                     mmx::add<uint32_t>(a, b) == s::add<uint32_t>(a, b) && mmx::add<uint64_t>(a, b) == s::add<uint64_t>(a, b) &&
                     mmx::sub<uint8_t>(a, b) == s::sub<uint8_t>(a, b) && mmx::sub<uint16_t>(a, b) == s::sub<uint16_t>(a, b) &&
                     mmx::sub<uint32_t>(a, b) == s::sub<uint32_t>(a, b) && mmx::sub<uint64_t>(a, b) == s::sub<uint64_t>(a, b);
                // The operations this game's code has beyond GBTGhoulies': compares, averages, minimum and maximum, saturating bytes.
                ok = ok && mmx::cmpeq<uint8_t>(a, b) == s::cmpeq<uint8_t>(a, b) && mmx::cmpeq<uint16_t>(a, b) == s::cmpeq<uint16_t>(a, b) &&
                     mmx::cmpeq<uint32_t>(a, b) == s::cmpeq<uint32_t>(a, b) && mmx::cmpgt<int8_t>(a, b) == s::cmpgt<int8_t>(a, b) &&
                     mmx::cmpgt<int16_t>(a, b) == s::cmpgt<int16_t>(a, b) && mmx::cmpgt<int32_t>(a, b) == s::cmpgt<int32_t>(a, b) &&
                     mmx::avg<uint8_t>(a, b) == s::avg<uint8_t>(a, b) && mmx::avg<uint16_t>(a, b) == s::avg<uint16_t>(a, b) &&
                     mmx::min<uint8_t>(a, b) == s::min<uint8_t>(a, b) && mmx::max<uint8_t>(a, b) == s::max<uint8_t>(a, b) &&
                     mmx::min<int16_t>(a, b) == s::min<int16_t>(a, b) && mmx::max<int16_t>(a, b) == s::max<int16_t>(a, b);
                ok = ok && mmx::addsat<uint8_t>(a, b) == s::addsat<uint8_t>(a, b) && mmx::addsat<uint16_t>(a, b) == s::addsat<uint16_t>(a, b) &&
                     mmx::addsat<int8_t>(a, b) == s::addsat<int8_t>(a, b) && mmx::addsat<int16_t>(a, b) == s::addsat<int16_t>(a, b) &&
                     mmx::subsat<uint8_t>(a, b) == s::subsat<uint8_t>(a, b) && mmx::subsat<uint16_t>(a, b) == s::subsat<uint16_t>(a, b) &&
                     mmx::subsat<int8_t>(a, b) == s::subsat<int8_t>(a, b) && mmx::subsat<int16_t>(a, b) == s::subsat<int16_t>(a, b);
                for (const bool high : {false, true})
                    ok = ok && mmx::unpack<uint8_t>(a, b, high) == s::unpack<uint8_t>(a, b, high) &&
                         mmx::unpack<uint16_t>(a, b, high) == s::unpack<uint16_t>(a, b, high) &&
                         mmx::unpack<uint32_t>(a, b, high) == s::unpack<uint32_t>(a, b, high);
                return ok;
            };
            auto shifts = [&](uint64_t a, uint64_t n) {
                namespace s = mmx::scalar;
                return mmx::shl<uint16_t>(a, n) == s::shl<uint16_t>(a, n) && mmx::shl<uint32_t>(a, n) == s::shl<uint32_t>(a, n) &&
                       mmx::shl<uint64_t>(a, n) == s::shl<uint64_t>(a, n) && mmx::shr<uint16_t>(a, n) == s::shr<uint16_t>(a, n) &&
                       mmx::shr<uint32_t>(a, n) == s::shr<uint32_t>(a, n) && mmx::shr<uint64_t>(a, n) == s::shr<uint64_t>(a, n) &&
                       mmx::sar<int16_t>(a, n) == s::sar<int16_t>(a, n) && mmx::sar<int32_t>(a, n) == s::sar<int32_t>(a, n);
            };
            bool pairs = true, counts = true;
            for (const uint16_t e1 : edges)
                for (const uint16_t e2 : edges) {
                    const uint64_t a = uint64_t(e1) * 0x0001'0001'0001'0001ull, b = uint64_t(e2) | uint64_t(e2) << 16 | uint64_t(e1) << 32 | uint64_t(e2) << 48;
                    pairs = pairs && same(a, b) && same(b, a);
                }
            for (int k = 0; k < 200000; ++k) {
                const uint64_t a = next(), b = next();
                pairs = pairs && same(a, b);
                counts = counts && shifts(a, uint64_t(k) % 70) && shifts(b, k % 1000 == 0 ? next() : uint64_t(k) % 33);
            }
            CHECK(pairs);
            CHECK(counts);
        }
    }

    // Times and their fields (RtlTimeToTimeFields, RtlTimeFieldsToTime).
    {
        host::register_kernel();
        Guest g;
        // DbgPrint: the message put together, the arguments left for the caller to take off (cdecl), and success; a
        // string that isn't there is no fault.
        {
            const auto print = [&](std::initializer_list<uint32_t> args) {
                const uint32_t at = 0xF0000 - 4 * uint32_t(args.size() + 1);
                g.c.esp = at;
                g.put32(at, 0x5555);
                uint32_t k = 4;
                for (const uint32_t a : args) g.put32(at + (k += 4) - 4, a);
                const std::string text = host::debug_print_text(g.c);
                g.c.eax = 0x1234;
                rt::call_unlifted(g.c, host::kernel_addr(8));
                CHECK(g.c.eax == 0 && g.c.ret_to == 0x5555 && g.c.esp == at + 4);
                return text;
            };
            const auto text = [&](const std::string& s) { return g.bytes(s.c_str(), uint32_t(s.size() + 1)); };
            CHECK(print({text("hello\n")}) == "hello\n");
            CHECK(print({text("%s: %d of %u, %04x %c 100%%\n"), text("pool"), uint32_t(-3), 7, 0xAB, 'z'}) == "pool: -3 of 7, ab z 100%\n");
            CHECK(print({text("a %f b %d"), 1, 2, 3}) == "a %f b %d");
            CHECK(print({0}).empty() && print({0x7FFE1230}).empty() && print({0xFFFFFFFC}).empty());
            CHECK(print({text("[%s] [%s]"), 0x7FFE1230, 0}) == "[] [(null)]");
            CHECK(print({text("%")}) == "%");
            print({text("a check failed\n")});
            CHECK(host::failed_check_text(0x14FF9F).ends_with("; its last message: a check failed"));
            for (int k = 0; k < 40; ++k) print({text("again")});
        }
        const uint32_t time = g.alloc(8), fields = g.alloc(16), back = g.alloc(8);
        auto put64 = [&](uint32_t a, uint64_t value) { std::memcpy(g.ram.get() + a, &value, 8); };
        auto get64 = [&](uint32_t a) { uint64_t value; std::memcpy(&value, g.ram.get() + a, 8); return value; };
        auto field = [&](uint32_t k) { uint16_t value; std::memcpy(&value, g.ram.get() + fields + 2 * k, 2); return unsigned(value); };
        auto is = [&](unsigned y, unsigned mo, unsigned d, unsigned h, unsigned mi, unsigned s, unsigned ms, unsigned wd) {
            return field(0) == y && field(1) == mo && field(2) == d && field(3) == h && field(4) == mi && field(5) == s && field(6) == ms && field(7) == wd;
        };
        put64(time, 0);
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(1601, 1, 1, 0, 0, 0, 0, 1));  // a Monday
        put64(time, ~uint64_t(0));  // before 1601 (an unset FILETIME): the earliest, not a stop
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(1601, 1, 1, 0, 0, 0, 0, 1));
        put64(time, 116444736000000000ull);    // the Unix epoch
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(1970, 1, 1, 0, 0, 0, 0, 4));  // a Thursday
        put64(time, 116444736000000000ull + 951782399ull * 10000000ull + 9990000ull);  // 2000-02-28 23:59:59.999
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(2000, 2, 28, 23, 59, 59, 999, 1));
        CHECK((g.call("RtlTimeFieldsToTime", {fields, back}) & 0xFF) == 1 && get64(back) == get64(time));
        put64(time, get64(time) + 10000);  // a millisecond later: the leap day of a year divisible by 400
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(2000, 2, 29, 0, 0, 0, 0, 2));
        CHECK((g.call("RtlTimeFieldsToTime", {fields, back}) & 0xFF) == 1 && get64(back) == get64(time));
        put64(time, 116444736000000000ull + 1064594583ull * 10000000ull);  // 2003-09-26 16:43:03, a Friday
        g.call("RtlTimeToTimeFields", {time, fields});
        CHECK(is(2003, 9, 26, 16, 43, 3, 0, 5));
        // Not a date: 1900 had no 29 February; month 13.
        const uint16_t bad1[8] = {1900, 2, 29, 0, 0, 0, 0, 0}, bad2[8] = {2003, 13, 1, 0, 0, 0, 0, 0};
        put64(back, 0x1234);
        std::memcpy(g.ram.get() + fields, bad1, 16);
        CHECK((g.call("RtlTimeFieldsToTime", {fields, back}) & 0xFF) == 0 && get64(back) == 0x1234);
        std::memcpy(g.ram.get() + fields, bad2, 16);
        CHECK((g.call("RtlTimeFieldsToTime", {fields, back}) & 0xFF) == 0);
    }

    // The whole user section of the settings (XC_MAX_OS) agrees with the
    // single settings it holds: language, video, the parental controls, the
    // misc flags and the DVD region (0 there was a region-free console).
    {
        host::register_kernel();
        Guest g;
        const uint32_t type = g.alloc(4), section = g.alloc(0x60), one = g.alloc(4), length = g.alloc(4);
        std::memset(g.ram.get() + section, 0xCC, 0x60);
        CHECK(g.call("ExQueryNonVolatileSetting", {0xFF, type, section, 0x60, length}) == 0);
        CHECK(g.u32(type) == 3 && g.u32(length) == 0x60);
        const std::pair<uint32_t, uint32_t> settings[] = {{0x007, 0x30}, {0x008, 0x34}, {0x00A, 0x3C}, {0x00B, 0x40},
                                                          {0x00C, 0x44}, {0x011, 0x58}, {0x012, 0x5C}};
        for (const auto& [index, offset] : settings) {
            CHECK(g.call("ExQueryNonVolatileSetting", {index, type, one, 4, length}) == 0);
            CHECK(g.u32(section + offset) == g.u32(one));
        }
        CHECK(g.u32(section + 0x5C) == 1);  // DVD region 1, as the single setting says
        // The player's time zone, in the section and one setting at a time.
        constexpr uint32_t zone_at[] = {0x04, 0x08, 0x18, 0x28, 0x0C, 0x1C, 0x2C};
        for (uint32_t index = 0; index < 7; ++index) {
            CHECK(g.call("ExQueryNonVolatileSetting", {index, type, one, 4, length}) == 0);
            CHECK(g.u32(section + zone_at[index]) == g.u32(one));
        }
        CHECK(std::abs(int32_t(g.u32(section + 0x04))) <= 14 * 60);
        CHECK((g.u32(section + 0x18) == 0) == (g.u32(section + 0x1C) == 0));  // both changes, or neither
        CHECK(g.ram[section + 0x18] <= 12 && g.ram[section + 0x19] <= 5 && g.ram[section + 0x1A] <= 6 && g.ram[section + 0x1B] <= 23);
    }

    // Virtual time (last: it can't be switched off): still until the guest
    // moves it, by work and by jumps, never back; the system time from
    // 2001-11-15 (100 ns since 1601); rdtsc's reads cost a little each.
    // A real DirectSound mixer starts on another thread and must be joined
    // before its guest RAM goes away. Shutdown finalises the capture, twice safely.
    {
        const auto wav_path = std::filesystem::temp_directory_path() / (std::to_string(std::random_device{}()) + "-roadrage-mixer.wav");
        Guest guest;
        guest.ram = std::make_unique<uint8_t[]>(16 * 1024 * 1024);
        guest.c.mem = guest.ram.get(); guest.c.mem_size = 16 * 1024 * 1024;
        host::vm().init(guest.ram.get(), 0x10000, 0x80000);
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
        qilin::platform::AudioOut speakers;
        CHECK(speakers.start(48000, 2));
        host::register_dsound(qilin::utf8_path(wav_path), &speakers);
        host::register_hle(0x18183E, "XAudioCalculatePitch (test stand-in)", fake_calculate_pitch);
        const auto* create = host::xdk_symbol("DirectSoundCreate");
        CHECK(create != nullptr);
        if (create) {
            const uint32_t device_out = guest.alloc(4);
            CHECK(guest.call_xdk("DirectSoundCreate", {0, device_out, 0}) == 0);
            const uint32_t device = guest.u32(device_out);
            // 5.1 chosen while the game runs reaches its 3D calculator's
            // speaker setting, and stereo after it.
            const auto surround_settings = [&] {
                int n = 0;
                for (uint32_t at = 0; at < guest.c.mem_size; at += 4) n += guest.u32(at) == 0x00010002u;
                return n;
            };
            CHECK(!host::audio_surround() && surround_settings() == 0);
            host::set_audio_channels(6);
            CHECK(speakers.channels() == 6 && host::audio_surround() && surround_settings() == 1);
            host::set_audio_channels(2);
            CHECK(speakers.channels() == 2 && !host::audio_surround() && surround_settings() == 0);
            const uint32_t desc = guest.alloc(24), format = guest.alloc(18), result = guest.alloc(4);

            guest.put32(format, 1 | (1u << 16));  // PCM, mono
            guest.put32(format + 4, 22050); guest.put32(format + 8, 22050);
            guest.put32(format + 12, 1 | (8u << 16));  // 8-bit, one byte per frame
            guest.put32(desc, 24); guest.put32(desc + 12, format);
            for (const uint32_t bytes : {1u, 2u, 3u, 5u, 6u, 7u, 4099u}) {
                guest.put32(desc + 8, bytes);
                uint32_t owned = 0;
                const auto reserved = host::vm().reserved_bytes();
                uint64_t after_first = 0;
                for (int reuse = 0; reuse < 2; ++reuse) {
                    std::vector<uint32_t> previous;
                    for (uint32_t at = 0x10000; at < 0x80000; at += 0x1000)
                        if (host::vm().region_size(at)) previous.push_back(at);
                    CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {device, desc, result, 0}) == 0);
                    const uint32_t handle = guest.u32(result);
                    uint32_t data = owned;
                    if (!reuse) {
                        unsigned added = 0;
                        for (uint32_t at = 0x10000; at < 0x80000; at += 0x1000)
                            if (host::vm().region_size(at) && std::find(previous.begin(), previous.end(), at) == previous.end()) { data = at; ++added; }
                        CHECK(added == 1);
                        owned = data; after_first = host::vm().reserved_bytes();
                    } else CHECK(host::vm().reserved_bytes() == after_first);
                    CHECK(data >= 0x10000 && uint64_t(data) + bytes <= 0x80000 && after_first >= reserved);
                    CHECK(std::all_of(guest.ram.get() + data, guest.ram.get() + data + bytes, [](uint8_t b) { return b == 0; }));
                    std::memset(guest.ram.get() + data, 0xA5, bytes);
                    CHECK(guest.call_xdk("IDirectSoundBuffer_Release", {handle}) == 0);
                }
            }
            // SetBufferData can allocate, replace, detach, and fail without
            // keeping the previous voice or exposing borrowed storage as owned.
            guest.put32(desc + 8, 0);
            CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {device, desc, result, 0}) == 0);
            const uint32_t buffer = guest.u32(result), pointer = guest.alloc(4), length = guest.alloc(4);
            const uint32_t status = guest.alloc(4);
            const auto lock_all = [&] {
                CHECK(guest.call_xdk("IDirectSoundBuffer_Lock", {buffer, 0, 0, pointer, length, 0, 0, 2}) == 0);
                return guest.u32(pointer);
            };
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, 13}) == 0);
            uint32_t data = lock_all();
            CHECK(data && guest.u32(length) == 13);
            CHECK(std::all_of(guest.ram.get() + data, guest.ram.get() + data + 13, [](uint8_t b) { return b == 0; }));
            std::memset(guest.ram.get() + data, 0xA5, 13);
            CHECK(guest.call_xdk("IDirectSoundBuffer_Play", {buffer, 0, 0, 1}) == 0);
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, 13}) == 0);
            CHECK(guest.call_xdk("IDirectSoundBuffer_GetStatus", {buffer, status}) == 0 && guest.u32(status) == 0);
            data = lock_all();
            CHECK(std::all_of(guest.ram.get() + data, guest.ram.get() + data + 13, [](uint8_t b) { return b == 0; }));
            const uint32_t borrowed = guest.alloc(31);
            std::memset(guest.ram.get() + borrowed, 0x66, 31);
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, borrowed, 31}) == 0);
            CHECK(lock_all() == borrowed && guest.u32(length) == 31 && guest.ram[borrowed] == 0x66);
            const uint32_t too_large = uint32_t(guest.c.mem_size) + 1;
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, too_large}) == 0x8007000E);
            CHECK(guest.call_xdk("IDirectSoundBuffer_GetStatus", {buffer, status}) == 0 && guest.u32(status) == 0);
            CHECK(lock_all() == 0 && guest.u32(length) == too_large);
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, too_large}) == 0);
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, 0x6C000}) == 0);
            data = lock_all();
            CHECK(data >= 0x10000 && data + 0x6C000 <= 0x80000 && guest.u32(length) == 0x6C000);
            CHECK(guest.ram[borrowed] == 0x66);
            CHECK(guest.call_xdk("IDirectSoundBuffer_SetBufferData", {buffer, 0, 0}) == 0);
            CHECK(guest.call_xdk("IDirectSoundBuffer_Release", {buffer}) == 0);
            guest.put32(desc + 8, too_large);
            guest.put32(result, 0x12345678);
            CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {device, desc, result, 0}) == 0x8007000E && guest.u32(result) == 0);
            // A live buffer retains its parent independently of both public
            // reference counts. Recreating that interface must reuse it.
            guest.put32(desc + 8, 64); guest.put32(desc + 16, 3);
            CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {device, desc, result, 0}) == 0);
            uint32_t live = guest.u32(result);
            CHECK(guest.call_xdk("IDirectSound_AddRef", {device}) == 4);
            CHECK(guest.call_xdk("IDirectSound_Release", {device}) == 3);
            CHECK(guest.call_xdk("IDirectSound_Release", {device}) == 2);
            CHECK(guest.call_xdk("DirectSoundCreate", {0, device_out, 0}) == 0 && guest.u32(device_out) == device);
            CHECK(guest.call_xdk("IDirectSound_Release", {device}) == 2);
            auto play_level = [&](uint32_t handle, uint8_t level) {
                CHECK(guest.call_xdk("IDirectSoundBuffer_Lock", {handle, 0, 64, pointer, length, 0, 0, 2}) == 0);
                CHECK(guest.u32(length) == 64);
                std::memset(guest.ram.get() + guest.u32(pointer), level, 64);
                CHECK(guest.call_xdk("IDirectSoundBuffer_Play", {handle, 0, 0, 1}) == 0);
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                host::pump_audio(guest.c);
            };
            play_level(live, 0xC0);
            CHECK(guest.call_xdk("IDirectSoundBuffer_Release", {live}) == 0);
            CHECK(host::vm().reserved_bytes() == 0);
            CHECK(guest.call_xdk("DirectSoundDoWork", {}) == 0);

            // An allocation failure leaves the caller's output untouched,
            // and a later create wakes the existing process mixer.
            const uint32_t occupied = host::vm().reserve(0x10000, 0x70000, 4, false);
            CHECK(occupied == 0x10000);
            guest.put32(device_out, 0x12345678);
            CHECK(guest.call_xdk("DirectSoundCreate", {0, device_out, 0}) == 0x8007000E && guest.u32(device_out) == 0x12345678);
            CHECK(host::vm().release(occupied));
            CHECK(guest.call_xdk("DirectSoundCreate", {0, device_out, 0}) == 0);
            const uint32_t recreated = guest.u32(device_out);
            const auto device_bytes = host::vm().reserved_bytes();
            guest.put32(desc + 4, 0x10); guest.put32(desc + 8, 0x6E000);
            CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {recreated, desc, result, 0}) == 0x8007000E && guest.u32(result) == 0);
            CHECK(host::vm().reserved_bytes() == device_bytes);
            guest.put32(desc + 4, 0); guest.put32(desc + 8, 64);
            CHECK(guest.call_xdk("IDirectSound_CreateSoundBuffer", {recreated, desc, result, 0}) == 0);
            live = guest.u32(result);
            play_level(live, 0x40);
            CHECK(guest.call_xdk("IDirectSoundBuffer_Release", {live}) == 0);
            CHECK(guest.call_xdk("IDirectSound_Release", {recreated}) == 0);
            CHECK(host::vm().reserved_bytes() == 0);
        }
        host::shutdown_dsound(); host::shutdown_dsound();
        CHECK(std::filesystem::file_size(wav_path) > 44);
        std::ifstream wave(wav_path, std::ios::binary);
        char riff[4]{}; wave.read(riff, 4);
        CHECK(std::memcmp(riff, "RIFF", 4) == 0);
        wave.seekg(44);
        bool positive = false, negative = false;
        for (int16_t sample; wave.read(reinterpret_cast<char*>(&sample), sizeof sample);) {
            positive |= sample > 64;
            negative |= sample < -64;
        }
        CHECK(positive && negative);  // the second device didn't truncate the capture
        wave.close();
        std::filesystem::remove(wav_path);
    }

    // Another run in the same process has a device of its own, which plays from
    // its own guest's memory: it went on with the last one's, freed by then,
    // and would fall wherever the new guest's isn't given the same place.
    {
        Guest last, guest;  // (both there, so at two places)
        for (Guest* g : {&last, &guest}) {
            g->ram = std::make_unique<uint8_t[]>(16 * 1024 * 1024);
            g->c.mem = g->ram.get(); g->c.mem_size = 16 * 1024 * 1024;
        }
        const auto run = [&](Guest& g, uint8_t high, uint8_t low, const std::filesystem::path& wav) {
            host::vm().init(g.ram.get(), 0x10000, 0x80000);
            host::register_dsound(qilin::utf8_path(wav), nullptr);
            const uint32_t desc = g.alloc(24), format = g.alloc(18), result = g.alloc(4), samples = g.alloc(4096);
            for (uint32_t i = 0; i < 4096; ++i) g.ram[samples + i] = i & 32 ? high : low;
            g.put32(format, 1 | (1u << 16));  // PCM, mono, 8-bit
            g.put32(format + 4, 22050), g.put32(format + 8, 22050), g.put32(format + 12, 1 | (8u << 16));
            g.put32(desc, 24), g.put32(desc + 12, format);
            CHECK(g.call_xdk("DirectSoundCreate", {0, result, 0}) == 0);
            const uint32_t device = g.u32(result);
            CHECK(g.call_xdk("IDirectSound_CreateSoundBuffer", {device, desc, result, 0}) == 0);
            const uint32_t sound = g.u32(result);
            CHECK(g.call_xdk("IDirectSoundBuffer_SetBufferData", {sound, samples, 4096}) == 0);
            CHECK(g.call_xdk("IDirectSoundBuffer_Play", {sound, 0, 0, 1}) == 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            host::pump_audio(g.c);
            host::shutdown_dsound();  // (with the device and its buffer still held)
            host::pump_audio(g.c);  // nothing more is mixed
            std::ifstream in(wav, std::ios::binary);
            in.seekg(44);
            int loudest = 0;
            for (int16_t sample; in.read(reinterpret_cast<char*>(&sample), sizeof sample);) loudest = std::max(loudest, std::abs(int(sample)));
            in.close();
            std::error_code gone;
            CHECK(std::filesystem::remove(wav, gone));  // (each run has its capture)
            return loudest;
        };
        CHECK(run(last, 0x80, 0x80, scratch() / "last-run.wav") == 0);
        CHECK(run(guest, 0xC0, 0x40, scratch() / "this-run.wav") > 1000);
        CHECK(run(last, 0x80, 0x80, scratch() / "next-run.wav") == 0);  // (nothing of the one before's)
    }

    {
        host::clock::use_virtual();
        const auto t0 = host::clock::now();
        CHECK(host::clock::is_virtual() && host::clock::now() == t0);
        host::clock::spend(std::chrono::microseconds(3));
        CHECK(host::clock::now() - t0 == std::chrono::microseconds(3));
        host::clock::advance_to(t0 + std::chrono::milliseconds(10));
        host::clock::advance_to(t0 + std::chrono::milliseconds(5));  // no going back
        CHECK(host::clock::now() - t0 == std::chrono::milliseconds(10));
        CHECK(host::clock::system_time() == 126502560000000000LL + 10 * 10000);
        const uint64_t a = rt::rdtsc(0), b = rt::rdtsc(0);
        CHECK(a > 0 && b > a && b - a < 1000);  // 20 ns of work at 733 MHz: about 15 ticks

        Guest g;
        const auto performance_count = [&g] {
            const uint32_t low = g.call("KeQueryPerformanceCounter", {});
            return (uint64_t(g.c.edx) << 32) | low;
        };
        const uint64_t first = performance_count();
        CHECK(performance_count() > first);
        const uint32_t interrupt_low = g.call("KeQueryInterruptTime", {});
        CHECK(((uint64_t(g.c.edx) << 32) | interrupt_low) == host::sched::interrupt_time());
        // The drive's queue of requests, as CancelIo walks it: empty, so its head points at itself.
        const uint32_t channel = g.alloc(256), queue = channel + 0x28;
        host::init_kernel_data(g.c, 357, channel);
        CHECK(g.u32(queue) == queue && g.u32(queue + 4) == queue);
    }

#if !defined(_WIN32)
    // A stop over a failed driver (the renderer's notify_stop) stops the
    // controllers' motors as rt::trap does, and only the first of the two.
    {
        int out[2];
        CHECK(pipe(out) == 0);
        const pid_t child = fork();
        if (child == 0) {
            dup2(out[1], 2);
            host::at_stop([] { std::fputs("motors stopped\n", stderr); });
            qilin::notify_stop("the driver failed");
            std::fputs("then ", stderr);
            rt::trap(0x1234, "a test's stop");
        }
        close(out[1]);
        std::string text;
        char buf[256];
        for (ssize_t n; (n = read(out[0], buf, sizeof buf)) > 0;) text.append(buf, size_t(n));
        close(out[0]);
        int status = 0;
        waitpid(child, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3);
        const size_t motors = text.find("motors stopped"), then = text.find("then ");
        CHECK(motors != std::string::npos && then != std::string::npos && motors < then);
        CHECK(text.find("motors stopped", then) == std::string::npos);
        CHECK(text.find("stopped at 00001234: a test's stop") != std::string::npos);
    }
    // An access to guest memory that isn't mapped stops the runtime, naming
    // the guest address (guest_ram.cpp's fault handler), in a child process.
    {
        int out[2];
        CHECK(pipe(out) == 0);
        const pid_t child = fork();
        if (child == 0) {
            dup2(out[1], 2);
            std::string why;
            uint8_t* base = host::map_guest_ram(0x100000, &why);
            if (!base) std::_Exit(10);
            base[0x1234] = 1;                                  // RAM: fine
            volatile uint8_t* past = base + 0x7FFE1230u;       // the virtual memory, not committed
            *past = 1;
            std::_Exit(11);                                    // not reached
        }
        close(out[1]);
        std::string text;
        char buf[256];
        for (ssize_t n; (n = read(out[0], buf, sizeof buf)) > 0;) text.append(buf, size_t(n));
        close(out[0]);
        int status = 0;
        waitpid(child, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3);
        CHECK(text.find("guest memory access at 7FFE1230") != std::string::npos);
    }
    // A write to read-only data (protect_guest_pages: the XBE's read-only
    // sections) stops the runtime, naming the address as read-only data;
    // reading there is fine.
    {
        int out[2];
        CHECK(pipe(out) == 0);
        const pid_t child = fork();
        if (child == 0) {
            dup2(out[1], 2);
            std::string why;
            uint8_t* base = host::map_guest_ram(0x100000, &why);
            if (!base) std::_Exit(10);
            base[0x20010] = 7;
            if (!host::protect_guest_pages(0x1F800, 0x22000, &why)) std::_Exit(12);  // whole host pages only
            base[0x1F900] = 1;                                 // the partial page before stays writable
            if (base[0x20010] != 7) std::_Exit(13);            // reads still work
            volatile uint8_t* ro = base + 0x20010u;
            *ro = 1;
            std::_Exit(11);                                    // not reached
        }
        close(out[1]);
        std::string text;
        char buf[256];
        for (ssize_t n; (n = read(out[0], buf, sizeof buf)) > 0;) text.append(buf, size_t(n));
        close(out[0]);
        int status = 0;
        waitpid(child, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3);
        CHECK(text.find("wrote to read-only data at 00020010") != std::string::npos);
    }
    // A wrapped register + displacement that faults (here a write to a
    // read-only page in RAM's first 64 KB, protected in the wrap view too)
    // names the wrapped address and says it wrapped.
    {
        int out[2];
        CHECK(pipe(out) == 0);
        const pid_t child = fork();
        if (child == 0) {
            dup2(out[1], 2);
            std::string why;
            uint8_t* base = host::map_guest_ram(0x100000, &why);
            if (!base || !host::protect_guest_pages(0, 0x10000, &why)) std::_Exit(10);
            volatile uint8_t* wrapped = base + (uint64_t(1) << 32) + 0x1010;
            *wrapped = 1;
            std::_Exit(11);                                    // not reached
        }
        close(out[1]);
        std::string text;
        char buf[256];
        for (ssize_t n; (n = read(out[0], buf, sizeof buf)) > 0;) text.append(buf, size_t(n));
        close(out[0]);
        int status = 0;
        waitpid(child, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3);
        CHECK(text.find("guest memory access at 00001010 (register + displacement past 4 GB") != std::string::npos);
    }
#endif

    // Texture packs (texture_packs.hpp): names both ways, the hash a file
    // format (fixed values), the mip chain, and a dump read back as a
    // replacement through the worker.
    {
        CHECK(host::pack_name(64, 32, 0x0123456789abcdefull) == "64x32_0123456789abcdef.png");
        uint32_t w = 0, h = 0;
        uint64_t hash = 0;
        CHECK(host::pack_hash("64x32_0123456789ABCDEF.PNG", w, h, hash) && w == 64 && h == 32 && hash == 0x0123456789abcdefull);
        CHECK(!host::pack_hash("64x32_0123456789abcde.png", w, h, hash) && !host::pack_hash("64x32_0123456789abcdef.bmp", w, h, hash) &&
              !host::pack_hash("frame_00001.png", w, h, hash));
        uint8_t bytes[40];
        for (uint8_t i = 0; i < 40; ++i) bytes[i] = uint8_t(i + 1);
        // Names already in packs depend on these values: they must never change.
        CHECK(host::pack_bytes_hash(bytes, sizeof bytes) == 0x4d63b54a1debcf63ull);
        const uint64_t key = host::pack_key(host::pack_bytes_hash(bytes, sizeof bytes), 0x00062129, 0, 0);
        CHECK(key == 0x63fdebc7a435d53dull);
        CHECK(key != host::pack_key(host::pack_bytes_hash(bytes, sizeof bytes), 0x00062128, 0, 0));
        CHECK(key != host::pack_key(host::pack_bytes_hash(bytes, sizeof bytes), 0x00062129, 1, 0));
        CHECK(key != host::pack_key(host::pack_bytes_hash(bytes, sizeof bytes), 0x00062129, 0, 1));
        CHECK(host::pack_bytes_hash(bytes, sizeof bytes) != host::pack_bytes_hash(bytes, sizeof bytes - 1));
        std::vector<uint32_t> px = {0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u, 0, 0, 0, 0};  // 4x2
        host::mip_chain(px, 4, 2, 3);
        CHECK(px.size() == 8 + 2 + 1);
        CHECK(px[8] == 0x00004040u && px[9] == 0x40400000u && px[10] == 0x20202020u);

        // DDS: DXT1 with a clear texel, DXT5's alpha, 32-bit BGRX, and what can't be read says why.
        {
            const auto dds = [](uint32_t dw, uint32_t dh, const char* code, std::initializer_list<uint8_t> body) {
                std::vector<uint8_t> f(128);
                const auto put = [&](size_t at, uint32_t given) { std::memcpy(&f[at], &given, 4); };
                std::memcpy(f.data(), "DDS ", 4), put(4, 124), put(12, dh), put(16, dw);
                if (*code) put(80, 4), std::memcpy(&f[84], code, 4);
                else put(80, 0x40), put(88, 32), put(92, 0xFF0000), put(96, 0xFF00), put(100, 0xFF);
                f.insert(f.end(), body);
                return f;
            };
            std::vector<uint32_t> rgba;
            std::string why;
            // c0 (0) <= c1 (red): texels 0, 1, 2, 3 of the first row take each of the four; 3 is clear.
            CHECK(host::dds_pixels(dds(3, 1, "DXT1", {0, 0, 0x00, 0xF8, 0xE4, 0, 0, 0}), w, h, rgba, why) && w == 3 && h == 1);
            CHECK(rgba == std::vector<uint32_t>({0xFF000000u, 0xFF0000FFu, 0xFF00007Fu}));
            CHECK(host::dds_pixels(dds(4, 1, "DXT1", {0, 0, 0x00, 0xF8, 0xE4, 0, 0, 0}), w, h, rgba, why) && rgba[3] == 0);
            // DXT5: alpha 255 and 0, texel 1 the second, texel 2 a seventh down; blue throughout.
            CHECK(host::dds_pixels(dds(3, 1, "DXT5", {255, 0, 0x88, 0, 0, 0, 0, 0, 0x1F, 0, 0x1F, 0, 0, 0, 0, 0}), w, h, rgba, why));
            CHECK(rgba == std::vector<uint32_t>({0xFFFF0000u, 0x00FF0000u, 0xDAFF0000u}));
            {   // BC7 (DXGI 98), mode 6 with both its ends the same: one plain red; and one it can't read.
                std::vector<uint8_t> f = dds(3, 2, "DX10", {98, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
                const uint64_t low = 0x40 | uint64_t(0x3FFF) << 7 | uint64_t(0x3FFF) << 49 | uint64_t(1) << 63;
                for (int k = 0; k < 8; ++k) f.push_back(uint8_t(low >> (8 * k)));
                f.push_back(1), f.resize(f.size() + 7);
                CHECK(host::dds_pixels(f, w, h, rgba, why) && rgba == std::vector<uint32_t>(6, 0xFF0101FFu));
                f[128] = 95;
                CHECK(!host::dds_pixels(f, w, h, rgba, why) && why.contains("BC7"));
            }
            CHECK(host::dds_pixels(dds(1, 1, "", {1, 2, 3, 0}), w, h, rgba, why) && rgba == std::vector<uint32_t>({0xFF010203u}));
            CHECK(!host::dds_pixels(dds(8, 8, "DXT1", {0, 0, 0, 0, 0, 0, 0, 0}), w, h, rgba, why) && why == "it is cut short");
            CHECK(!host::dds_pixels(dds(4, 4, "ATI2", {}), w, h, rgba, why) && why.contains("DXT5"));
            CHECK(!host::dds_pixels(std::vector<uint8_t>(200), w, h, rgba, why) && why.contains("isn't a DDS"));
            CHECK(host::pack_hash("64x32_0123456789abcdef.dds", w, h, hash) && w == 64);
        }

        // A race without its HUD: the map's viewport and the pieces go; a fade, a player's half and the whole view stay.
        CHECK(host::hud::inset_view({45, 170, 315, 440}, 640, 480) && !host::hud::inset_view({0, 640, 0, 240}, 640, 480) && !host::hud::inset_view({0, 320, 0, 480}, 640, 480));
        CHECK(host::hud::race_piece({500, 620, 20, 60}, 640, 480) && host::hud::race_piece({0, 640, 400, 440}, 640, 480));
        CHECK(!host::hud::race_piece({-1, 641, -1, 481}, 640, 480) && !host::hud::race_piece({0, 320, 0, 480}, 640, 480) && !host::hud::race_piece({0, 640, 0, 240}, 640, 480));
        const std::filesystem::path dir = scratch() / "qilin_texture_packs_test";
        // A picture 6x3: every level down to one pixel too. (It had the largest alone, and glittered.)
        {
            std::filesystem::create_directories(dir);
            const std::string odd = host::pack_name(4, 4, 5);
            host::TexturePacks packs;
            packs.configure({}, dir);
            (void)packs.update();
            packs.dump(odd, 6, 3, std::vector<uint32_t>(18, 0xFF336699u));
            packs.wait_idle();
            packs.configure(dir, {});
            CHECK(packs.update() && !packs.replacement(odd, true));
            packs.wait_idle();
            (void)packs.update();
            const host::PackImage* p = packs.replacement(odd, true);
            CHECK(p && p->width == 6 && p->levels == 3 && p->pixels == std::vector<uint32_t>(18 + 3 + 1, 0xFF336699u));
        }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        const std::string name = host::pack_name(4, 2, key);
        {
            host::TexturePacks packs;
            CHECK(!packs.update() && !packs.active());
            packs.configure({}, dir / "dump");
            CHECK(packs.update() && packs.active() && packs.dumping() && packs.generation() == 1);
            CHECK(packs.want_dump(name));
            packs.dump(name, 4, 2, std::vector<uint32_t>(px.begin(), px.begin() + 8));
            CHECK(!packs.want_dump(name));
            packs.wait_idle();
            CHECK(std::filesystem::is_regular_file(dir / "dump" / name));
            // The dump as a pack: in a folder in the load folder, read on the worker.
            std::filesystem::create_directories(dir / "load" / "sub", ec);
            std::filesystem::copy_file(dir / "dump" / name, dir / "load" / "sub" / name, ec);
            packs.configure(dir / "load", {});
            CHECK(packs.update() && packs.has(name) && !packs.dumping());
            CHECK(packs.replacement(name, true) == nullptr);  // asked for
            packs.wait_idle();
            CHECK(!packs.update() && packs.ready(name));
            const host::PackImage* p = packs.replacement(name, true);
            CHECK(p && p->width == 4 && p->height == 2 && p->levels == 3 && p->pixels == px);
            CHECK(packs.replaced() == 1);
            // Dumping switched on alone: the textures are decoded again (a new
            // generation), the replacements read so far kept.
            packs.configure(dir / "load", dir / "dump2");
            CHECK(packs.update() && packs.dumping() && packs.has(name) && packs.ready(name) && packs.generation() == 3);
            // Reload: what was read is dropped, the folder read again.
            std::ofstream(dir / "load" / "pack.7z") << "packed";
            std::ofstream(dir / "load" / "grass.png") << "no name of a texture's";
            packs.reload();
            CHECK(packs.update() && packs.has(name) && !packs.ready(name) && packs.generation() == 4);
            const auto found = platform::found_files().textures();
            CHECK(found.read && found.used == 1 && found.misnamed == 1 && found.archives == std::vector<std::string>{"pack.7z"});
            // A file that isn't a PNG: said in the log, the game's own texture stays.
            std::filesystem::remove(dir / "load" / "sub" / name, ec);
            if (std::FILE* f = qilin::open_file(dir / "load" / name, "wb")) {
                std::fputs("not a picture", f);
                std::fclose(f);
            }
            packs.reload();
            CHECK(packs.update() && packs.has(name));
            CHECK(packs.replacement(name, false) == nullptr);
            packs.wait_idle();
            CHECK(!packs.update() && !packs.ready(name) && packs.replacement(name, false) == nullptr);
        }
        std::filesystem::remove_all(dir, ec);
    }

    // A virtual-time scheduler lets immediate waits exercise dispatcher state without a clock thread.
    {
        Guest g;
        const host::MemoryMap map{uint32_t(g.c.mem_size)};
        host::set_memory_map(map);
        host::vm().init(g.ram.get(), 0x10000, 0x80000);
        host::init_main_thread(g.c, map.kpcr(), map.kthread(), map.stack_top(), 0x10000, 0);
        constexpr uint32_t return_thread = 0x12340000, exit_thread = 0x12340004, abandon_mutants = 0x12340008, wait_event = 0x12340010;
        host::sched::init_main(g.c, map.kthread(),
            [](rt::Context& thread_context, uint32_t fn, std::initializer_list<uint32_t> args) {
                if (fn == return_thread) return;
                const rt::Mem mem{thread_context.mem, thread_context.mem_size};
                auto call_kernel = [&](const char* name, std::initializer_list<uint32_t> call_args) {
                    thread_context.esp -= 4 * uint32_t(call_args.size() + 1);
                    rt::st32(mem, thread_context.esp, 0x5555, 0);
                    uint32_t p = thread_context.esp + 4;
                    for (uint32_t arg : call_args) {
                        rt::st32(mem, p, arg, 0);
                        p += 4;
                    }
                    const auto* api = host::kernel_export(name);
                    rt::call_unlifted(thread_context, host::kernel_addr(api->ordinal));
                    return thread_context.eax;
                };
                if (fn == wait_event) {
                    CHECK(call_kernel("NtWaitForSingleObject", {*args.begin(), 0, 0}) == 0);
                    g_io_completion = {fn};
                    return;
                }
                if (fn == abandon_mutants) {
                    const uint32_t handles = *args.begin();
                    const uint32_t existing = rt::ld32(mem, handles + 4, 0);
                    CHECK(call_kernel("NtCreateMutant", {handles, 0, 1}) == 0);
                    CHECK(call_kernel("NtWaitForSingleObject", {existing, 0, 0}) == 0);
                    CHECK(call_kernel("NtWaitForSingleObject", {existing, 0, 0}) == 0);
                }
                if (fn == exit_thread || fn == abandon_mutants) {
                    call_kernel("PsTerminateSystemThread", {0});
                    CHECK(false);  // the thread exits without returning
                    return;
                }
                g_io_completion = {fn};
                g_io_completion.insert(g_io_completion.end(), args);
            });

        const uint32_t out = g.alloc(4), previous = g.alloc(4), immediate = g.alloc(8);
        // The scheduler has reserved its DPC stack, but has not allocated a pool chunk yet.
        const uint32_t occupied = host::vm().reserve(0, 0x60000, 4, false, 0x1000);
        CHECK(occupied != 0);
        const uint32_t event_name = g.attributes("RetriedEvent"), mutant_name = g.attributes("RetriedMutant");
        g.put32(0, 0xA5A5A5A5);
        g.put32(out, 0x1234);
        CHECK(g.call("NtCreateEvent", {out, event_name, 0, 0}) == 0xC0000017);
        CHECK(g.u32(out) == 0x1234 && g.u32(0) == 0xA5A5A5A5);
        CHECK(g.call("NtCreateMutant", {out, mutant_name, 1}) == 0xC0000017);
        CHECK(g.u32(out) == 0x1234 && g.u32(0) == 0xA5A5A5A5);
        CHECK(host::vm().release(occupied));
        CHECK(g.call("NtCreateEvent", {out, event_name, 0, 0}) == 0);
        const uint32_t retried_event = g.u32(out);
        CHECK(g.call("NtCreateMutant", {out, mutant_name, 1}) == 0);
        const uint32_t retried_mutant = g.u32(out);
        g.put32(previous, 0x5678);
        CHECK(g.call("NtReleaseMutant", {retried_event, previous}) == 0xC0000024);
        CHECK(g.call("NtSetEvent", {retried_mutant, previous}) == 0xC0000024);
        CHECK(g.u32(previous) == 0x5678);
        CHECK(g.call("NtReleaseMutant", {retried_mutant, previous}) == 0 && g.u32(previous) == 0);
        CHECK(g.call("NtSetEvent", {retried_event, previous}) == 0 && g.u32(previous) == 0);
        CHECK(g.call("NtWaitForSingleObject", {retried_event, 0, immediate}) == 0);

        CHECK(g.call("NtCreateSemaphore", {out, 0, 2, 1}) == 0xC000000D);
        CHECK(g.call("NtCreateSemaphore", {out, 0, 0, 1}) == 0);
        const uint32_t empty = g.u32(out);
        g.put32(previous, 0x5678);
        CHECK(g.call("NtSetEvent", {empty, previous}) == 0xC0000024);
        CHECK(g.u32(previous) == 0x5678);
        CHECK(g.call("NtWaitForSingleObject", {empty, 0, immediate}) == 0x102);
        {
            constexpr uint32_t invalid = 0xC000000D, mismatch = 0xC0000024;
            const uint32_t snapshot = g.alloc(8), aliases = g.alloc(8), semaphore = g.alloc(20);
            CHECK(g.call("NtCreateEvent", {out, 0, 2, 0}) == invalid);
            CHECK(g.call("NtCreateEvent", {out, event_name, 1, 0}) == 0x40000000);
            const uint32_t re_event = g.u32(out);
            CHECK(host::sched::handle_object(re_event) == host::sched::handle_object(retried_event));
            CHECK(g.call("NtCreateEvent", {out, mutant_name, 0, 0}) == mismatch && g.u32(out) == re_event);
            CHECK(g.call("NtCreateMutant", {out, event_name, 0}) == mismatch && g.u32(out) == re_event);
            const uint32_t event_object = host::sched::handle_object(re_event);
            CHECK(g.call("KeResetEvent", {event_object}) == 1);
            CHECK(g.call("KeResetEvent", {event_object}) == 0);
            CHECK(g.call("NtSetEvent", {re_event, 0}) == 0);
            CHECK(g.call("NtQueryEvent", {re_event, snapshot}) == 0 && g.u32(snapshot) == 0 && g.u32(snapshot + 4) == 1);
            CHECK(g.call("NtPulseEvent", {re_event, previous}) == 0 && g.u32(previous) == 1);
            CHECK(g.call("NtWaitForSingleObject", {re_event, 0, immediate}) == 0x102);
            CHECK(g.call("NtQueryEvent", {empty, snapshot}) == mismatch && g.u32(snapshot + 4) == 1);
            CHECK(g.call("NtClose", {retried_event}) == 0);
            CHECK(g.call("NtCreateEvent", {out, event_name, 0, 1}) == 0x40000000);
            const uint32_t last_event = g.u32(out);
            CHECK(host::sched::handle_object(last_event) == event_object);
            CHECK(g.call("NtClose", {re_event}) == 0);
            CHECK(g.call("NtClose", {last_event}) == 0);
            CHECK(g.call("NtCreateEvent", {out, event_name, 1, 1}) == 0);
            const uint32_t new_event = g.u32(out);
            CHECK(host::sched::handle_object(new_event) != event_object);
            CHECK(g.call("NtQueryEvent", {new_event, snapshot}) == 0 && g.u32(snapshot) == 1 && g.u32(snapshot + 4) == 1);
            CHECK(g.call("NtClose", {new_event}) == 0);

            CHECK(g.call("NtCreateMutant", {out, mutant_name, 1}) == 0x40000000);
            const uint32_t re_mutant = g.u32(out);
            CHECK(g.call("NtQueryMutant", {re_mutant, snapshot}) == 0 && g.u32(snapshot) == 1);
            CHECK(g.call("NtWaitForSingleObject", {re_mutant, 0, immediate}) == 0);
            CHECK(g.call("NtQueryMutant", {re_mutant, snapshot}) == 0 && g.u32(snapshot) == 0);
            CHECK(g.ram[snapshot + 4] == 1 && g.ram[snapshot + 5] == 0);
            CHECK(g.call("NtReleaseMutant", {re_mutant, 0}) == 0);
            CHECK(g.call("NtClose", {re_mutant}) == 0);
            CHECK(g.call("NtClose", {retried_mutant}) == 0);
            CHECK(g.call("NtCreateMutant", {out, mutant_name, 1}) == 0);
            const uint32_t new_mutant = g.u32(out);
            CHECK(g.call("NtQueryMutant", {new_mutant, snapshot}) == 0 && g.u32(snapshot) == 0 && g.ram[snapshot + 4] == 1);
            CHECK(g.call("NtReleaseMutant", {new_mutant, 0}) == 0);
            CHECK(g.call("NtClose", {new_mutant}) == 0);

            g.call("KeInitializeSemaphore", {semaphore, 1, 3});
            CHECK(g.u32(semaphore + 4) == 1 && g.u32(semaphore + 0x10) == 3);
            CHECK(g.call("KeWaitForSingleObject", {semaphore, 0, 0, 0, immediate}) == 0);
            CHECK(g.call("KeWaitForSingleObject", {semaphore, 0, 0, 0, immediate}) == 0x102);
            g.put32(aliases, empty);
            g.put32(aliases + 4, empty);
            CHECK(g.call("NtReleaseSemaphore", {empty, 1, 0}) == 0);
            CHECK(g.call("NtWaitForMultipleObjectsEx", {2, aliases, 2, 0, 0, immediate}) == invalid);
            CHECK(g.call("NtWaitForMultipleObjectsEx", {2, aliases, 0, 2, 0, immediate}) == invalid);
            CHECK(g.call("NtWaitForMultipleObjectsEx", {2, aliases, 0, 0, 0, immediate}) == invalid);
            CHECK(g.call("NtQuerySemaphore", {empty, snapshot}) == 0 && g.u32(snapshot) == 1 && g.u32(snapshot + 4) == 1);
            CHECK(g.call("NtWaitForMultipleObjectsEx", {2, aliases, 1, 0, 0, immediate}) == 0);
            CHECK(g.call("NtQuerySemaphore", {empty, snapshot}) == 0 && g.u32(snapshot) == 0);

            const uint64_t reserved = host::vm().reserved_bytes();
            CHECK(g.call("ExAllocatePoolWithTag", {UINT32_MAX, 0}) == 0);
            CHECK(g.call("PsCreateSystemThreadEx", {out, UINT32_MAX, 0, 0, 0, 0, 0, 0, 0, 0}) == 0xC0000017);
            CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0xFFFFF000, 0x1000, 0, 0, 0, 0, 0, 0}) == 0xC0000017);
            CHECK(host::vm().reserved_bytes() == reserved);
            const uint32_t large = g.call("ExAllocatePoolWithTag", {0x12300, 0});
            CHECK(large != 0 && host::vm().reserved_bytes() == reserved + 0x13000);
            g.call("ExFreePool", {large});
            CHECK(host::vm().reserved_bytes() == reserved);

            const uint16_t wide_text[] = {0x00E9, 0x010F, 0};
            const uint32_t wide = g.bytes(wide_text, sizeof(wide_text));
            const uint32_t source = g.alloc(8), destination = g.alloc(8);
            g.call("RtlInitUnicodeString", {source, wide});
            CHECK(g.u32(source) == 0x00060004 && g.u32(source + 4) == wide);
            CHECK(g.call("RtlUnicodeStringToAnsiString", {destination, source, 1}) == 0);
            const uint32_t ansi = g.u32(destination + 4);
            CHECK(ansi && g.u32(destination) == 0x00030002 && g.ram[ansi] == 0xE9 && g.ram[ansi + 1] == '?');
            CHECK(g.call("RtlAnsiStringToUnicodeString", {source, destination, 1}) == 0);
            const uint32_t allocated_wide = g.u32(source + 4);
            CHECK(allocated_wide && g.u32(source) == 0x00060004 && g.u32(allocated_wide) == 0x003F00E9);
            g.call("RtlFreeAnsiString", {destination});
            g.call("RtlFreeUnicodeString", {source});
            CHECK(g.u32(source) == 0 && g.u32(source + 4) == 0 && g.call("ExQueryPoolBlockSize", {allocated_wide}) == 0);
            CHECK(g.u32(destination) == 0 && g.u32(destination + 4) == 0 && g.call("ExQueryPoolBlockSize", {ansi}) == 0);

            {
                const uint32_t lhs = g.object_string("ab"), rhs = g.object_string("aB");
                CHECK(g.call("RtlCompareString", {lhs, rhs, 0}) > 0);
                CHECK(g.call("RtlCompareString", {lhs, rhs, 1}) == 0);
                CHECK((g.call("RtlEqualString", {lhs, rhs, 1}) & 0xFF) == 1);
                // Case-insensitive order folds to upper case: '_' (0x5F) sorts after 'A' (0x41).
                const uint32_t underscore = g.object_string("_"), letter = g.object_string("a");
                CHECK(int32_t(g.call("RtlCompareString", {underscore, letter, 1})) > 0);
                CHECK(int32_t(g.call("RtlCompareString", {underscore, letter, 0})) < 0);

                const uint32_t work = g.alloc(16);
                g.put32(destination, 0x00020000);
                g.put32(destination + 4, work);
                g.put32(work, 0xCCCCCCCC);
                g.call("RtlCopyString", {destination, lhs});
                CHECK(g.u32(destination) == 0x00020002 && g.u32(work) == 0xCCCC6261);  // no room for a NUL: none
                g.put32(destination, 0x00040000);
                g.call("RtlCopyString", {destination, lhs});
                CHECK(g.u32(destination) == 0x00040002 && g.u32(work) == 0xCC006261);  // NUL-terminated where it fits
                g.put32(work, 0xCCCC6261);
                g.put32(destination, 0x00020002);
                CHECK(g.call("RtlAppendStringToString", {destination, rhs}) == 0xC0000023);
                CHECK(g.u32(destination) == 0x00020002 && g.u32(work) == 0xCCCC6261);
                g.put32(destination, 0x00040002);
                CHECK(g.call("RtlAppendStringToString", {destination, destination}) == 0);
                CHECK(g.u32(destination) == 0x00040004 && g.u32(work) == 0x62616261);
                g.call("RtlCopyString", {destination, 0});
                CHECK(g.u32(destination) == 0x00040000);

                const uint16_t glyphs[] = {'a', 'B', 0};
                const uint32_t letters = g.bytes(glyphs, sizeof(glyphs));
                g.call("RtlInitUnicodeString", {source, letters});
                g.put32(destination, 0x00100000);
                g.put32(work, 0xFFFFFFFF);
                g.put32(work + 4, 0xFFFFFFFF);
                g.call("RtlCopyUnicodeString", {destination, source});
                CHECK(g.u32(destination) == 0x00100004 && g.u32(work) == 0x00420061);
                CHECK((g.u32(work + 4) & 0xFFFF) == 0);
                CHECK(g.call("RtlAppendUnicodeStringToString", {destination, source}) == 0);
                CHECK(g.call("RtlAppendUnicodeToString", {destination, letters}) == 0);
                CHECK(g.u32(destination) == 0x0010000C && g.u32(work + 8) == 0x00420061);
                CHECK(int32_t(g.call("RtlCompareUnicodeString", {source, destination, 1})) < 0);
                CHECK((g.call("RtlEqualUnicodeString", {source, destination, 1}) & 0xFF) == 0);

                CHECK((g.call("RtlCreateUnicodeString", {destination, letters}) & 0xFF) == 1);
                const uint32_t owned = g.u32(destination + 4);
                CHECK(owned && owned != letters && g.u32(owned) == 0x00420061);
                g.call("RtlFreeUnicodeString", {destination});
                g.put32(destination, 0x00100000);
                g.put32(destination + 4, work);
                CHECK(g.call("RtlIntegerToUnicodeString", {0x2AB, 16, destination}) == 0);
                CHECK(g.u32(destination) == 0x00100006 && g.u32(work) == 0x00410032 && g.u32(work + 4) == 'B');
                CHECK(g.call("RtlUnicodeStringToInteger", {destination, 16, snapshot}) == 0 && g.u32(snapshot) == 0x2AB);

                const uint16_t signed_hex[] = {' ', '-', '0', 'x', '2', 'a', '?', 0};
                g.call("RtlInitUnicodeString", {source, g.bytes(signed_hex, sizeof(signed_hex))});
                CHECK(g.call("RtlUnicodeStringToInteger", {source, 0, snapshot}) == 0 && g.u32(snapshot) == uint32_t(-42));
                CHECK(g.call("RtlUnicodeStringToInteger", {source, 3, snapshot}) == invalid && g.u32(snapshot) == uint32_t(-42));
                g.put32(destination, 0x00040000);
                g.put32(work, 0xCCCCCCCC);
                CHECK(g.call("RtlIntegerToUnicodeString", {123, 10, destination}) == 0x80000005);
                CHECK(g.u32(destination) == 0x00040006 && g.u32(work) == 0xCCCCCCCC);
            }

            CHECK(g.call("RtlNtStatusToDosError", {0xC0000001}) == 31);
            CHECK(g.call("RtlNtStatusToDosError", {0xC000004B}) == 5);
            CHECK(g.call("RtlNtStatusToDosError", {0x102}) == 1460);
            CHECK(g.call("RtlNtStatusToDosError", {0xC0000056}) == 5);
            CHECK(g.call("RtlNtStatusToDosError", {0xC00000D4}) == 17);  // MoveFile to another drive: ERROR_NOT_SAME_DEVICE
            CHECK(g.call("RtlNtStatusToDosError", {0xD0000008}) == 6);
            CHECK(g.call("RtlNtStatusToDosError", {0x80070005}) == 5);
            CHECK(g.call("RtlNtStatusToDosError", {0xE0000001}) == 0xE0000001);

            const uint16_t late_date[] = {30827, 12, 31, 23, 59, 59, 999, 0};
            const uint32_t date = g.bytes(late_date, sizeof(late_date));
            const uint32_t ticks = g.alloc(8);
            CHECK(g.call("RtlTimeFieldsToTime", {date, ticks}) == 1);
            CHECK(g.u32(ticks) == 0xF06C58F0 && g.u32(ticks + 4) == 0x7FFF35F4);
            g.put32(date, 30828u | 1u << 16);
            CHECK(g.call("RtlTimeFieldsToTime", {date, ticks}) == 0);
            CHECK(g.u32(ticks) == 0xF06C58F0 && g.u32(ticks + 4) == 0x7FFF35F4);

            host::sched::queue_apc_self(0x12345, 1, 2, 3);
            CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0xC0);
            CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 1, 2, 3}));
            g_io_completion.clear();

            // A read that succeeds queues its completion routine; one that
            // returns an error (past the end) doesn't (ReadFileEx: FALSE, the
            // routine never runs).
            {
                const auto folder = scratch() / "apc";
                std::filesystem::create_directories(folder / "disc");
                std::ofstream(folder / "disc" / "a.dat", std::ios::binary) << "abcd";
                host::register_kernel_io({folder / "disc", folder / "hdd"});
                const uint32_t status = g.alloc(8), data = g.alloc(16);
                CHECK(g.call("NtOpenFile", {out, 0x80100000, g.attributes("\\Device\\CdRom0\\a.dat"), status, 1, 0x40}) == 0);
                const uint32_t file = g.u32(out);
                CHECK(g.call("NtReadFile", {file, 0, 0x12345, 77, status, data, 4, 0}) == 0);
                CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0xC0);
                CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 77, status, 0}));
                g_io_completion.clear();
                CHECK(g.call("NtReadFile", {file, 0, 0x12345, 77, status, data, 4, 0}) == 0xC0000011);
                CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0 && g_io_completion.empty());
                CHECK(g.call("NtClose", {file}) == 0);
            }

            const uint32_t far_timer = g.alloc(40), near_timer = g.alloc(40);
            g.call("KeInitializeTimerEx", {far_timer, 0});
            g.call("KeInitializeTimerEx", {near_timer, 1});
            // KPROCESSOR_MODE and BOOLEAN are bytes: what a caller left above
            // them doesn't make an alertable user-mode wait an ordinary one
            // (whose queued APCs then never ran).
            host::sched::queue_apc_self(0x12345, 4, 5, 6);
            CHECK(g.call("KeDelayExecutionThread", {0xFFFFFF01u, 0xFFFFFF01u, immediate}) == 0xC0);
            CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 4, 5, 6}));
            g_io_completion.clear();
            host::sched::queue_apc_self(0x12345, 7, 8, 9);
            CHECK(g.call("KeWaitForSingleObject", {far_timer, 0, 0xFFFFFF01u, 0xFFFFFF01u, immediate}) == 0xC0);
            CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 7, 8, 9}));
            g_io_completion.clear();
            CHECK(host::sched::set_timer(g.c, far_timer, INT64_MIN, 0, 0) == 0);
            CHECK(host::sched::set_timer(g.c, near_timer, -50, 0, 0) == 0);
            const auto start = host::clock::now();
            CHECK(g.call("KeWaitForSingleObject", {near_timer, 0, 0, 0, 0}) == 0);
            CHECK(host::clock::now() - start == std::chrono::microseconds(5));
            CHECK(host::sched::cancel_timer(g.c, far_timer));

            const uint32_t exec_info = g.alloc(16), due = g.alloc(8);
            CHECK(g.call("NtCreateTimer", {out, 0, 1}) == 0);
            const uint32_t executive = g.u32(out);
            const uint32_t executive_object = host::sched::handle_object(executive, false);
            CHECK(g.call("NtQueryTimer", {executive, exec_info}) == 0);
            CHECK(g.u32(exec_info) == 0 && g.u32(exec_info + 4) == 0 && g.ram[exec_info + 8] == 0);
            g.put32(due, uint32_t(-50));
            g.put32(due + 4, UINT32_MAX);
            g.put32(previous, 0xBABABA23);
            CHECK(g.call("NtSetTimerEx", {executive, due, 0x13579, 1, 0x2468, 0, 0, previous}) == 0);
            CHECK(g.u32(previous) == 0xBABABA00);
            CHECK(g.call("NtQueryTimer", {executive, exec_info}) == 0 && g.u32(exec_info) == 50);
            CHECK(g.call("NtWaitForSingleObject", {empty, 1, 0}) == 0xC0);
            CHECK(g_io_completion.size() == 4 && g_io_completion.front() == 0x13579 && g_io_completion[1] == 0x2468);
            g_io_completion.clear();
            CHECK(g.call("NtQueryTimer", {executive, exec_info}) == 0 && g.ram[exec_info + 8] == 1);
            CHECK(g.call("NtCancelTimer", {executive, previous}) == 0 && g.u32(previous) == 0xBABABA01);
            CHECK(g.call("NtWaitForSingleObject", {executive, 0, immediate}) == 0);
            CHECK(g.call("NtWaitForSingleObject", {executive, 0, immediate}) == 0x102);
            CHECK(g.call("NtClose", {executive}) == 0);
            CHECK(g.call("ExQueryPoolBlockSize", {executive_object}) == 0);
        }

        CHECK(g.call("NtSuspendThread", {empty, previous}) == 0xC0000024);
        CHECK(g.call("NtResumeThread", {empty, previous}) == 0xC0000024);
        const uint64_t thread_baseline = host::vm().reserved_bytes();
        for (uint32_t routine : {return_thread, exit_thread, return_thread, exit_thread}) {
            CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 32, 0, routine, 0, 0, 0, 0}) == 0);
            const uint32_t thread = g.u32(out);
            CHECK(host::vm().reserved_bytes() == thread_baseline + 0x5000);
            CHECK(g.call("NtWaitForSingleObject", {thread, 0, 0}) == 0);
            CHECK(host::vm().reserved_bytes() == thread_baseline);
            CHECK(g.call("NtWaitForSingleObject", {thread, 0, immediate}) == 0);
            CHECK(g.call("NtSuspendThread", {thread, previous}) == 0xC000004B);
            CHECK(g.call("NtQueueApcThread", {thread, 1, 2, 3, 4}) == 0xC0000001);
            CHECK(g.call("NtClose", {thread}) == 0);
        }
        {
            // NtYieldExecution gives way to a ready thread below the caller's
            // priority too (SwitchToThread waiting on a lower one's work).
            constexpr uint32_t lower_work = 0x1234000C;
            g_io_completion.clear();
            CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, lower_work, 0, 0, 0, 0}) == 0);
            const uint32_t worker = g.u32(out);
            g.call("KeSetBasePriorityThread", {map.kthread(), 2});
            CHECK(g_io_completion.empty());
            CHECK(g.call("NtYieldExecution", {}) == 0);
            CHECK(!g_io_completion.empty() && g_io_completion.front() == lower_work);
            g.call("KeSetBasePriorityThread", {map.kthread(), 0});
            CHECK(g.call("NtWaitForSingleObject", {worker, 0, 0}) == 0 && g.call("NtClose", {worker}) == 0);
            CHECK(g.call("NtYieldExecution", {}) == 0x40000024);  // nothing ready: STATUS_NO_YIELD_PERFORMED
            g_io_completion.clear();
        }
        {
            // A suspended waiter takes nothing: the sync event set meanwhile
            // stays set, and goes to it when it's resumed.
            const uint32_t snapshot = g.alloc(8);
            CHECK(g.call("NtCreateEvent", {out, 0, 1, 0}) == 0);
            const uint32_t sync_event = g.u32(out);
            CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, wait_event, sync_event, 0, 0, 0}) == 0);
            const uint32_t waiter = g.u32(out);
            CHECK(g.call("KeDelayExecutionThread", {0, 0, immediate}) == 0);  // it runs, and waits
            CHECK(g.call("NtSuspendThread", {waiter, previous}) == 0 && g.u32(previous) == 0);
            CHECK(g.call("NtSetEvent", {sync_event, previous}) == 0);
            CHECK(g.call("NtQueryEvent", {sync_event, snapshot}) == 0 && g.u32(snapshot + 4) == 1 && g_io_completion.empty());
            CHECK(g.call("NtResumeThread", {waiter, previous}) == 0 && g.u32(previous) == 1);
            CHECK(g.call("NtQueryEvent", {sync_event, snapshot}) == 0 && g.u32(snapshot + 4) == 0);
            CHECK(g.call("NtWaitForSingleObject", {waiter, 0, 0}) == 0);
            CHECK(g_io_completion == std::vector<uint32_t>({wait_event}));
            g_io_completion.clear();
            CHECK(g.call("NtClose", {waiter}) == 0 && g.call("NtClose", {sync_event}) == 0);
        }
        const uint32_t mutant_handles = g.alloc(8);
        CHECK(g.call("NtCreateMutant", {mutant_handles + 4, 0, 0}) == 0);
        CHECK(g.call("PsCreateSystemThreadEx", {out, 0, 0, 0, 0, abandon_mutants, mutant_handles, 0, 0, 0}) == 0);
        const uint32_t owner = g.u32(out);
        CHECK(g.call("NtWaitForSingleObject", {owner, 0, 0}) == 0);
        CHECK(g.call("NtClose", {owner}) == 0);
        const uint32_t abandoned_wait = g.alloc(8);
        g.put32(abandoned_wait, empty);
        for (uint32_t slot : {mutant_handles, mutant_handles + 4}) {
            const uint32_t mutant = g.u32(slot), mutant_object = host::sched::handle_object(mutant, false);
            g.put32(abandoned_wait + 4, mutant);
            CHECK(g.call("NtWaitForMultipleObjectsEx", {2, abandoned_wait, 1, 0, 0, immediate}) == 0x81);
            CHECK(g.call("NtReleaseMutant", {mutant, previous}) == 0 && g.u32(previous) == 0);
            CHECK(g.call("NtWaitForSingleObject", {mutant, 0, immediate}) == 0);
            CHECK(g.call("NtReleaseMutant", {mutant, 0}) == 0);
            CHECK(g.call("ExQueryPoolBlockSize", {mutant_object}) == 0x20);
            CHECK(g.call("NtClose", {mutant}) == 0);
            CHECK(g.call("ExQueryPoolBlockSize", {mutant_object}) == 0);  // freed with its last handle
        }
        {  // an owned mutant stays until its owner releases or abandons it; a kept object stays
            CHECK(g.call("NtCreateMutant", {out, 0, 1}) == 0);
            const uint32_t owned = g.u32(out), owned_object = host::sched::handle_object(owned, false);
            CHECK(g.call("NtCreateEvent", {out, 0, 0, 0}) == 0);
            const uint32_t kept = g.u32(out), kept_object = host::sched::handle_object(kept);
            CHECK(g.call("NtClose", {owned}) == 0 && g.call("NtClose", {kept}) == 0);
            CHECK(g.call("ExQueryPoolBlockSize", {owned_object}) == 0x20);
            CHECK(g.call("ExQueryPoolBlockSize", {kept_object}) == 0x10);
        }
        CHECK(g.call("NtCreateEvent", {out, 0, 0, 1}) == 0);
        const uint32_t event = g.u32(out), event_pool = host::sched::handle_object(event, false);
        CHECK(g.call("NtWaitForSingleObject", {event, 0, immediate}) == 0);
        CHECK(g.call("NtClearEvent", {event}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {event, 0, immediate}) == 0x102);
        CHECK(g.call("NtClearEvent", {empty}) == 0xC0000024);
        CHECK(g.call("NtClose", {event}) == 0);
        CHECK(g.call("ExQueryPoolBlockSize", {event_pool}) == 0);  // freed with its last handle
        CHECK(g.call("NtClearEvent", {event}) == 0xC0000008);
        CHECK(g.call("NtCreateSemaphore", {out, g.attributes("SemaphoreTest"), 1, 2}) == 0);
        const uint32_t handle = g.u32(out);
        CHECK(g.call("NtCreateSemaphore", {out, g.attributes("semaphoretest"), 0, 1}) == 0x40000000);
        const uint32_t reopened = g.u32(out);
        CHECK(reopened != handle);

        const uint32_t handles = g.alloc(8);
        g.put32(handles, handle);
        g.put32(handles + 4, empty);
        CHECK(g.call("NtWaitForMultipleObjectsEx", {2, handles, 0, 0, 0, immediate}) == 0x102);
        CHECK(g.call("NtWaitForSingleObject", {reopened, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {handle, 0, immediate}) == 0x102);

        CHECK(g.call("NtReleaseSemaphore", {reopened, 2, previous}) == 0);
        CHECK(g.u32(previous) == 0);
        g.put32(previous, 0x1234);
        CHECK(g.call("NtReleaseSemaphore", {handle, 0x7FFFFFFF, previous}) == 0xC0000047);
        CHECK(g.call("RtlNtStatusToDosError", {0xC0000047}) == 298);  // ERROR_TOO_MANY_POSTS
        CHECK(g.call("RtlNtStatusToDosError", {0xC0000005}) == 998);  // ERROR_NOACCESS
        CHECK(g.u32(previous) == 0x1234);
        CHECK(g.call("NtReleaseSemaphore", {handle, 0, 0}) == 0xC000000D);
        CHECK(g.call("NtWaitForSingleObject", {handle, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {reopened, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {handle, 0, immediate}) == 0x102);
        const uint32_t objects = g.alloc(8);
        g.put32(objects, host::sched::handle_object(empty, false));
        g.put32(objects + 4, host::sched::handle_object(handle, false));
        CHECK(g.call("KeWaitForMultipleObjects", {2, objects, 1, 6, 1, 0, immediate, 0}) == 0x102);
        CHECK(g.call("NtReleaseSemaphore", {handle, 1, 0}) == 0);
        CHECK(g.call("KeWaitForMultipleObjects", {2, objects, 0, 6, 1, 0, immediate, 0}) == 0x102);
        CHECK(g.call("KeWaitForMultipleObjects", {2, objects, 1, 6, 1, 0, immediate, 0}) == 1);
        CHECK(g.call("NtReleaseSemaphore", {empty, 1, 0}) == 0);
        CHECK(g.call("NtReleaseSemaphore", {handle, 1, 0}) == 0);
        CHECK(g.call("KeWaitForMultipleObjects", {2, objects, 0, 6, 1, 0, immediate, 0}) == 0);
        CHECK(g.call("KeWaitForMultipleObjects", {4, objects, 1, 6, 1, 0, immediate, 0}) == 0xC000000D);
        CHECK(g.call("NtClose", {reopened}) == 0);
        CHECK(g.call("NtReleaseSemaphore", {reopened, 1, 0}) == 0xC0000008);
        CHECK(g.call("NtReleaseSemaphore", {handle, 1, 0}) == 0);
        CHECK(g.call("NtClose", {handle}) == 0);
        CHECK(g.call("ExQueryPoolBlockSize", {g.u32(objects + 4)}) == 0);  // the last handle closed
        CHECK(g.call("NtClose", {empty}) == 0);

        // Exercise the title's recompiled XInput entry points with a headless pad.
        {
            host::register_xinput(nullptr);
            const uint32_t gamepad = host::xdk_symbol("g_DeviceType_Gamepad")->address;
            const uint32_t inserted = g.alloc(4), removed = g.alloc(4), state = g.alloc(24), feedback = g.alloc(72);
            CHECK(g.call_xdk("XGetDevices", {gamepad}) == 0);
            const auto input_frame = static_cast<unsigned long long>(host::frames_shown());
            CHECK(host::set_input_script(strf("%llu:a/2", input_frame), nullptr, 3));
            CHECK(g.call_xdk("XGetDeviceChanges", {gamepad, 0, removed}) == 0);
            CHECK(g.call_xdk("XGetDeviceChanges", {gamepad, inserted, removed}) == 1);
            CHECK(g.u32(inserted) == 8 && g.u32(removed) == 0);
            const uint32_t controller = g.call_xdk("XInputOpen", {gamepad, 3, 0, 0});
            CHECK(controller);
            CHECK(g.call_xdk("XInputGetState", {controller, state}) == 0 && g.u32(state) == 1 && g.ram[state + 6] == 255);
            CHECK(g.call_xdk("XInputGetState", {controller, state}) == 0 && g.u32(state) == 1);

            CHECK(g.call("NtCreateEvent", {out, 0, 1, 0}) == 0);
            const uint32_t feedback_event = g.u32(out);
            g.put32(feedback + 4, feedback_event);
            CHECK(g.call_xdk("XInputSetState", {controller, feedback}) == 997 && g.u32(feedback) == 0);
            CHECK(g.u32(feedback + 4) == feedback_event);
            CHECK(g.call("NtWaitForSingleObject", {feedback_event, 0, immediate}) == 0);
            CHECK(g.call("NtWaitForSingleObject", {feedback_event, 0, immediate}) == 0x102);
            CHECK(g.call("NtClose", {feedback_event}) == 0);

            CHECK(host::set_input_script("", nullptr, 3));
            CHECK(host::set_input_script(strf("%llu:b/2", input_frame), nullptr, 3));
            CHECK(g.call_xdk("XGetDeviceChanges", {gamepad, inserted, removed}) == 1);
            CHECK(g.u32(inserted) == 8 && g.u32(removed) == 8);
            CHECK(g.call_xdk("XInputGetState", {controller, state}) == 1167);
            g.call_xdk("XInputClose", {controller});
            CHECK(g.call_xdk("XInputGetState", {controller, state}) == 6);
            CHECK(host::set_input_script("", nullptr, 3));
        }

        // Directory and device completions signal events immediately and
        // deliver their callbacks only when the calling thread waits alertably.
        namespace fs = std::filesystem;
        const auto root = scratch() / "qilin_io_completion_tests";
        fs::create_directories(root / "disc");
        std::ofstream(root / "disc" / "entry.dat") << "test";
        host::register_kernel_io({root / "disc", root / "disk"});
        const uint32_t file_handle = g.alloc(4), iosb = g.alloc(8), buffer = g.alloc(128);
        CHECK(g.call("NtOpenFile", {file_handle, 0x80100001, g.attributes("\\Device\\CdRom0\\"), iosb, 3, 0x21}) == 0);
        const uint32_t directory = g.u32(file_handle), mask = g.object_string("*.dat");
        CHECK(g.call("NtCreateEvent", {out, 0, 0, 0}) == 0);
        const uint32_t completion_event = g.u32(out);
        CHECK(g.call("NtQueryDirectoryFile", {directory, 0xFFFFFFFF, 0, 0, iosb, buffer, 128, 1, mask, 0}) == 0xC0000008);
        // An Event that isn't an event (a semaphore) is refused, as the kernel's
        // object type check refuses it, and the semaphore's count is left alone.
        CHECK(g.call("NtCreateSemaphore", {out, 0, 0, 5}) == 0);
        const uint32_t not_an_event = g.u32(out), count = g.alloc(8);
        CHECK(g.call("NtQueryDirectoryFile", {directory, not_an_event, 0, 0, iosb, buffer, 128, 1, mask, 0}) == 0xC0000024);
        CHECK(g.call("NtReadFile", {directory, not_an_event, 0, 0, iosb, buffer, 1, 0}) == 0xC0000024);
        CHECK(g.call("NtQuerySemaphore", {not_an_event, count}) == 0 && g.u32(count) == 0);
        CHECK(g.call("NtClose", {not_an_event}) == 0);
        CHECK(g.call("NtQueryDirectoryFile", {directory, completion_event, 0x12345, 0x54321, iosb, buffer, 128, 1, mask, 0}) == 0);
        CHECK(g.u32(iosb + 4) == 73 && g_io_completion.empty());
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 1, immediate}) == 0 && g_io_completion.empty());  // the set event first
        CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0xC0);
        CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 0x54321, iosb, 0}));
        CHECK(g.call("NtClearEvent", {completion_event}) == 0);
        CHECK(g.call("NtQueryDirectoryFile", {directory, completion_event, 0, 0, iosb, buffer, 128, 1, 0, 0}) == 0x80000006);
        CHECK(g.u32(iosb) == 0x80000006 && g.u32(iosb + 4) == 0);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 0, immediate}) == 0);
        CHECK(g.call("NtClose", {directory}) == 0);
        CHECK(g.call("NtOpenFile", {file_handle, 0x80100000, g.attributes("\\Device\\Harddisk0\\Partition3"), iosb, 0, 0x18}) == 0);
        const uint32_t device = g.u32(file_handle);
        CHECK(g.call("NtClearEvent", {completion_event}) == 0);
        g_io_completion.clear();
        CHECK(g.call("NtDeviceIoControlFile", {device, completion_event, 0x12345, 0x54321, iosb, 0x74004, 0, 0, buffer, 32}) == 0);
        CHECK(g.u32(iosb + 4) == 32);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 1, immediate}) == 0 && g_io_completion.empty());  // the set event first
        CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0xC0);
        CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 0x54321, iosb, 0}));
        CHECK(g.call("NtClearEvent", {completion_event}) == 0);
        CHECK(g.call("NtFsControlFile", {device, completion_event, 0, 0, iosb, 0x90020, 0, 0, 0, 0}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 0, immediate}) == 0);
        CHECK(g.call("NtClose", {device}) == 0);
        CHECK(g.call("NtOpenFile", {file_handle, 0x80100000, g.attributes("\\Device\\Harddisk0\\Partition0"), iosb, 0, 0x18}) == 0);
        const uint32_t raw = g.u32(file_handle), offset = g.alloc(8), sector = g.alloc(512);
        CHECK(g.call("NtClearEvent", {completion_event}) == 0);
        g_io_completion.clear();
        CHECK(g.call("NtReadFile", {raw, completion_event, 0x12345, 0x54321, iosb, sector, 512, offset}) == 0);
        CHECK(g.u32(iosb + 4) == 512);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 0, immediate}) == 0);
        CHECK(g.call("NtWaitForSingleObject", {completion_event, 1, immediate}) == 0 && g_io_completion.empty());  // the set event first
        CHECK(g.call("KeDelayExecutionThread", {1, 1, immediate}) == 0xC0);
        CHECK(g_io_completion == std::vector<uint32_t>({0x12345, 0x54321, iosb, 0}));
        CHECK(g.call("NtClose", {raw}) == 0);
        CHECK(g.call("NtClose", {completion_event}) == 0);
        fs::remove(root / "disc" / "entry.dat");
    }

    // H&R camera widening preserves the vertical view and leaves the
    // original ABI intact. Logical camera readback stays native across updates.
    for (const float shape : {4.0f / 3.0f, 16.0f / 9.0f, 64.0f / 27.0f, 32.0f / 9.0f}) {
        Guest g;
        host::D3dConfig cfg;
        cfg.native_aspect = shape < 1.7f ? 4.0f / 3.0f : 16.0f / 9.0f;
        cfg.boot_aspect = shape;
        host::register_hit_and_run_d3d(cfg);
        host::register_hit_and_run_usa_d3d(cfg);
        // PDDI's cached mode agrees with the selected native console mode.
        // Its bool return changes AL only and pops just the return address.
        g.c.eax = 0x12345678;
        g.c.esp = 0xE0000;
        g.put32(g.c.esp, 0x98765432);
        rt::call_unlifted(g.c, 0x16E040);
        CHECK(g.c.eax == (0x12345600u | uint32_t(cfg.native_aspect >= 1.7f)));
        CHECK(g.c.ret_to == 0x98765432 && g.c.esp == 0xE0004);
        g.c.eax = 0x12345678;
        g.c.esp = 0xE0000;
        rt::call_unlifted(g.c, 0x16D160);  // the USA/Japan release's
        CHECK(g.c.eax == (0x12345600u | uint32_t(cfg.native_aspect >= 1.7f)) && g.c.esp == 0xE0004);
        host::register_hit_and_run_d3d(cfg);
        g.c.ecx = 0x2000 + uint32_t(shape * 1000);
        g.c.esp = 0xE0000;
        g.c.eax = 0x12345678;
        g.put32(g.c.esp, 0x98765432);
        const float fov = 1.2f;
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(fov));
        g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(cfg.native_aspect));
        host::hit_and_run_projection_built(g.c);
        const float widened_fov = std::bit_cast<float>(g.u32(g.c.esp + 4));
        const float aspect = std::bit_cast<float>(g.u32(g.c.esp + 8));
        CHECK(std::fabs(aspect - shape) < 1e-5f);
        CHECK(std::fabs(std::tan(widened_fov / 2) / aspect - std::tan(fov / 2) / cfg.native_aspect) < 1e-5f);
        CHECK(g.c.eax == 0x12345678 && g.c.esp == 0xE0000 && g.u32(g.c.esp) == 0x98765432);
        const uint32_t camera_pointer = g.c.ecx;
        g.c.ecx = std::bit_cast<uint32_t>(-0.5f); // setter's scratch pop clobbers ecx
        host::hit_and_run_projection_finished(g.c);
        g.c.ecx = camera_pointer;
        // A fresh call reads the restored logical values, not popped args.
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(fov));
        g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(cfg.native_aspect));
        host::hit_and_run_projection_built(g.c);
        CHECK(g.u32(g.c.esp + 4) == std::bit_cast<uint32_t>(widened_fov));
        CHECK(g.u32(g.c.esp + 8) == std::bit_cast<uint32_t>(aspect));
        if (shape > cfg.native_aspect) {
            CHECK(!host::camera_aspect(aspect));  // H&R state does not enter Road Rage's lookup
            const float cotangent = 1.0f / std::tan(widened_fov / 2);
            // Simulate the original setter's writes and its return. Logical
            // readback stays native, while Apply sees the widened projection.
            g.put32(g.c.ecx + 0x10, std::bit_cast<uint32_t>(widened_fov));
            g.put32(g.c.ecx + 0x14, std::bit_cast<uint32_t>(aspect));
            g.c.ecx = std::bit_cast<uint32_t>(-0.5f);
            host::hit_and_run_projection_finished(g.c);
            g.c.ecx = camera_pointer;
            CHECK(g.u32(g.c.ecx + 0x10) == std::bit_cast<uint32_t>(fov));
            CHECK(g.u32(g.c.ecx + 0x14) == std::bit_cast<uint32_t>(cfg.native_aspect));
            host::hit_and_run_camera_apply(g.c);
            CHECK(host::hit_and_run_camera_projection(cotangent, aspect));
            CHECK(!host::hit_and_run_camera_projection(cotangent * 1.23f, aspect));
            CHECK(std::fabs(host::hit_and_run_shape_widened(aspect) - shape / cfg.native_aspect) < 1e-5f);
            CHECK(host::hit_and_run_shape_widened(aspect * 1.1f) == 1);  // another camera's shape
            CHECK(g.u32(g.c.ecx + 0x10) == std::bit_cast<uint32_t>(widened_fov));
            CHECK(g.u32(g.c.ecx + 0x14) == std::bit_cast<uint32_t>(aspect));
            const uint32_t camera = g.c.ecx;
            g.c.ecx = 0;  // Apply leaves a render context in ecx, not the camera.
            host::hit_and_run_camera_applied(g.c);
            CHECK(g.u32(camera + 0x10) == std::bit_cast<uint32_t>(fov));
            CHECK(g.u32(camera + 0x14) == std::bit_cast<uint32_t>(cfg.native_aspect));
        } else {
            host::hit_and_run_projection_finished(g.c);
        }
    }

    // Road Rage's side-by-side cameras (16/15) widen to exactly 4/3 on a 5:3
    // picture. A camera then given the game's own 4/3 is widened as ever.
    {
        Guest g;
        const rt::Mem m{g.c.mem, g.c.mem_size};
        host::set_game_aspect(m, 5.0f / 3.0f, false);
        const auto given = [&](uint32_t camera, float fov, uint32_t aspect) {
            g.c.ecx = camera, g.c.esp = 0xE0000;
            g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(fov));
            g.put32(g.c.esp + 8, aspect);
            host::projection_built(g.c);
            return g.u32(g.c.esp + 8);
        };
        CHECK(given(0x8000, 0.8378f, 0x3F888889) == 0x3FAAAAAB);
        CHECK(std::fabs(std::bit_cast<float>(given(0x8100, 1.2217f, 0x3FAAAAAB)) - 5.0f / 3.0f) < 1e-5f);
        CHECK(host::camera_aspect(4.0f / 3.0f) && host::camera_aspect(5.0f / 3.0f));
        // A camera's widened values copied to another are widened once, the
        // aspect alone or both; so too after the picture's shape changed. (It
        // ended the game.)
        for (const float shape : {16.0f / 9.0f, 21.0f / 9.0f}) {
            const auto pair = [&](uint32_t camera, uint32_t fov, uint32_t aspect) {
                const uint32_t a = given(camera, std::bit_cast<float>(fov), aspect);
                return std::pair{g.u32(g.c.esp + 4), a};
            };
            host::set_game_aspect(m, shape, false);
            const auto first = pair(0x8300, std::bit_cast<uint32_t>(1.2217f), 0x3FAAAA8F);
            CHECK(pair(0x8400, first.first, first.second) == first);
            CHECK(pair(0x8500, std::bit_cast<uint32_t>(1.0f), first.second).second == first.second);
            CHECK(pair(0x8300, first.first, first.second) == first);  // (its own, set again)
            host::set_game_aspect(m, shape + 0.5f, false);
            const auto wider = pair(0x8600, std::bit_cast<uint32_t>(1.2217f), 0x3FAAAA8F);
            CHECK(wider.second != first.second && pair(0x8700, std::bit_cast<uint32_t>(1.2217f), first.second) == wider);
        }
        host::set_game_aspect(m, 4.0f / 3.0f, false);
        // The field of view: the race's own cameras only, at 4:3 and wide, and taken back whole.
        const auto fov_given = [&](uint32_t camera, uint32_t from, float fov, uint32_t aspect) {
            g.put32(0xE0000, from);
            (void)given(camera, fov, aspect);
            return std::tan(std::bit_cast<float>(g.u32(g.c.esp + 4)) / 2) / std::tan(fov / 2);
        };
        CHECK(!host::set_field_of_view(100) && host::set_field_of_view(130) && !host::set_field_of_view(130));
        for (const uint32_t from : {0x45E02u, 0x47972u}) CHECK(std::fabs(fov_given(0x8800, from, 1.2217f, 0x3FAAAAAB) - 1.3f) < 1e-4f);
        CHECK(std::fabs(fov_given(0x8900, 0x12345, 1.2217f, 0x3FAAAAAB) - 1.0f) < 1e-6f);
        host::set_game_aspect(m, 16.0f / 9.0f, false);
        CHECK(std::fabs(fov_given(0x8800, 0x47972, 1.2217f, 0x3FAAAAAB) - 1.3f * 4.0f / 3.0f) < 1e-4f);
        CHECK(std::fabs(std::bit_cast<float>(g.u32(g.c.esp + 8)) - 16.0f / 9.0f) < 1e-5f);
        const uint32_t read_back = g.u32(g.c.esp + 8);  // the next frame: the spring's fov, and the camera's aspect read back
        CHECK(std::fabs(fov_given(0x8800, 0x47972, 1.3f, read_back) - 1.3f * 4.0f / 3.0f) < 1e-4f && g.u32(g.c.esp + 8) == read_back);
        CHECK(host::set_field_of_view(100));
        host::set_game_aspect(m, 4.0f / 3.0f, false);
        g.put32(0xE0000, 0);
    }

    // What tells 2D from a view on a wide picture answers for every matrix,
    // the odd ones too, which ended the game.
    {
        using Form = host::FlatShape::Form;
        const auto projection = [](auto... cells) { const float p[16] = {float(cells)...}; return host::projection_shape(p); };
        const auto program = [](auto... cells) { const float p[16] = {float(cells)...}; return host::program_shape(p); };
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        CHECK(projection(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1).form == Form::Flat);
        const auto view = projection(1.5, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 1, 0, 0, -1, 0);
        CHECK(view.form == Form::Perspective && std::fabs(view.aspect - 4.0f / 3.0f) < 1e-6f && view.horizontal_cotangent == 1.5f);
        CHECK(projection(0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 1, 0, 0, -1, 0).form == Form::Other);     // nothing across
        CHECK(projection(1, .5, 0, 0, 0, 2, 0, 0, 0, 0, 1, 1, 0, 0, -1, 0).form == Form::Other);    // sheared
        CHECK(projection(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0).form == Form::Other);
        CHECK(projection(nan, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 1, 0, 0, -1, 0).form == Form::Other);
        CHECK(program(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1).form == Form::Flat);
        const auto seen = program(1.5, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, -1, 0, 0, 1, 0);
        CHECK(seen.form == Form::Perspective && std::fabs(seen.aspect - 4.0f / 3.0f) < 1e-6f && std::fabs(seen.horizontal_cotangent - 1.5f) < 1e-6f);
        CHECK(program(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0).form == Form::Other);
        CHECK(program(0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, -1, 0, 0, 1, 0).form == Form::Other);        // a row along w alone
        CHECK(program(nan, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, -1, 0, 0, 1, 0).form == Form::Other);
    }

    // Road Rage's test of a point in view keeps the game's own margin on a
    // wide picture, and is the game's own at 4:3.
    for (const float shape : {4.0f / 3.0f, 21.0f / 9.0f}) {
        Guest g;
        const rt::Mem m{g.c.mem, g.c.mem_size};
        platform::Settings settings;
        host::D3dConfig cfg;
        cfg.settings = &settings;
        host::register_hit_and_run_d3d(cfg);
        host::set_game_aspect(m, shape, false);
        constexpr uint32_t camera = 0x8200;
        constexpr float fov = 1.2217f;
        g.c.ecx = camera, g.c.esp = 0xE0000;
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(fov));
        g.put32(g.c.esp + 8, 0x3FAAAAAB);
        host::projection_built(g.c);
        const uint32_t set = g.u32(g.c.esp + 4);  // what SetFOV then keeps
        const float kept = 1.5707964f / std::bit_cast<float>(set);
        g.put32(camera + 0x50, set);
        for (const uint32_t at : {0x60u, 0x64u}) g.put32(camera + at, std::bit_cast<uint32_t>(kept));
        host::road_rage_distance_begin(g.c);
        host::road_rage_distance_end(g.c);
        const float wanted = shape > 2 ? 1.5707964f / fov * (4.0f / 3.0f) / shape : kept;
        for (const uint32_t at : {0x60u, 0x64u}) CHECK(std::fabs(std::bit_cast<float>(g.u32(camera + at)) - wanted) < 1e-5f);
        host::set_game_aspect(m, 4.0f / 3.0f, false);
    }

    // World render distance is scoped to the world view and visibility query,
    // at the addresses of the release that runs.
    for (const bool usa : {false, true}) {
        const uint32_t begin_return = usa ? 0x0B6F27 : 0x0B7917, end_return = usa ? 0x0B7009 : 0x0B79F9;
        const uint32_t visibility_return = usa ? 0x0B6F80 : 0x0B7970, other_release = usa ? 0x0B7917 : 0x0B6F27;
        Guest g;
        platform::Settings settings;
        host::D3dConfig cfg;
        cfg.settings = &settings;
        usa ? host::register_hit_and_run_usa_d3d(cfg) : host::register_hit_and_run_d3d(cfg);
        constexpr uint32_t view = 0x4000, camera = 0x5000, scene = 0x6000;
        constexpr uint32_t far = camera + 0x1C, radius = scene + 0x6C;
        g.put32(view + 0x18, camera);
        g.put32(far, std::bit_cast<uint32_t>(350.0f));
        g.put32(radius, std::bit_cast<uint32_t>(200.0f));
        g.c.esp = 0xE0000;
        g.c.ecx = view;
        g.put32(g.c.esp, begin_return);
        host::hit_and_run_view_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(far)) == 350.0f);
        settings.draw_distance = 16;
        for (const uint32_t other : {0x0B4EEDu, other_release}) {  // another tView caller
            g.put32(g.c.esp, other);
            host::hit_and_run_view_begin(g.c);
            CHECK(std::bit_cast<float>(g.u32(far)) == 350.0f);
        }
        g.put32(g.c.esp, begin_return);
        host::hit_and_run_view_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(far)) == 5600.0f);
        g.c.ecx = scene;
        g.put32(g.c.esp, visibility_return);
        host::hit_and_run_visibility_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(radius)) == 3200.0f);
        g.c.ret_to = visibility_return;
        host::hit_and_run_visibility_end(g.c);
        CHECK(std::bit_cast<float>(g.u32(radius)) == 200.0f);
        g.c.ecx = view;
        g.put32(g.c.esp, end_return);
        host::hit_and_run_view_end(g.c);
        CHECK(std::bit_cast<float>(g.u32(far)) == 350.0f);
    }

    {
        Guest g;
        g.ram = std::make_unique<uint8_t[]>(0x300000);  // up to the game's cheats
        g.c.mem = g.ram.get();
        g.c.mem_size = 0x300000;
        platform::Settings settings;
        host::D3dConfig cfg;
        cfg.settings = &settings;
        host::register_hit_and_run_d3d(cfg);
        constexpr uint32_t camera = 0x5000, far_clip = camera + 0x5C;
        g.c.ecx = camera;
        g.put32(far_clip, std::bit_cast<uint32_t>(1000.0f));
        settings.draw_distance = 16;
        host::road_rage_distance_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 16000.0f);
        host::road_rage_distance_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 16000.0f);
        host::road_rage_distance_end(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 16000.0f);
        host::road_rage_distance_end(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 1000.0f);
        // At night the game's own far plane, where its fog ends, stays.
        g.put32(0x207B8C, 8);
        host::road_rage_distance_begin(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 1000.0f);
        host::road_rage_distance_end(g.c);
        CHECK(std::bit_cast<float>(g.u32(far_clip)) == 1000.0f);
    }

    // Mods: a folder's files in the place of the disc's, whatever the case, the first by name before the next;
    // one switched off, the program and hidden files don't count; the disc's are back without them.
    {
        namespace fs = std::filesystem;
        const fs::path root = scratch() / "qilin_host_tests_mods";
        std::error_code ec;
        fs::remove_all(root, ec);
        const auto put = [&](const fs::path& name, const char* text) {
            fs::create_directories((root / name).parent_path());
            std::ofstream(root / name, std::ios::binary) << text;
        };
        put("disc/Sound/Music.rcf", "disc"), put("disc/Sound/Talk.rcf", "disc"), put("disc/default.xbe", "disc"), put("disc/fe.rcf", "disc");
        put("mods/b second/sound/MUSIC.rcf", "second!"), put("mods/b second/SOUND/talk.rcf", "second!");
        put("mods/A first/sound/music.rcf", "first"), put("mods/A first/default.xbe", "first"), put("mods/A first/.git/fe.rcf", "first");
        put("mods/A first/sound/new.rcf", "first");
        put("mods/off/fe.rcf", "off"), put("mods/off/off.txt", "");
        const auto read = [&](const char* name) -> std::string {
            Guest g;
            const uint32_t handle = g.alloc(4), iosb = g.alloc(8), buf = g.alloc(64);
            const std::string full = std::string("\\Device\\CdRom0\\") + name;
            if (g.call("NtOpenFile", {handle, 0x80100000, g.attributes(full.c_str()), iosb, 1, 0x60})) return "none";
            CHECK(g.call("NtReadFile", {g.u32(handle), 0, 0, 0, iosb, buf, 64, 0}) == 0);
            const std::string text(reinterpret_cast<const char*>(g.ram.get() + buf), g.u32(iosb + 4));
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
            return text;
        };
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});
        CHECK(read("SOUND\\music.RCF") == "first" && read("sound\\Talk.rcf") == "second!" && read("sound\\new.rcf") == "first");
        CHECK(read("default.xbe") == "disc" && read("fe.rcf") == "disc");
        auto mods = platform::mods_in(root / "mods");
        CHECK(mods.size() == 3 && mods[0].name == "A first" && mods[0].on && mods[2].name == "off" && !mods[2].on);
        CHECK(platform::switch_mod(mods[0], false) && platform::switch_mod(mods[2], true));
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});
        CHECK(read("sound\\music.rcf") == "second!" && read("fe.rcf") == "off" && read("sound\\new.rcf") == "none");
        // A mod in a folder of its own inside (as archives are packed) is found; one that replaces nothing, and an archive, are told.
        CHECK(platform::switch_mod(mods[2], false) && platform::switch_mod(mods[1], false));
        put("mods/packed/My pack v2/fe.rcf", "inner"), put("mods/packed/read me.txt", "hello"), put("mods/strange/other/thing.bin", "x"), put("mods/New.ZIP", "");
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});
        CHECK(read("fe.rcf") == "inner" && read("sound\\music.rcf") == "disc");
        CHECK(!platform::found_files().mod_does_nothing("packed") && platform::found_files().mod_does_nothing("strange") && !platform::found_files().mod_does_nothing("off"));
        CHECK(platform::archives_in(root / "mods") == std::vector<std::string>{"New.ZIP"});
        host::register_kernel_io({root / "disc", root / "hdd"});
        CHECK(read("sound\\music.rcf") == "disc" && read("fe.rcf") == "disc");
    }

    // Road Rage's loading pages: into a race, out of it and before it is run again; not its opening view, nor play.
    {
        host::road_rage::LoadingPage page;
        CHECK(page(0x10, 4) && page(0x200, 4) && page(0x800, 4) && !page(0x10, 300) && !page(0x20, 4) && !page(0x4, 4) && !page(0x1000, 4));
        // Out of a race: the page alone, not what the results show later, and again after the next race.
        CHECK(!page(0x40, 700) && page(8, 4) && page(8, 4) && !page(8, 71) && !page(8, 4) && !page(4, 5) && page(8, 4));
    }

    // A mod's file inside one of the game's archives: at a copy's end, the directory pointing there; the others unmoved.
    {
        namespace fs = std::filesystem;
        const fs::path root = scratch() / "qilin_host_tests_rcf";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "disc"), fs::create_directories(root / "mods/Mine/fe.rcf/gui");
        // (Names of the disc's and their hashes there.)
        CHECK(host::rcf::name_hash("ADLIBN.TTF") == 0xAD6AB204 && host::rcf::name_hash("101.1.png") == 0xA6927BF0 && host::rcf::name_hash("apu.p3d") == 0xD0F11AF9);
        std::string archive(0x1000, '\0');
        const auto word = [&](size_t at, uint32_t given) { std::memcpy(&archive[at], &given, 4); };
        std::memcpy(archive.data(), "RADCORE CEMENT LIBRARY", 22);
        word(32, 0x01000201), word(36, 2048), word(44, 0x30), word(0x30, 2), word(0x34, 0x100);
        const std::string names[2] = {"gui\\One.png", "gui\\Two.png"};
        size_t at = 0x108;
        word(0x100, 2);
        for (uint32_t k = 0; k < 2; ++k) {
            word(0x40 + 12 * k, host::rcf::name_hash(names[k])), word(0x44 + 12 * k, 0x800 + 0x10 * k), word(0x48 + 12 * k, 3);
            word(at, uint32_t(names[k].size() + 1)), std::memcpy(&archive[at + 4], names[k].data(), names[k].size()), at += 8 + names[k].size() + 1;
            std::memcpy(&archive[0x800 + 0x10 * k], k ? "two" : "one", 3);
        }
        std::ofstream(root / "disc/FE.rcf", std::ios::binary) << archive;
        std::ofstream(root / "mods/Mine/fe.rcf/gui/two.PNG", std::ios::binary) << "another";
        std::ofstream(root / "mods/Mine/fe.rcf/three.png", std::ios::binary) << "none there";
        const auto built = [&] {
            std::vector<fs::path> files;
            for (fs::directory_iterator it(root / "mods-built", ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path());
            return files;
        };
        const auto size_read = [&] {  // the archive's, as the game opens it
            Guest g;
            const uint32_t handle = g.alloc(4), iosb = g.alloc(8), buf = g.alloc(0x2000);
            CHECK(g.call("NtOpenFile", {handle, 0x80100000, g.attributes("\\Device\\CdRom0\\fe.rcf"), iosb, 1, 0x60}) == 0);
            CHECK(g.call("NtReadFile", {g.u32(handle), 0, 0, 0, iosb, buf, 0x2000, 0}) == 0);
            const uint32_t n = g.u32(iosb + 4);
            if (n == 0x1800) {
                CHECK(g.u32(buf + 0x50) == 0x1000 && g.u32(buf + 0x54) == 7 && g.u32(buf + 0x44) == 0x800 && g.u32(buf + 0x48) == 3);
                CHECK(std::memcmp(g.ram.get() + buf + 0x1000, "another", 8) == 0 && std::memcmp(g.ram.get() + buf + 0x800, "one", 3) == 0);
            }
            CHECK(g.call("NtClose", {g.u32(handle)}) == 0);
            return n;
        };
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});
        CHECK(size_read() == 0x1800 && built().size() == 1);
        const auto first = built();
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});  // (kept)
        CHECK(size_read() == 0x1800 && built() == first);
        fs::remove(root / "mods/Mine/fe.rcf/gui/two.PNG", ec);
        host::register_kernel_io({.disc = root / "disc", .data = root / "hdd", .mods = root / "mods"});
        CHECK(size_read() == 0x1000 && built().empty());  // nothing of it replaced: the disc's own
        host::register_kernel_io({root / "disc", root / "hdd"});
    }

    // Road Rage's cheats, hidden car and films, from the settings.
    {
        Guest g;
        g.ram = std::make_unique<uint8_t[]>(0x300000);
        g.c.mem = g.ram.get();
        g.c.mem_size = 0x300000;
        platform::Settings settings;
        host::D3dConfig cfg;
        cfg.settings = &settings;
        host::register_hit_and_run_d3d(cfg);
        constexpr uint32_t cheats = 0x207B8C, limousine_by = 0x207B90 + 4 * 5, state = 0x206944, no_films = 0x2067EE;
        static_assert(platform::kCheatNames.size() == host::extras::kCheats.size());
        for (size_t k = 0; k < platform::kCheatNames.size(); ++k) CHECK(host::extras::kCheats[k].name == platform::kCheatNames[k]);
        g.put32(limousine_by, 0xFFFFFFFF);
        const auto look = [&] { host::road_rage_extras(g.c); return g.u32(cheats); };
        CHECK(look() == 0 && g.c.mem[no_films] == 0);
        settings.opening_films = false;
        g.put32(cheats, 0x200);  // slow motion, typed in
        settings.cheats = 0b100001;  // night, slow motion
        settings.hidden_car = platform::Settings::HiddenCar::Limousine;
        CHECK(look() == 0x228 && g.u32(limousine_by) == 0 && g.c.mem[no_films] == 1);
        g.put32(cheats, 0), g.put32(limousine_by, 0xFFFFFFFF);  // the front end anew
        CHECK(look() == 0x228 && g.u32(limousine_by) == 0);
        settings.cheats = 1, settings.hidden_car = platform::Settings::HiddenCar::None;
        CHECK(look() == 8 && g.u32(limousine_by) == 0xFFFFFFFF);
        g.put32(cheats, 0x208);  // typed in beside ours, and the player's
        settings.cheats = 0;
        CHECK(look() == 0x200);
        // The films: decided before they begin, as late as the legal screens, and the front end's own are shown.
        settings.opening_films = true;
        (void)look();
        CHECK(g.c.mem[no_films] == 0);
        settings.opening_films = false;
        g.put32(state, 0x8000);
        for (int k = 0; k < 100; ++k) (void)look();
        g.put32(state, 0x2000);
        (void)look();
        CHECK(g.c.mem[no_films] == 1);
        g.put32(state, 2);
        settings.opening_films = true;
        (void)look();
        CHECK(g.c.mem[no_films] == 1);
        g.put32(state, 4);
        settings.opening_films = false;
        (void)look();
        CHECK(g.c.mem[no_films] == 1);  // (the films' end asks it still)
        for (int k = 0; k < 60; ++k) (void)look();
        CHECK(g.c.mem[no_films] == 0);
        g.put32(state, 1);
        (void)look();
        CHECK(g.c.mem[no_films] == 0);
    }

    // The holiday costume: the game's own answer by the calendar, else the settings'.
    {
        Guest g;
        platform::Settings settings;
        host::D3dConfig cfg;
        cfg.settings = &settings;
        host::register_hit_and_run_d3d(cfg);
        using Costume = platform::Settings::HolidayCostume;
        const std::pair<Costume, uint32_t> costumes[] = {{Costume::Calendar, 0x1A}, {Costume::Halloween, 0x11}, {Costume::Thanksgiving, 0x12},
                                                         {Costume::Christmas, 0x13}, {Costume::NewYear, 0x14}};
        for (const auto& [costume, character] : costumes) {
            settings.holiday_costume = costume;
            g.c.eax = 0x1A;  // no holiday today
            host::holiday_costume_found(g.c);
            CHECK(g.c.eax == character);
        }
        settings.holiday_costume = Costume::Calendar;
        g.c.eax = 0x13;  // Christmas day
        host::holiday_costume_found(g.c);
        CHECK(g.c.eax == 0x13);
    }

    // A real native 4:3 -> 16:9 switch can equal an earlier widened aspect.
    // It must be treated as a new native input, not a cached host value.
    {
        Guest g;
        host::D3dConfig cfg;
        cfg.native_aspect = 16.0f / 9.0f;
        cfg.boot_aspect = 64.0f / 27.0f;
        host::register_hit_and_run_d3d(cfg);
        g.c.ecx = 0x4000;
        g.c.esp = 0xE0000;
        for (float native : {4.0f / 3.0f, 16.0f / 9.0f}) {
            g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(1.2f));
            g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(native));
            host::hit_and_run_projection_built(g.c);
            const float aspect = std::bit_cast<float>(g.u32(g.c.esp + 8));
            CHECK(std::fabs(aspect - native * (4.0f / 3.0f)) < 1e-5f);
            const uint32_t camera = g.c.ecx;
            g.c.ecx = 0;
            host::hit_and_run_projection_finished(g.c);
            CHECK(g.u32(camera + 0x14) == std::bit_cast<uint32_t>(native));
            g.c.ecx = camera;
        }
    }

    // A cached startup camera must not make the native GUI's 90-degree
    // projection look like world geometry once a gameplay camera is applied.
    {
        Guest g;
        host::D3dConfig cfg;
        cfg.native_aspect = cfg.boot_aspect = 16.0f / 9.0f;
        host::register_hit_and_run_d3d(cfg);
        g.c.esp = 0xE0000;
        g.c.ecx = 0x7000;
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(1.57079637f));
        g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(4.0f / 3.0f));
        host::hit_and_run_projection_built(g.c);
        host::hit_and_run_projection_finished(g.c);
        g.c.ecx = 0x7100;
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(1.2f));
        g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(cfg.native_aspect));
        host::hit_and_run_projection_built(g.c);
        CHECK(g.u32(g.c.esp + 4) == std::bit_cast<uint32_t>(1.2f));
        host::hit_and_run_projection_finished(g.c);
        g.put32(0x7110, std::bit_cast<uint32_t>(1.2f));
        g.put32(0x7114, std::bit_cast<uint32_t>(cfg.native_aspect));
        host::hit_and_run_camera_apply(g.c);
        CHECK(host::hit_and_run_camera_projection(1.0f / std::tan(0.6f), cfg.native_aspect));
        CHECK(!host::hit_and_run_camera_projection(1, 4.0f / 3.0f));
        host::hit_and_run_camera_applied(g.c);
    }

    // Reused camera memory can receive an unhandled FOV. This call must keep
    // the guest's result instead of restoring values cached by an older call.
    {
        Guest g;
        host::D3dConfig cfg;
        cfg.native_aspect = 16.0f / 9.0f;
        cfg.boot_aspect = 64.0f / 27.0f;
        host::register_hit_and_run_d3d(cfg);
        g.c.ecx = 0x6000;
        g.c.esp = 0xE0000;
        g.put32(g.c.esp + 4, std::bit_cast<uint32_t>(0.9f));
        g.put32(g.c.esp + 8, std::bit_cast<uint32_t>(cfg.native_aspect));
        host::hit_and_run_projection_built(g.c);
        const float aspect = std::bit_cast<float>(g.u32(g.c.esp + 8));
        const float cotangent = 1.0f / std::tan(std::bit_cast<float>(g.u32(g.c.esp + 4)) / 2);
        host::hit_and_run_projection_finished(g.c);
        g.put32(g.c.esp + 4, 0);
        host::hit_and_run_projection_built(g.c);
        g.put32(0x6010, 0);  // the original setter wrote the unhandled values
        g.put32(0x6014, std::bit_cast<uint32_t>(cfg.native_aspect));
        g.c.ecx = 0;  // the setter clobbers ecx
        host::hit_and_run_projection_finished(g.c);
        CHECK(g.u32(0x6010) == 0);
        CHECK(g.u32(0x6014) == std::bit_cast<uint32_t>(cfg.native_aspect));
        CHECK(!host::hit_and_run_camera_projection(cotangent, aspect));

        // An untracked Apply can change the object itself. The host must
        // leave those changes alone because it made no temporary override.
        g.c.ecx = 0x6000;
        host::hit_and_run_camera_apply(g.c);
        g.put32(0x6010, std::bit_cast<uint32_t>(0.8f));
        host::hit_and_run_camera_applied(g.c);
        CHECK(g.u32(0x6010) == std::bit_cast<uint32_t>(0.8f));
    }
    {
        // Work the game does once a frame drawn (Hit & Run's smoke) is done 60 times a second at most.
        const auto count = [](double rate, double jitter) {
            host::FrameShare share;
            int due = 0;
            for (int i = 0; i < int(rate); ++i) due += share.due(uint64_t(i), 5.0 + i / rate + (i % 2 ? jitter : 0.0));
            return due;
        };
        CHECK(count(60, 0) == 60);
        CHECK(count(60, 0.001) == 60);  // a frame early or late is still one
        CHECK(count(30, 0) == 30);
        for (const double rate : {75.0, 144.0, 300.0, 1000.0}) CHECK(std::abs(count(rate, 0) - 60) <= 1);
        host::FrameShare share;
        CHECK(share.due(1, 0.0));
        CHECK(share.due(1, 0.001));  // everything drawn in a frame alike
        CHECK(!share.due(2, 0.004));
        CHECK(!share.due(2, 0.018));
        CHECK(share.due(3, 0.018));
        CHECK(!share.due(4, 0.022));
        // And what it adds or eases once a frame goes as far in the same time at any rate, the console's frames untouched.
        CHECK(host::frame_part(16) == 1.0f && host::frame_part(33) == 1.0f && host::frame_part(15) == 1.0f);
        CHECK(host::eased(0.4f, 1.0f) == 0.4f && host::faded(0.5f, 0.6f, 0.1f, 1.0f) == 0.6f);
        for (const uint32_t ms : {2u, 4u, 8u}) {
            const float part = host::frame_part(ms);
            float left = 1.0f, fade = 0.0f;
            for (uint32_t at = 0; at < 80; at += ms) left *= 1.0f - host::eased(0.3f, part), fade = host::faded(fade, fade + 0.1f, 0.1f, part);
            CHECK(std::abs(left - std::pow(0.7f, 4.8f)) < 1e-3f);
            CHECK(std::abs(fade - 0.48f) < 1e-3f);
        }
        // A sound's volume goes to its new level by at most a tenth a frame, and no further.
        const auto quieter = [](float part) {
            float now = 1.0f;
            uint32_t frames = 0;
            for (; now != 0.25f && frames < 1000; ++frames) now = host::stepped(now, std::max(now - 0.1f, 0.25f), 0.1f, part);
            return float(frames) * part;
        };
        CHECK(quieter(1.0f) == 8.0f && std::abs(quieter(0.24f) - 7.5f) < 0.3f && std::abs(quieter(0.12f) - 7.5f) < 0.3f);
        CHECK(host::stepped(0.2f, 0.25f, 0.1f, 1.0f) == 0.25f && host::stepped(0.2f, 0.21f, 0.1f, 0.5f) == 0.21f);
        // A car found to skid on every other frame is told to its sound no more often than on the console.
        for (const double rate : {144.0, 550.0, 1000.0}) {
            host::FrameShare heard;
            host::HeldAnswer skids;
            int changes = 0;
            float last = 0.0f;
            for (int i = 0; i < int(rate); ++i) {
                const double now = 5.0 + i / rate;
                const float told = skids.told(i % 2 ? 0.5f : 0.0f, heard.due(uint64_t(i), now), now);
                changes += told != last, last = told;
            }
            CHECK(changes <= 61);
        }
        // A held button's work: at once, then 60 times a second at most, also after a long wait.
        for (const double rate : {60.0, 144.0, 240.0, 1000.0}) {
            host::FrameApart held;
            CHECK(held.due(3.0) && held.due(5.0));
            CHECK(!held.due(5.004) && !held.due(5.012));
            int due = 0;
            for (int i = 0; i < int(rate); ++i) due += held.due(9.0 + i / rate);
            CHECK(std::abs(due - 60) <= 1);
        }
        // What a car's way turns: it stands still under 0.6 m/s and turns all of the way above it, at any rate.
        const auto turned = [](float speed, float part) {
            float at = 0.0f, shown = 0.0f, turn = 0.0f;
            for (float frames = 0.0f; frames < 60.0f; frames += part) {
                at += speed * part / 60.0f;
                const float way = at - shown;
                if (way > 0.01f) turn += way;
                if (!host::way_kept(way, 0.01f, part)) shown = at;
            }
            return turn;
        };
        for (const float part : {1.0f, 0.48f, 0.24f, 0.06f}) {
            CHECK(turned(0.5f, part) == 0.0f);
            for (const float speed : {0.7f, 2.0f, 30.0f}) CHECK(std::abs(turned(speed, part) - speed) < 0.05f + speed * part / 60.0f);
        }
        CHECK(!host::way_kept(0.008f, 0.01f, 1.0f) && host::way_kept(-0.008f, 0.01f, 0.24f));
        // A joint past its limit is let back as far in the same time.
        for (const uint32_t ms : {1u, 4u, 8u}) {
            float excess = 1.0f;
            for (uint32_t at = 0; at < 480; at += ms) excess *= 1.0f - host::eased(0.01f, host::frame_part(ms));
            CHECK(std::abs(excess - std::pow(0.99f, 28.8f)) < 1e-3f);
        }
        // A turn of 0.06 radians a second: made by the game at 60 a second, left out
        // by it at 240 and so made here; the console's own standstill stays one.
        const float least_turn = std::sqrt(1e-7f);
        CHECK(!host::small_turn({0, 0.0002f, 0}, least_turn, 1.0f));
        float slowly = 0;
        for (int i = 0; i < 240; ++i)
            if (const auto t = host::small_turn({0, 0.06f / 240, 0}, least_turn, 0.25f)) slowly += 2 * std::asin((*t)[2]);
        CHECK(std::abs(slowly - 0.06f) < 1e-4f);
        CHECK(!host::small_turn({0.018f / 240, 0, 0}, least_turn, 0.25f));
        CHECK(!host::small_turn({0, 0, 0}, least_turn, 0.25f));
        host::HeldAnswer skids;
        CHECK(skids.told(0.5f, false, 5.0) == 0.5f);  // the first is told at once
        CHECK(skids.told(0.0f, false, 5.002) == 0.5f && skids.told(0.0f, true, 5.016) == 0.0f);
        CHECK(skids.told(1.0f, false, 5.018) == 0.0f && skids.told(1.0f, false, 5.2) == 1.0f);
        const auto blend = [](float ms) {  // a camera's move of 600 ms at 0.6 of the frames' time
            float lost = 0.0f, done = 0.0f, passed = 0.0f;
            while (done < 600.0f && passed < 5000.0f) done += host::whole_ms(ms * 0.6f, lost), passed += ms;
            return passed;
        };
        for (const float ms : {1.0f, 3.0f, 8.0f, 16.0f}) CHECK(std::abs(blend(ms) - 1000.0f) <= 2.0f * ms);
        const auto jump = [](float step) {  // Homer's: 9.747 m/s up, 25 m/s2 down
            float rise = 9.747f, height = 0.0f, top = 0.0f;
            while (rise > -9.0f) rise -= 25.0f * step, height += (rise + host::jump_step(-25.0f, step)) * step, top = std::max(top, height);
            return top;
        };
        for (const float rate : {120.0f, 300.0f, 720.0f}) CHECK(std::abs(jump(1.0f / rate) - jump(1.0f / 60.0f)) < 0.01f);
        CHECK(host::jump_step(-25.0f, 0.016f) == 0.0f);
        CHECK(host::faded(0.98f, 1.0f, 0.1f, 0.5f) == 1.0f && host::faded(0.02f, 0.0f, 0.1f, 0.5f) == 0.0f);
    }

    // A portrait's icon and text move as one group; centred messages and
    // screen fills do not move. Insets operate after aspect correction.
    {
        using host::hud::Rect;
        CHECK(host::hud::gui_projection(1, 4.0f / 3.0f, false, true));
        CHECK(!host::hud::gui_projection(1, 4.0f / 3.0f, true, true));
        CHECK(!host::hud::gui_projection(1, 16.0f / 9.0f, false, true));
        CHECK(!host::hud::gui_projection(1, 4.0f / 3.0f, false, false));
        // The radar's map goes with its dial.
        const Rect radar{469, 588, 320, 440};
        CHECK(host::hud::dial_shown(std::array<Rect, 3>{Rect{74, 351, 333, 405}, radar, Rect{469, 579, 320, 427}}, radar));
        CHECK(!host::hud::dial_shown(std::array<Rect, 3>{Rect{74, 351, 333, 405}, radar, Rect{521, 544, 365, 386}}, radar));
        CHECK(!host::hud::dial_shown({}, radar));
        // Its fade to black takes no alpha test; its other draws keep theirs.
        CHECK(host::hud::plain_fade(false, true, true, false));
        CHECK(!host::hud::plain_fade(true, true, true, false));
        CHECK(!host::hud::plain_fade(false, false, true, false));
        CHECK(!host::hud::plain_fade(false, true, false, false));
        CHECK(!host::hud::plain_fade(false, true, true, true));
        // Hit & Run's 3D view, short of the frame by one each way, fills it;
        // the minimap's, a film's or a half's stays.
        using View = std::array<uint32_t, 4>;
        CHECK((host::hud::filled_view({0, 0, 639, 479}, 640, 480) == View{0, 0, 640, 480}));
        CHECK((host::hud::filled_view({0, 0, 718, 479}, 720, 480) == View{0, 0, 720, 480}));
        CHECK((host::hud::filled_view({0, 0, 640, 480}, 640, 480) == View{0, 0, 640, 480}));
        CHECK((host::hud::filled_view({0, 0, 720, 479}, 720, 480) == View{0, 0, 720, 480}));  // the closing circle's
        CHECK((host::hud::filled_view({0, 0, 720, 478}, 720, 480) == View{0, 0, 720, 478}));
        CHECK((host::hud::filled_view({0, 0, 639, 480}, 640, 480) == View{0, 0, 639, 480}));
        CHECK((host::hud::filled_view({500, 340, 100, 100}, 640, 480) == View{500, 340, 100, 100}));
        CHECK((host::hud::filled_view({0, 0, 640, 240}, 640, 480) == View{0, 0, 640, 240}));
        std::array<float, 16> gui = {1, 0, 0, 0, 0, 1.33333f, 0, 0, 0, 0, 1.0101f, 1, 0, 0, -0.101f, 0};
        CHECK(host::hud::gui_camera(gui));
        gui[5] = 1.77778f;  // a wide camera
        CHECK(!host::hud::gui_camera(gui));
        gui[5] = 1.33333f, gui[11] = 0, gui[15] = 1;  // flat
        CHECK(!host::hud::gui_camera(gui));
        // The television frame's tiles, at 640 and 720 across; not a line of text.
        CHECK((host::hud::full_frame_tile({0, 254, 0.5f, 254.5f}, 640, 480) && host::hud::full_frame_tile({571.5f, 713.25f, 380.5f, 442.5f}, 720, 480)));
        CHECK((host::hud::full_frame_tile({634, 664, 472.5f, 502.5f}, 640, 480) && !host::hud::full_frame_tile({254, 508, 60, 90}, 640, 480)));
        CHECK((!host::hud::full_frame_tile({220, 420, 0, 254}, 640, 480) && !host::hud::full_frame_tile({0, 640, 0, 480}, 640, 480)));
        CHECK(host::hud::cinematic_bar_away({-1, 641, -60, 1}, 640, 480) && host::hud::cinematic_bar_away({-1, 641, 479, 540}, 640, 480));
        CHECK(!host::hud::cinematic_bar_away({-1, 641, -20, 40}, 640, 480) && !host::hud::cinematic_bar_away({0, 100, 0, 1}, 640, 480));
        const std::array<host::hud::Vertex, 4> padded = {{{0, 0, 0, 0}, {100, 0, 1, 0}, {100, 100, 1, 1}, {0, 100, 0, 1}}};
        const auto visible = host::hud::alpha_extent(padded, {0.2f, 0.8f, 0.25f, 0.75f});
        CHECK(std::fabs(visible[0] - 20) < 1e-4f && std::fabs(visible[1] - 80) < 1e-4f);
        CHECK(std::fabs(visible[2] - 25) < 1e-4f && std::fabs(visible[3] - 75) < 1e-4f);
        const std::array<host::hud::Vertex, 4> turned = {{{100, 0, 0, 0}, {100, 100, 1, 0}, {0, 100, 1, 1}, {0, 0, 0, 1}}};
        const auto rotated = host::hud::alpha_extent(turned, {0.2f, 0.8f, 0.25f, 0.75f});
        CHECK(std::fabs(rotated[0] - 25) < 1e-4f && std::fabs(rotated[1] - 75) < 1e-4f);
        CHECK(std::fabs(rotated[2] - 20) < 1e-4f && std::fabs(rotated[3] - 80) < 1e-4f);
        // Two words of a centred line stay together; an icon and the map don't join.
        const std::array<Rect, 4> hud_pieces = {{{55, 315, 225, 259}, {358, 675, 224, 260}, {40, 125, 30, 110}, {525, 655, 320, 420}}};
        const Rect line = host::hud::text_line(hud_pieces[0], hud_pieces, 720, 480);
        CHECK((line == Rect{55, 675, 224, 260}));
        CHECK(host::hud::text_line(hud_pieces[2], hud_pieces, 720, 480) == hud_pieces[2] && host::hud::text_line(hud_pieces[3], hud_pieces, 720, 480) == hud_pieces[3]);
        // Hit & Run's mission corner: the icon, the count and the clock move as
        // one, and the icon on its way from the message's box moves over evenly,
        // its tiles together.
        const auto share = [](const Rect& r, std::span<const Rect> before) {
            const Rect group = host::hud::text_line(host::hud::grown(r, before, 720, 480), before, 720, 480);
            return host::hud::mission_corner_share(r, group, before, 720, 480);
        };
        const std::array<Rect, 4> at_top = {{{122, 185, 30, 84}, {122, 185, 84, 120}, {208, 283, 46, 91}, {207, 283, 107, 135}}};
        for (const Rect& r : at_top) CHECK(share(r, at_top) == 1.0f && share(r, {}) == 1.0f);
        const std::array<Rect, 4> flying = {{{122, 185, 232, 286}, {122, 185, 286, 322}, {208, 283, 46, 91}, {207, 283, 107, 135}}};
        CHECK((share({122, 185, 205, 259}, flying) == share({122, 185, 259, 295}, flying) && share({122, 185, 205, 259}, flying) > 0.4f &&
               share({122, 185, 205, 259}, flying) < 0.7f && share(flying[2], flying) == 1.0f));
        CHECK((share({122, 185, 348, 402}, {}) == 0.0f && share({122, 185, 402, 438}, {}) == 0.0f));
        CHECK((share(hud_pieces[0], hud_pieces) < 0 && share(hud_pieces[1], hud_pieces) < 0 && share(hud_pieces[3], hud_pieces) < 0));
        const std::array<Rect, 2> under = {{{137, 175, 161, 186}, {137, 221, 186, 212}}};  // two lines under the icon
        CHECK(share(under[0], under) == 1.0f && share(under[1], under) == 1.0f);
        const std::array<Rect, 2> failed = {{{190, 330, 50, 80}, {345, 530, 50, 80}}};  // a line across the middle, at the top
        CHECK(share(failed[0], failed) < 0);
        // A mission's card and the arms that bring and take it, at 21:9: at rest
        // they stay, and what the game has off its own screen is off this one.
        {
            const Rect card = {144, 579, 56, 440}, title = {200, 500, 70, 95};
            CHECK(host::hud::mission_card(card, 720, 480) && host::hud::mission_card({-460, -25, 56, 440}, 720, 480) &&
                  !host::hud::mission_card({0, 720, 0, 480}, 720, 480) && !host::hud::mission_card({180, 540, 56, 300}, 720, 480));
            const float k = 0.761905f;
            const auto at = [](const Rect& r, float x) { return Rect{r[0] + x, r[1] + x, r[2], r[3]}; };
            const auto shown = [&](const Rect& r, const Rect& on, std::span<const Rect> before) {
                const float x = host::hud::mission_card_offset(r, on, on, before, 720, 480, k);
                return std::array{360 + (r[0] - 360) * k + x, 360 + (r[1] - 360) * k + x};
            };
            CHECK(host::hud::mission_card_offset(title, card, card, {}, 720, 480, k) == 0.0f);
            CHECK(shown(at(card, 576), at(card, 576), {})[0] > 719.99f && shown(at(card, -580), at(card, -580), {})[1] < 0.01f);
            // The card and all on it go together.
            CHECK(host::hud::mission_card_offset(at(title, 200), at(card, 200), card, {}, 720, 480, k) ==
                  host::hud::mission_card_offset(at(card, 200), at(card, 200), card, {}, 720, 480, k));
            // An arm's tiles: its shaft and the plate that holds the card, over its edge.
            const std::array<Rect, 3> arm = {{{100, 153, 75, 201}, {153, 178, 75, 201}, {73, 99, 123, 185}}};
            for (const float x : {0.0f, -90.0f, -178.0f}) {
                const std::array<Rect, 4> now = {at(arm[0], x), at(arm[1], x), at(arm[2], x), title};
                const float moved = host::hud::mission_card_offset(now[0], card, card, now, 720, 480, k);
                for (size_t i = 1; i < 3; ++i) CHECK(host::hud::mission_card_offset(now[i], card, card, now, 720, 480, k) == moved);
                CHECK(host::hud::mission_card_offset(title, card, card, now, 720, 480, k) == 0.0f);
                CHECK(x == 0 ? std::fabs(moved) < 0.5f : moved < -40);
                if (x == -178) CHECK(shown(now[1], card, now)[1] < 0.5f);
            }
            // The arm nearer than it was: its tiles still go together.
            const std::array<Rect, 3> was = {at(arm[0], -40), at(arm[1], -40), at(arm[2], -40)};
            for (size_t i = 1; i < 3; ++i)
                CHECK(host::hud::mission_card_offset(at(arm[i], -31), card, card, was, 720, 480, k) ==
                      host::hud::mission_card_offset(at(arm[0], -31), card, card, was, 720, 480, k));
            const std::array<Rect, 2> other = {{{720, 772, 294, 420}, {772, 797, 294, 420}}};  // the one from the right, about to come
            CHECK(shown(other[0], card, other)[0] > 719.5f);
        }
        const std::array<Rect, 2> portrait = {{{123, 160, 38, 110}, {160, 185, 38, 110}}};
        for (const float k : {1.0f, 0.75f, 0.5f}) {
            const auto a = host::hud::corner_inset(portrait[0], portrait, 720, 480, k, 5, 5);
            const auto b = host::hud::corner_inset(portrait[1], portrait, 720, 480, k, 5, 5);
            CHECK(std::fabs(a.x - b.x) < 1e-5f && a.y == b.y);
            CHECK(std::fabs(360 + (123 - 360) * k + a.x - 36) < 1e-5f);
            CHECK(38 + a.y == 24);
            const auto centre = host::hud::corner_inset({300, 420, 160, 210}, {}, 720, 480, k, 25, 25);
            const auto fill = host::hud::corner_inset({0, 720, 0, 480}, {}, 720, 480, k, 25, 25);
            CHECK(centre.x == 0 && centre.y == 0 && fill.x == 0 && fill.y == 0);
        }
        const std::array<Rect, 2> map = {{{486, 586, 320, 440}, {487, 585, 321, 439}}};
        const auto viewport = host::hud::corner_inset(map[0], map, 720, 480, 0.75f, 25, 25);
        const auto map_frame = host::hud::corner_inset(map[1], map, 720, 480, 0.75f, 25, 25);
        CHECK(viewport.x == map_frame.x && viewport.y == map_frame.y);
        CHECK(std::fabs(360 + (586 - 360) * 0.75f + viewport.x - 540) < 1e-5f);
        CHECK(440 + viewport.y == 360);
        const auto edge = host::hud::corner_inset(map[0], map, 720, 480, 1, 0, 0);
        CHECK(586 + edge.x == 718 && 440 + edge.y == 478);
        // Custom placement where the HUD is squeezed about the screen's
        // edges: a corner group about its own side, all its pieces moved
        // alike to the insets; nothing outside the corners moves.
        host::hud::Placement placed, twin;
        const std::array<Rect, 2> timer = {{{40, 80, 30, 50}, {82, 120, 30, 50}}};
        for (const float k : {1.0f, 0.75f, 0.5f}) {
            CHECK(host::hud::corner_placement(timer[0], timer, 640, 480, k, 5, 10, &placed));
            CHECK(host::hud::corner_placement(timer[1], timer, 640, 480, k, 5, 10, &twin));
            CHECK(placed.about == 0 && std::fabs(40 * k + placed.offset.x - 32) < 1e-4f && std::fabs(30 + placed.offset.y - 48) < 1e-4f);
            CHECK(twin.about == placed.about && twin.offset.x == placed.offset.x && twin.offset.y == placed.offset.y);
        }
        CHECK(host::hud::corner_placement({560, 620, 420, 450}, {}, 640, 480, 0.75f, 0, 0, &placed));
        CHECK(placed.about == 640 && std::fabs(640 + (620 - 640) * 0.75f + placed.offset.x - 638) < 1e-4f && 450 + placed.offset.y == 478);
        CHECK(!host::hud::corner_placement({280, 360, 200, 240}, {}, 640, 480, 0.75f, 5, 5, &placed));  // a message in the middle
        CHECK(!host::hud::corner_placement({20, 60, 220, 260}, {}, 640, 480, 0.75f, 5, 5, &placed));    // the left side's middle
        CHECK(!host::hud::corner_placement({0, 640, 0, 480}, {}, 640, 480, 0.75f, 5, 5, &placed));      // a fill
        // A timer and the score well under it: one corner, moved together.
        const std::array<Rect, 2> rows = {{{30, 100, 50, 80}, {30, 80, 100, 125}}};
        CHECK(host::hud::corner_placement(rows[0], rows, 640, 480, 1, 10, 10, &placed));
        CHECK(host::hud::corner_placement(rows[1], rows, 640, 480, 1, 10, 10, &twin));
        CHECK(placed.offset.x == twin.offset.x && placed.offset.y == twin.offset.y && 50 + placed.offset.y == 48);
        // Button prompts down the right side, a bar in the middle beside them:
        // the prompts move together, the bar isn't part of their corner.
        const std::array<Rect, 3> prompts = {{{420, 625, 72, 123}, {420, 625, 148, 199}, {224, 416, 42, 90}}};
        CHECK(host::hud::corner_placement(prompts[0], prompts, 640, 480, 1, 10, 10, &placed));
        CHECK(host::hud::corner_placement(prompts[1], prompts, 640, 480, 1, 10, 10, &twin));
        CHECK(placed.about == 640 && 625 + placed.offset.x == 576 && 72 + placed.offset.y == 48);
        CHECK(twin.offset.x == placed.offset.x && twin.offset.y == placed.offset.y);
        CHECK(!host::hud::corner_placement(prompts[2], prompts, 640, 480, 1, 10, 10, &placed));
        // The clock beside the timer pulses (issue 11): once it has been its
        // widest, the timer stays where it is; the widest long gone, it moves up.
        {
            host::hud::SteadyEdges steady;
            const Rect digits = {98, 167, 49, 83};
            float still = 0;
            for (uint64_t n = 0; n < 1000; ++n) {
                const float pulse = n < 500 ? float(n % 12) : 11.0f;
                const std::array<Rect, 2> pieces = {{{52 + pulse, 86 - pulse, 50 + pulse / 2, 78 - pulse / 2}, digits}};
                host::hud::Placement at;
                CHECK(host::hud::corner_placement(digits, pieces, 640, 480, 0.5f, 3, 3, &at, &steady, n));
                if (n == 0) still = at.offset.x;
                if (n < 500) CHECK(at.offset.x == still);
                if (n == 999) CHECK(std::fabs(at.offset.x - (still - 5.5f)) < 0.01f);
            }
            // Another group in the same corner, further off, has its own edge.
            CHECK(steady.hold(true, true, 90, 109, 999, 640, 480).x == 90 && steady.hold(true, true, 58, 49, 999, 640, 480).x == 58);
        }
        // A head-to-head's flag comes to the money's corner and goes again: the
        // corner glides there and back, and is the inset's both times.
        {
            host::hud::SteadyEdges steady;
            const Rect money = {60, 130, 60, 84}, flag = {42, 74, 40, 72};
            float x = 0, y = 0;
            for (uint64_t n = 0; n < 700; ++n) {
                const bool held = n >= 200 && n < 400;
                std::vector<Rect> pieces{money};
                if (n > 200 && n <= 400) pieces.push_back(flag);  // the layout is the last frame's
                host::hud::Placement at, of;
                CHECK(host::hud::corner_placement(money, pieces, 640, 480, 1, 3, 3, &at, &steady, n));
                if (held) CHECK(host::hud::corner_placement(flag, pieces, 640, 480, 1, 3, 3, &of, &steady, n));
                if (n) CHECK(std::fabs(at.offset.x - x) < 3 && std::fabs(at.offset.y - y) < 3);  // (18 and 20 at once before)
                if (held && n > 200) CHECK(of.offset.x == at.offset.x && of.offset.y == at.offset.y);
                x = at.offset.x, y = at.offset.y;
                if (n == 199 || n == 699) CHECK(std::fabs(60 + x - 19.2f) < 0.01f && std::fabs(60 + y - 14.4f) < 0.01f);
                if (n == 399) CHECK(std::fabs(42 + x - 19.2f) < 0.01f && std::fabs(40 + y - 14.4f) < 0.01f);
            }
            // At the start, and after a pause, a corner is in its place at once.
            CHECK(steady.hold(true, true, 42, 40, 800, 640, 480).x == 42);
        }
        // Two players: each half of the frame is its player's view, and a
        // piece is placed in the one it lies in; one across both keeps the frame.
        {
            using host::hud::Split;
            CHECK(host::hud::split_of({0, 640, 0, 240}, 640, 480) == Split::Rows && host::hud::split_of({0, 640, 240, 480}, 640, 480) == Split::Rows);
            CHECK(host::hud::split_of({0, 320, 0, 480}, 640, 480) == Split::Columns && host::hud::split_of({320, 640, 0, 480}, 640, 480) == Split::Columns);
            CHECK(host::hud::split_of({0, 640, 0, 480}, 640, 480) == Split::None && host::hud::split_of({45, 170, 315, 440}, 640, 480) == Split::None);
            CHECK(host::hud::split_of({0, 640, 120, 360}, 640, 480) == Split::None);  // half as high, but in the middle
            const Rect whole = {0, 640, 0, 480}, lower = {0, 640, 240, 480}, right_view = {320, 640, 0, 480};
            CHECK(host::hud::player_view(Split::None, {40, 80, 270, 290}, 640, 480) == whole);
            CHECK(host::hud::player_view(Split::Rows, {40, 80, 270, 290}, 640, 480) == lower);
            CHECK(host::hud::player_view(Split::Columns, {350, 400, 20, 40}, 640, 480) == right_view);
            CHECK(host::hud::player_view(Split::Columns, {280, 360, 20, 40}, 640, 480) == whole);
            CHECK(host::hud::squeeze_about(whole, 40, 80, false) == 0 && host::hud::squeeze_about(whole, 560, 600, false) == 640);
            // The trip's stopwatch flying from the middle to the money: no jump on the way.
            {
                bool smooth = true;
                float last = 245 * 0.75f + 80;
                for (float x = 244; x >= 150; --x) {
                    const float about = host::hud::squeeze_about(whole, x - 10, x + 10, false), at = about + (x - about) * 0.75f;
                    smooth &= std::fabs(at - last) < 3;
                    last = at;
                }
                CHECK(smooth && last == 150 * 0.75f && host::hud::side_share(whole, 480, 520) == host::hud::side_share(whole, 120, 160));
            }
            CHECK(host::hud::squeeze_about(whole, 40, 80, true) == 320 && host::hud::squeeze_about(whole, 300, 340, false) == 320);
            {
                // A message (0.86 of the frame wide) sliding out to the right:
                // it is in one place at every step, without a jump, and gone
                // from the picture when the game's has gone.
                const auto shown = [&](float lo, float x) {
                    const float about = host::hud::squeeze_about(whole, lo, lo + 550, false);
                    return about + (x - about) * 0.75f;
                };
                CHECK(host::hud::squeeze_about(whole, 45, 595, false) == 320);
                bool smooth = true;
                for (float lo = 45; lo < 640; lo += 1) {
                    const float step = shown(lo + 1, lo + 1) - shown(lo, lo);
                    smooth &= step > 0 && step < 2;
                }
                CHECK(smooth && std::fabs(shown(640, 640) - 640) < 1e-3f && std::fabs(shown(-550, 0)) < 1e-3f);
                // Its pieces of the last frame are found where they were; a new one hasn't moved.
                const std::array<Rect, 2> before = {Rect{40, 80, 20, 40}, Rect{45, 595, 400, 420}};
                CHECK(host::hud::slide_of({75, 625, 400, 420}, before, 480) == 30 && host::hud::slide_of({40, 80, 20, 40}, before, 480) == 0 &&
                      host::hud::slide_of({75, 600, 400, 420}, before, 480) == 0);
                // The clock's 1:31 turning into 1:3 and a 1, $54 into $44, and
                // 1:00 into :59: no digit slid, nor the colon.
                const std::array<Rect, 7> digits = {{{96, 113, 49, 83}, {122, 135, 53, 80}, {139, 166, 50, 82}, {163, 190, 50, 82},
                                                     {91, 112, 98, 132}, {113, 134, 101, 130}, {133, 153, 100, 130}}};
                CHECK(host::hud::slide_of({168, 185, 49, 83}, digits, 480) == 0 && host::hud::slide_of({113, 133, 100, 130}, digits, 480) == 0 &&
                      host::hud::slide_of({98, 111, 53, 80}, digits, 480) == 0);
                // GAME OVER: the hourglass still turning is the race's; the
                // loading page's text isn't.
                CHECK(host::hud::stands({64, 76, 50, 77}, digits, 480) == false && host::hud::stands({97, 112, 50, 82}, digits, 480) &&
                      !host::hud::stands({163, 235, 144, 158}, digits, 480));
                // MISSION COMPLETED! dropping past the clock's digits: not their line.
                {
                    const std::vector<host::hud::Rect> last = {{98, 111, 53, 80}, {129, 513, 53, 85}}, earlier = {{98, 111, 53, 80}, {129, 513, 30, 62}};
                    CHECK(host::hud::passes(last[1], {98, 111, 53, 80}, last, earlier, 640, 480) &&
                          !host::hud::passes(last[1], {98, 111, 53, 80}, last, last, 640, 480) &&   // (one that rests there is)
                          !host::hud::passes(last[1], {300, 313, 53, 80}, last, earlier, 640, 480));  // (and what moves with it)
                }
                // GO's light, past the frame above and below; a fade isn't.
                CHECK(host::hud::zoomed_past({50, 628, -337, 737}, 480) && !host::hud::zoomed_past({-1, 641, -1, 481}, 480));
                // GAME OVER's sign hangs from the right side, coming in too; a
                // fade, and a wide board that ends inside the picture, don't.
                CHECK(host::hud::hangs_from_right({41, 643, 321, 426}, whole) && host::hud::hangs_from_right({600, 1202, 321, 426}, whole) &&
                      !host::hud::hangs_from_right({1, 641, 1, 481}, whole) && !host::hud::hangs_from_right({20, 620, 100, 200}, whole));
                // Custom placement: one passing a corner leaves the corner's pieces alone.
                host::hud::Placement alone, passed;
                const Rect corner = {45, 170, 315, 440};
                const std::array<Rect, 2> with = {corner, Rect{-300, 100, 400, 420}};
                CHECK(host::hud::corner_placement(corner, std::span(with).first(1), 640, 480, 0.75f, 3, 3, &alone) &&
                      host::hud::corner_placement(corner, with, 640, 480, 0.75f, 3, 3, &passed) && alone.offset.x == passed.offset.x &&
                      alone.offset.y == passed.offset.y);
                CHECK(!host::hud::corner_placement(with[1], with, 640, 480, 0.75f, 3, 3, &passed));
                // The destination's picture and its caption sliding in from the
                // right of the upper player's view: the caption, low in the view,
                // isn't pulled into the corner ahead of the picture, nor on its own.
                const Rect upper = {0, 640, 0, 240};
                bool pulled = false;
                for (float x = 700; x > 480; x -= 5) {
                    const std::array<Rect, 2> sliding = {Rect{x, x + 110, 80, 190}, Rect{x + 10, x + 100, 195, 210}};
                    pulled |= host::hud::corner_placement_in(upper, sliding[1], sliding, 0.75f, 3, 3, &passed);
                }
                CHECK(!pulled);
            }
            {
                // The rating screen's television at 16:9: a camera's picture,
                // widened by 4/3 already, keeps its shape in the squeezed viewport.
                const float k = 0.75f, about = 320, lo = 100, hi = 260;
                const float shift = host::hud::camera_inset_shift(lo, hi, about, k);
                const auto squeezed = [&](float x) { return about + (x - about) * k; };
                const auto camera = [&](float x) { return 180 + (x - 180) * k + shift; };  // x as the 4:3 camera has it
                CHECK(std::fabs(camera(lo) - squeezed(lo)) < 1e-3f && std::fabs(camera(hi) - squeezed(hi)) < 1e-3f);
                CHECK(host::hud::camera_inset_shift(lo, hi, about, 1.0f) == 0);
            }
            CHECK(host::hud::squeeze_about(right_view, 330, 370, false) == 320 && host::hud::squeeze_about(right_view, 460, 500, false) == 480);
            // Side by side, each player's map is by its half's side (too wide for
            // its middle to say so), and one in the middle is not.
            const host::hud::Rect left_view = {0, 320, 0, 480};
            CHECK(host::hud::squeeze_about(left_view, 21, 146, false) == 0 && host::hud::squeeze_about(right_view, 351, 476, false) == 320 &&
                  host::hud::squeeze_about(left_view, 100, 220, false) == 160 && host::hud::squeeze_about(whole, 100, 260, false) > 0);
            // The same timer in both players' corners lands alike in each.
            const std::array<Rect, 2> timers = {{{40, 80, 30, 50}, {40, 80, 270, 290}}};
            CHECK(host::hud::corner_placement_in({0, 640, 0, 240}, timers[0], timers, 0.75f, 5, 10, &placed));
            CHECK(host::hud::corner_placement_in(lower, timers[1], timers, 0.75f, 5, 10, &twin));
            CHECK(placed.offset.x == twin.offset.x && placed.offset.y == twin.offset.y && 270 + twin.offset.y == 264);
            // The destination's picture in its frame, and its caption, slide in
            // under the upper player's flag and money (a head-to-head's own
            // pieces): they stay where they are at every step, and the
            // picture's pieces stay together.
            {
                const Rect upper = {0, 640, 0, 240}, money = {541, 573, 44, 65}, flag = {461, 532, 29, 89};
                std::vector<Rect> layout = {money, flag}, hud, picture;
                host::hud::Placement alone, with;
                CHECK(host::hud::corner_placement_in(upper, money, layout, 0.75f, 3, 3, &alone));
                bool still = true, together = true;
                for (float x = 640; x >= 498; x -= 7) {
                    const std::array<Rect, 6> panel = {{{x + 3, x + 131, 75, 203}, {x, x + 2, 72, 205}, {x + 130, x + 132, 72, 205},
                                                        {x + 2, x + 132, 72, 74}, {x + 2, x + 132, 203, 205}, {x + 14, x + 120, 214, 227}}};
                    layout = {money, flag};
                    layout.insert(layout.end(), panel.begin(), panel.end());
                    host::hud::split_framed_pictures(layout, 480, &hud, &picture);
                    still &= hud.size() == 2 && picture.size() == panel.size();
                    for (const Rect& piece : {money, flag}) {
                        with = {};
                        still &= host::hud::corner_placement_in(upper, piece, host::hud::layout_of(piece, hud, picture), 0.75f, 3, 3, &with) &&
                                 with.offset.x == alone.offset.x && with.offset.y == alone.offset.y && with.about == alone.about;
                    }
                    for (Rect piece : panel) {
                        piece[0] -= 7, piece[1] -= 7;  // where it has slid to since
                        together &= !host::hud::corner_placement_in(upper, piece, host::hud::layout_of(piece, hud, picture), 0.75f, 3, 3, &with);
                    }
                }
                CHECK(still && together);
                // A picture without the frame is the HUD's.
                const std::array<Rect, 2> bare = {{{501, 629, 75, 203}, money}};
                host::hud::split_framed_pictures(bare, 480, &hud, &picture);
                CHECK(hud.size() == 2 && picture.empty());
                // The second player's map, at the first's place in the whole
                // frame: at the bottom insets of its own view, as the first's is.
                const std::array<Rect, 2> maps = {{{45, 170, 106, 231}, {45, 170, 315, 440}}};
                host::hud::Placement first, second;
                CHECK(host::hud::corner_placement_in(upper, maps[0], maps, 0.75f, 3, 3, &first, nullptr, 0, true) &&
                      host::hud::corner_placement_in(lower, maps[1], maps, 0.75f, 3, 3, &second, nullptr, 0, true));
                CHECK(first.offset.x == second.offset.x && 231 + first.offset.y + 240 == 440 + second.offset.y);
            }
            // The destination's picture, waiting off the screen for the rest of
            // the trip, isn't in the clock's corner.
            {
                const Rect clock = {60, 188, 49, 83};
                const std::array<Rect, 3> trip = {{clock, {50, 154, 98, 134}, {-200, -72, 156, 284}}};
                host::hud::Placement there, gone;
                CHECK(host::hud::corner_placement(clock, trip, 640, 480, 0.75f, 3, 3, &there) &&
                      host::hud::corner_placement(clock, std::span<const Rect>(trip).first(2), 640, 480, 0.75f, 3, 3, &gone));
                CHECK(there.offset.x == gone.offset.x && there.offset.y == gone.offset.y);
                CHECK(!host::hud::corner_placement(trip[2], trip, 640, 480, 0.75f, 3, 3, &there));
            }
            CHECK(host::hud::corner_placement_in(right_view, {580, 620, 30, 50}, timers, 0.75f, 0, 0, &placed));
            CHECK(placed.about == 640 && std::fabs(640 + (620 - 640) * 0.75f + placed.offset.x - 638) < 1e-4f);
        }
        // Mission Over (issue 11): the timer and the count, drawn before the
        // board, aren't on it though they touch it, wherever the timer's
        // digits move; the board's own pieces are, one over its side too.
        const std::array<Rect, 7> over = {{{59, 80, 47, 81}, {100, 113, 53, 80}, {138, 167, 50, 83}, {474, 541, 77, 96},
                                           {102, 522, 79, 351}, {452, 467, 169, 195}, {81, 136, 156, 205}}};
        for (std::size_t i = 0; i < over.size(); ++i) {
            const Rect* board = host::hud::board_under(over[i], std::span<const Rect>(over).first(i + 1), 640, 480);
            CHECK(i < 4 ? board == nullptr : board == &over[4]);
        }
        CHECK(!host::hud::board_under({291, 310, 375, 401}, over, 640, 480));  // Accept, below the board
        const std::array<Rect, 2> not_boards = {{{0, 640, 0, 480}, {184, 446, 138, 171}}};  // a fade, a title's plate
        CHECK(!host::hud::board_under({239, 391, 147, 164}, not_boards, 640, 480));
    }

    // Hit & Run retains the original side margins and recognises the
    // animated letterbox, including the strip left at its resting position.
    {
        using host::hud::Rect;
        for (const float scale : {0.5f, 0.75f, 1.0f, 1.1f}) {
            const Rect left = {40, 155, 30, 95}, right = {490, 585, 320, 435};
            const auto l = host::hud::native_margin_offset(left, 720, 480, scale);
            const auto r = host::hud::native_margin_offset(right, 720, 480, scale);
            CHECK(std::fabs(360 + (left[0] - 360) * scale + l.x - left[0]) < 1e-4f);
            CHECK(std::fabs(360 + (right[1] - 360) * scale + r.x - right[1]) < 1e-4f);
            CHECK(l.y == 0 && r.y == 0);
        }
        CHECK(host::hud::native_margin_offset({200, 520, 340, 460}, 720, 480, 0.75f).x == 0);
        // A film on a wide screen leaves its sides bare; a fade and a panel don't count.
        float left = 0, right = 0;
        CHECK(host::hud::bare_sides({76, 644.9f, -74.5f, 555.5f}, 720, 480, 1.0f, &left, &right) && left == 76 && std::fabs(right - 644.9f) < 0.01f);
        CHECK(host::hud::bare_sides({76, 644.9f, -74.5f, 555.5f}, 720, 480, 0.75f, &left, &right) && left == 147 && std::fabs(right - 573.675f) < 0.01f);
        CHECK(!host::hud::bare_sides({0.5f, 720.5f, 0.5f, 480.5f}, 720, 480, 1.0f, &left, &right));
        CHECK(!host::hud::bare_sides({76, 644.9f, 40, 555.5f}, 720, 480, 1.0f, &left, &right) &&
              !host::hud::bare_sides({76, 300, -74.5f, 555.5f}, 720, 480, 1.0f, &left, &right));
        // A fade, and the two halves of the dark behind a mission's card.
        CHECK(host::hud::covers_frame({0.5f, 720.5f, -179.5f, 660.5f}, 720) && host::hud::covers_frame({0, 639, 0, 479}, 640));
        CHECK(host::hud::covers_frame({-0.1f, 731.2f, -10, 240}, 720) && host::hud::covers_frame({-0.1f, 731.2f, 240, 480}, 720));
        CHECK(host::hud::covers_frame({-11, 731, 130, 370}, 720));  // the bonus game's page, dimmed in three bands
        // Road Rage's front end's sky, short of the right side: past both, and no other piece.
        const auto sky = host::hud::short_sky({-1, 638, 2, 381}, 640, 480);
        CHECK(sky[0] > 1 && sky[1] + (-1 - sky[1]) * sky[0] <= 0 && sky[1] + (638 - sky[1]) * sky[0] >= 640);
        CHECK(host::hud::short_sky({-1, 639, 10, 47}, 640, 480)[0] == 0 && host::hud::short_sky({0, 640, 0, 480}, 640, 480)[0] == 0 &&
              host::hud::short_sky({-4, 458, 2, 382}, 640, 480)[0] == 0);
        CHECK(host::hud::row_low({0, 640, 1, 481}, 640, 480) == 1 && host::hud::row_low({0, 640, 0, 480}, 640, 480) == 0 &&
              host::hud::row_low({-1, 638, 2, 381}, 640, 480) == 0 && host::hud::row_low({0, 640, 40, 480}, 640, 480) == 0);
        // The E3 2001 demo's opening scene: its upper bar, not the lower one nor a page.
        CHECK(host::hud::upper_scene_bar_low({1, 641, 1, 90}, 640, 480) == 1 && host::hud::upper_scene_bar_low({1, 641, 391, 480}, 640, 480) == 0 &&
              host::hud::upper_scene_bar_low({0, 640, 1, 481}, 640, 480) == 0);
        // The options' lorry, at rest and sliding in; none at 4:3 or for another piece.
        CHECK(host::hud::lorry_copies({265, 680, 105, 480}, 640, 480, 1.0f) == 0 && host::hud::lorry_copies({265, 680, 105, 480}, 640, 480, 0.75f) == 1 &&
              host::hud::lorry_copies({265, 680, 105, 480}, 640, 480, 0.375f) == 4 && host::hud::lorry_copies({500, 915, 105, 480}, 640, 480, 0.75f) == 0 &&
              host::hud::lorry_copies({41, 616, 61, 370}, 640, 480, 0.75f) == 0);
        CHECK(host::hud::cloud_round({462, 601, 97, 124}, 640, 480) == 779 && host::hud::cloud_round({-339, -2, 61, 130}, 640, 480) == 977 &&
              host::hud::cloud_round({342, 594, 36, 119}, 640, 480) == 0 && host::hud::cloud_round({462, 601, 197, 224}, 640, 480) == 0);
        CHECK(host::hud::lorry_slide({265, 680, 105, 480}, 640, 480, 0.375f) == 0 && host::hud::lorry_slide({640, 1055, 105, 480}, 640, 480, 1.0f) == 0 &&
              std::fabs(640 + host::hud::lorry_slide({640, 1055, 105, 480}, 640, 480, 0.5f) - 960) < 0.01f &&
              std::fabs(645 + host::hud::lorry_slide({645, 656, 108, 355}, 640, 480, 0.5f) - 965) < 0.01f &&
              host::hud::lorry_slide({645, 700, 108, 355}, 640, 480, 0.5f) == 0);
        CHECK(!host::hud::covers_frame({95, 625, 0, 480}, 720) && !host::hud::covers_frame({0, 700, 130, 370}, 720));
        // A phone booth's page at 21:9: each end meets the squeezed middle and
        // reaches the picture's side; the middle and shorter pieces are left.
        const auto placed = [](float x, const std::array<float, 2>& by) { return by[1] + by[0] * (x - by[1]); };
        const auto end_l = host::hud::backdrop_end({-11, 90, -50, 480}, 720, 480, 0.761905f);
        const auto end_r = host::hud::backdrop_end({630, 731, -50, 480}, 720, 480, 0.761905f);
        CHECK(std::fabs(placed(90, end_l) - (360 - 270 * 0.761905f)) < 0.01f && placed(-11, end_l) < 0);
        CHECK(std::fabs(placed(630, end_r) - (360 + 270 * 0.761905f)) < 0.01f && placed(731, end_r) > 720);
        CHECK(host::hud::backdrop_end({90, 630, -50, 480}, 720, 480, 0.761905f)[0] == 0);
        CHECK(host::hud::backdrop_end({-11, 731, -50, 480}, 720, 480, 0.761905f)[0] == 0);
        CHECK(host::hud::backdrop_end({-11, 90, 80, 340}, 720, 480, 0.761905f)[0] == 0);
        CHECK(host::hud::cinematic_bar_extent({0, 731, -179, 71}, 720, 480));
        CHECK(host::hud::cinematic_bar_extent({0, 731, 411, 651}, 720, 480));
        CHECK(host::hud::cinematic_bar_extent({0, 731, -249, 1}, 720, 480));
        CHECK(!host::hud::cinematic_bar_extent({0, 720, 0, 480}, 720, 480));
        CHECK(!host::hud::cinematic_bar_extent({95, 625, 0, 75}, 720, 480));
    }

    // Signing out of Windows: a hidden window hears of it, asks for the
    // game's own quit and holds the system until the saves are written.
#if defined(_WIN32)
    {
        using namespace std::chrono;
        host::watch_session_end(milliseconds(20000));
        for (int k = 0; k < 500 && !host::session_window(); ++k) std::this_thread::sleep_for(milliseconds(10));
        const HWND window = static_cast<HWND>(host::session_window());
        CHECK(window && !IsWindowVisible(window));
        if (window) {
            CHECK(SendMessageW(window, WM_QUERYENDSESSION, 0, 0) == TRUE);
            SendMessageW(window, WM_ENDSESSION, FALSE, 0);  // cancelled
            SendMessageW(window, WM_CLOSE, 0, 0);
            CHECK(!host::quit_asked() && IsWindow(window));
            const auto start = steady_clock::now();
            std::atomic<long long> let_go{-1};
            std::thread system([&] {
                SendMessageW(window, WM_ENDSESSION, TRUE, 0);
                let_go = duration_cast<milliseconds>(steady_clock::now() - start).count();
            });
            std::this_thread::sleep_for(milliseconds(300));
            CHECK(let_go < 0 && host::quit_asked());
            host::quit_done();
            system.join();
            CHECK(let_go >= 290 && let_go < 10000);
            host::quit_done();  // (twice: nothing)
        }
    }
#else
    host::watch_session_end(std::chrono::milliseconds(1));
    host::quit_done();
    CHECK(!host::session_window() && !host::quit_asked());
#endif

    // Real-time input routes must not depend on the number of frames.
    {
        host::clock::use_virtual();
        std::string why;
        CHECK(host::set_input_script("ms:100:a/200", &why, 3));
        CHECK(host::with_script(3, {}).analog[0] == 0);
        host::frame_shown();
        host::clock::spend(std::chrono::milliseconds(100));
        CHECK(host::with_script(3, {}).analog[0] == 255);
        host::clock::spend(std::chrono::milliseconds(199));
        CHECK(host::with_script(3, {}).analog[0] == 255);
        host::clock::spend(std::chrono::milliseconds(1));
        CHECK(host::with_script(3, {}).analog[0] == 0);
        CHECK(host::set_input_script("ms:10:b", &why, 3));
        CHECK(host::with_script(3, {}).analog[1] == 0);  // epoch reset
        host::clock::spend(std::chrono::milliseconds(10));
        CHECK(host::with_script(3, {}).analog[1] == 255);
        CHECK(!host::set_input_script("ms:", &why, 3) && host::with_script(3, {}).analog[1] == 255);
        CHECK(!host::set_input_script("ms:invalid", &why, 3));
        CHECK(why.find("MS:BUTTONS") != std::string::npos);
        CHECK(!host::set_input_script("ms:18446744073709551615:a/1", &why, 3));
        CHECK(why.find("millisecond") != std::string::npos);
        host::clock::spend(std::chrono::milliseconds(99));
        CHECK(host::with_script(3, {}).analog[1] == 255);  // rejected routes preserve the old epoch
        host::clock::spend(std::chrono::milliseconds(1));
        CHECK(host::with_script(3, {}).analog[1] == 0);
        CHECK(host::set_input_script("", &why, 3));
        CHECK(!(host::scripted_ports() & 8));
    }

    // Positions while a multisample mode is on (multisample_scale.hpp): as
    // Scarface's Direct3D leaves its scale, and in the surface's own pixels.
    {
        using Scale = std::array<float, 2>;
        namespace ms = host::multisample;
        CHECK(ms::surface_scale(0.5f, 0.5f, ms::kHalved, 2) == Scale({1.0f, 1.0f}));  // its water
        CHECK(ms::surface_scale(0.5f, 1.0f, ms::kHalved, 1) == Scale({1.0f, 1.0f}));
        CHECK(ms::surface_scale(0.4f, 0.4f, ms::kHalved, 2) == Scale({0.8f, 0.8f}));  // the back buffer's own scale stays
        CHECK(ms::surface_scale(0.8f, 0.8f, 0, 0) == Scale({0.8f, 0.8f}));
        CHECK(ms::surface_scale(2.0f, 2.0f, 0, 2) == Scale({2.0f, 2.0f}));  // a surface with samples of its own isn't halved
    }

    // FSR 3's camera motion (scene_motion.hpp): a D3D perspective camera
    // moved and turned a little; a point of the world on this frame's screen
    // is carried to where it was on the last frame's, its lens found again,
    // and a turn by half the view is a cut.
    {
        namespace sm = host::scene_motion;
        const double fov = 1.0, zn = 0.5, zf = 500, qz = zf / (zf - zn), cot = 1 / std::tan(fov / 2), aspect = 4.0 / 3;
        auto camera = [&](double x, double yaw) {  // view (turned about y, moved along x) then projection: rows
            const double cy = std::cos(yaw), sy = std::sin(yaw);
            const sm::Mat view = {cy, 0, -sy, -cy * x, 0, 1, 0, 0, sy, 0, cy, -sy * x, 0, 0, 0, 1};
            const sm::Mat proj = {cot / aspect, 0, 0, 0, 0, cot, 0, 0, 0, 0, qz, -qz * zn, 0, 0, 1, 0};
            return sm::mul(proj, view);
        };
        const float scale[3] = {320, -240, 1}, offset[3] = {320, 240, 0};
        auto screen = [&](const sm::Mat& clip) {
            float f[16];
            for (int k = 0; k < 16; ++k) f[k] = float(clip[size_t(k)]);
            return sm::screen_matrix(f, scale, offset, 1.0f);
        };
        const sm::Mat before = camera(0, 0), now = camera(0.3, 0.05);
        const sm::Camera cam = sm::find_camera(screen(before), screen(now), now, 640, 480);
        CHECK(cam.found && !cam.cut);
        CHECK(std::abs(cam.fov_y - 1.0f) < 1e-3f && std::abs(cam.near_plane - 0.5f) < 1e-2f && std::abs(cam.far_plane - 500.0f) < 5.0f);
        const double world[4] = {1, 2, 10, 1};
        auto project = [&](const sm::Mat& m, double* x, double* y, double* z) {
            double pv[4] = {};
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < 4; ++k) pv[r] += m[size_t(r * 4 + k)] * world[k];
            *x = pv[0] / pv[3], *y = pv[1] / pv[3], *z = pv[2] / pv[3];
        };
        double x0, y0, z0, x1, y1, z1, rx = 0, ry = 0;
        project(screen(before), &x0, &y0, &z0);
        project(screen(now), &x1, &y1, &z1);
        CHECK(sm::carry(cam.reproject, x1, y1, z1, &rx, &ry));
        CHECK(std::abs(rx - x0) < 0.01 && std::abs(ry - y0) < 0.01 && std::abs(x1 - x0) > 5);
        CHECK(sm::find_camera(screen(before), screen(camera(0, 0.8)), before, 640, 480).cut);
    }

    // What a program's position depends on (scene_motion.hpp): the world's
    // row and the camera's, not a constant only a colour reads; all of them
    // through a0.
    {
        namespace vsh = gfx::vsh;
        vsh::Program p;
        vsh::Instruction world, colour, place;
        world.mac = vsh::Mac::Dp4, world.a.kind = vsh::Src::Input, world.b.kind = vsh::Src::Const, world.constant = 2;
        world.temp = 1, world.mac_temp_mask = 8;
        colour.mac = vsh::Mac::Mov, colour.a.kind = vsh::Src::Const, colour.constant = 40, colour.out_mask = 15, colour.out_address = vsh::kD0;
        place.mac = vsh::Mac::Dph, place.a.kind = vsh::Src::Temp, place.a.index = 1, place.b.kind = vsh::Src::Const, place.constant = 70;
        place.out_mask = 8, place.out_address = vsh::kPos, place.final = true;
        p.code = {world, colour, place};
        const auto used = host::scene_motion::position_constants(p);
        CHECK(used[0] == (uint64_t(1) << 2) && used[1] == (uint64_t(1) << 6) && used[2] == 0 && used[3] == 0);
        p.code[0].relative = true;
        CHECK(host::scene_motion::position_constants(p)[3] == ~0ull);
        // The HUD ends FSR 3's scene, flat or without a depth test; the stencil shadow's quad doesn't.
        using host::scene_motion::ends_scene;
        CHECK(ends_scene(true, true, false) && ends_scene(false, false, false) && ends_scene(true, false, false));
        CHECK(!ends_scene(false, true, false) && !ends_scene(false, false, true) && !ends_scene(true, false, true));
    }

    host::finish_file_work();  // nothing still being closed in the scratch folder
    std::error_code scratch_ec;
    std::filesystem::remove_all(scratch(), scratch_ec);
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("all host tests passed\n");
    return failures != 0;
}

