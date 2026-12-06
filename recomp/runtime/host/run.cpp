// qilin_run: loads the game's executable into guest memory and runs its
// lifted entry point until it returns or reaches something the runtime
// doesn't provide yet, which it names. Built with the generated code
// (-DQILIN_GEN_DIR=..., or qilin_add_program in CMakeLists.txt).
//
// The XBE's entry point is XAPI's start-up code, lifted like the rest: it
// creates the title's main thread through the kernel, and the kernel is the
// runtime's (kernel.cpp, sched.cpp, kernel_io.cpp). What the runtime does
// itself is what the console's kernel does before the entry point runs:
// guest RAM with the image in it, the sections not preloaded held back, the
// kernel's thunk table, the first thread with its stack and TLS block.
//
// Direct3D, DirectSound and the controller library are registered here when
// they arrive (they depend on the game's XDK build: docs/roadmap...md step 3).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "audio.hpp"
#include "audio_out.hpp"
#include "build.hpp"
#include "clock.hpp"
#include "command_line.hpp"
#include "dark_summit_build.hpp"
#include "game_file.hpp"
#include "host.hpp"
#include "xapi_startup.hpp"
#include "input.hpp"
#include "sched.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "window.hpp"
#include "xbe.hpp"

#if defined(QILIN_IOS)
// iPadOS and iOS: SDL's own main starts UIKit and calls this file's main
// (renamed SDL_main) on the main thread; the desktops' main is
// qilin_run_main, which it calls with the game's folder from Documents.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <exception>
#include "gfx.hpp"
#include "ios.hpp"
#include "path.hpp"
int qilin_run_main(int argc, char** argv);
#endif

using namespace qilin;

namespace {

#ifdef QILIN_DARK_SUMMIT_BRINGUP
constexpr const SupportedBuild& kRunnerBuild = kDarkSummit;
#elif defined(QILIN_CRASH_TAG_TEAM_RACING_BRINGUP)
constexpr const SupportedBuild& kRunnerBuild = kCrashTagTeamRacing;
#elif defined(QILIN_HIT_AND_RUN_BRINGUP)
constexpr const SupportedBuild& kRunnerBuild = kHitAndRun;
#elif defined(QILIN_SCARFACE_BRINGUP)
constexpr const SupportedBuild& kRunnerBuild = kScarface;
#else
constexpr const SupportedBuild& kRunnerBuild = kRoadRage;
#endif

std::filesystem::path runner_data_folder() {
    return platform::default_data_folder().parent_path() / native_path(kRunnerBuild.key);
}

void push(rt::Context& c, uint32_t v) {
    c.esp -= 4;
    rt::st32(rt::Mem{c.mem, c.mem_size}, c.esp, v, 0);
}

// The XBE's TLS directory (header +0x12C): StartAddressOfRawData,
// EndAddressOfRawData, AddressOfIndex, AddressOfCallBacks, SizeOfZeroFill.
// A thread's TLS block is a pointer to its data, then the data: the template
// and the zero fill, rounded up to 16 bytes.
uint32_t tls_size(const rt::Mem& m, uint32_t dir) {
    if (!dir) return 0;
    auto ld = [&](uint32_t a) { return rt::ld32(m, a, 0); };
    return ((ld(dir + 16) - ld(dir) + ld(dir + 4) + 15) & ~15u) + 4;
}

}  // namespace

// Its arguments are UTF-8 everywhere (command_line.hpp: on Windows, read
// from the UTF-16 command line), so a disc folder with any name opens.
#if defined(QILIN_IOS)
int qilin_run_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    const qilin::CommandLine command_line(argc, argv);
    argc = command_line.count();
    argv = command_line.values();
    const char* path = nullptr;
    const char* game_dir = nullptr;
    const char* data_dir = nullptr;
    bool any_build = false, mute = false, headless = false, fullscreen = false;
    host::D3dConfig d3d;
    std::string dump_audio;
    uint32_t audio_channels = 0;  // the device's own
    uint32_t ram_mb = host::kRetailRamMb;
    for (int k = 1; k < argc; ++k) {
        const std::string_view a = argv[k];
        if (a == "--ram-mb" && k + 1 < argc) {
            ram_mb = uint32_t(std::strtoul(argv[++k], nullptr, 10));
            if (ram_mb < host::kRetailRamMb || ram_mb > host::kMaxRamMb || ram_mb % 4) {
                std::fprintf(stderr, "qilin_run: --ram-mb takes a multiple of 4 from %u to %u\n", host::kRetailRamMb, host::kMaxRamMb);
                return 2;
            }
        } else if (a == "--game-dir" && k + 1 < argc) {
            game_dir = argv[++k];
        } else if (a == "--data-dir" && k + 1 < argc) {
            data_dir = argv[++k];
        } else if (a == "--dump-audio" && k + 1 < argc) {
            dump_audio = argv[++k];
        } else if (a == "--mute") {
            mute = true;
        } else if (a == "--audio-channels" && k + 1 < argc) {
            audio_channels = uint32_t(std::strtoul(argv[++k], nullptr, 10));
            if (audio_channels != 2 && audio_channels != 6) {
                std::fprintf(stderr, "qilin_run: --audio-channels takes 2 or 6\n");
                return 2;
            }
        } else if (a == "--press" && k + 1 < argc) {
            std::string why;
            if (!host::set_input_script(argv[++k], &why)) {
                std::fprintf(stderr, "qilin_run: --press: %s\n", why.c_str());
                return 2;
            }
        } else if (a == "--headless") {
            headless = true;
        } else if (a == "--virtual-time") {
            host::clock::use_virtual();
            mute = true;  // a sound device plays in real time
        } else if (a == "--fullscreen") {
            fullscreen = true;
        } else if (a == "--dump-frames" && k + 1 < argc) {
            d3d.dump_dir = argv[++k];
        } else if (a == "--dump-every" && k + 1 < argc) {
            d3d.dump_every = std::max<uint64_t>(1, std::strtoull(argv[++k], nullptr, 10));
        } else if (a == "--frames" && k + 1 < argc) {
            d3d.max_frames = std::strtoull(argv[++k], nullptr, 10);
        } else if (a == "--gpu" && k + 1 < argc) {
            d3d.gpu = int(std::strtol(argv[++k], nullptr, 10));
        } else if (a == "--any-build") {
            any_build = true;
        } else if (!path) {
            path = argv[k];
        } else {
            path = nullptr;
            break;
        }
    }
    if (!path) {
        std::fprintf(stderr,
                     "usage: qilin_run [--ram-mb N] [--game-dir DIR] [--data-dir DIR] [--dump-audio FILE.wav] [--mute] [--audio-channels 2|6]\n"
                     "                 [--headless] [--fullscreen] [--dump-frames DIR [--dump-every N]] [--frames N] [--press SCRIPT] [--virtual-time] [--gpu N] [--any-build] <game>\n"
                     "  <game>           an extracted disc's folder, or its default.xbe\n"
                     "  --ram-mb N       guest RAM in MB (%u by default, as the retail Xbox)\n"
                     "  --game-dir DIR   the extracted disc (default: default.xbe's directory)\n"
                     "  --data-dir DIR   the hard disk: saves and caches (default: %s)\n"
                     "  --dump-audio FILE.wav  write everything the mixer plays there\n"
                     "  --mute           no sound output (--dump-audio still writes)\n"
                     "  --audio-channels 2 or 6 (5.1); by default 5.1 where the sound device has six or more speakers\n"
                     "  --headless       no window and no sound device (frames are still drawn, for --dump-frames)\n"
                     "  --fullscreen     start full screen\n"
                     "  --dump-frames DIR  write each frame shown there as frame_NNNNN.png\n"
                     "  --dump-every N   with --dump-frames, only every Nth frame\n"
                     "  --frames N       stop after N frames\n"
                     "  --press SCRIPT   controller presses on port 1 by frame: FRAME:BUTTONS[/FRAMES],... (e.g. 2100:start/8,2400:lu/60)\n"
                     "  --virtual-time   time moves as the game runs, not by the host's clock: a run goes the same way\n"
                     "                   every time, however fast the host (for --press scripts; no sound device)\n"
                     "  --gpu N          the Vulkan device to draw with, by index (default: the best)\n"
                     "  --any-build      allow other XBEs in the Road Rage developer runner\n",
                     host::kRetailRamMb, qilin::utf8_path(runner_data_folder()).c_str());
        return 2;
    }
    // The executable, and that it is the one the lifted code was made from.
    if (is_disc_image(path)) {
        std::fprintf(stderr, "qilin_run: %s is a disc image: the runtime reads an extracted disc (qilin extract <image> --out <folder>)\n", path);
        return 2;
    }
    auto file = load_game_executable(path);
    if (!file) {
        std::fprintf(stderr, "qilin_run: %s\n", file.error().c_str());
        return 2;
    }
    const std::string sha256 = sha256_hex(*file);
    const bool matches = sha256 == kRunnerBuild.sha256;
    const bool supported = matches && kRunnerBuild.key == kRoadRage.key;
    if (!matches && (!any_build || kRunnerBuild.key != kRoadRage.key)) {
        std::fprintf(stderr, "qilin_run: expected %s (%s), found XBE SHA-256 %s\n",
                     std::string(kRunnerBuild.title).c_str(), std::string(kRunnerBuild.sha256).c_str(), sha256.c_str());
        return 4;
    }
    auto loaded = Xbe::parse(*file);
    if (!loaded) {
        std::fprintf(stderr, "qilin_run: %s: %s\n", path, loaded.error().c_str());
        return 2;
    }
    const Xbe& xbe = *loaded;
    host::set_memory_map(host::MemoryMap{ram_mb << 20});
    const host::MemoryMap& mm = host::memory_map();
    if (xbe.image_end() > mm.stack_bottom()) {
        std::fprintf(stderr, "qilin_run: the image ends at %08X, inside the stack\n", xbe.image_end());
        return 2;
    }

    // Guest RAM, with the image at its base address.
    // Mapped at 0 and at the kernel's two windows onto it; pages the guest
    // never touches cost nothing. The mapping lasts until the process exits.
    std::string ram_error;
    uint8_t* const ram_base = host::map_guest_ram(mm.ram_size, &ram_error);
    if (!ram_base) {
        std::fprintf(stderr, "qilin_run: can't set up %u MB of guest RAM: %s\n", ram_mb, ram_error.c_str());
        return 2;
    }
    struct {
        uint8_t* p;
        uint8_t* get() const { return p; }
    } ram{ram_base};
    std::memcpy(ram.get() + xbe.base, xbe.image().data(), xbe.image().size());
    rt::Context c{};
    c.mem = ram.get();
    c.mem_size = rt::kVirtualLimit;  // RAM, then the title's virtual memory
    const rt::Mem m{c.mem, c.mem_size};
    // Sections not marked preload stay unloaded until XeLoadSection, as the
    // kernel's loader leaves them: keep their file data and clear their memory.
    {
        std::vector<host::DemandSection> demand;
        const uint32_t headers = xbe.u32(xbe.base + 0x120);
        for (size_t i = 0; i < xbe.sections.size(); ++i) {
            const XbeSection& s = xbe.sections[i];
            host::DemandSection d{headers + 56 * uint32_t(i), s.va, s.vsize, {}};
            if (s.preload()) {
                // Loaded at boot: the kernel's loader counts it loaded once, and its first and last pages shared.
                host::preload_section(c, d.header);
            } else {
                d.bytes.assign(ram.get() + s.va, ram.get() + s.va + s.rsize);
                std::memset(ram.get() + s.va, 0, s.vsize);
            }
            demand.push_back(std::move(d));
        }
        host::set_demand_sections(std::move(demand));
    }

    // Kernel imports: a function's thunk slot keeps 0x80000000 | ordinal, which
    // rt::call_unlifted recognises; a variable's slot gets the address of a
    // zeroed 256-byte object in the kernel data area.
    uint32_t data_slot = mm.kernel_data();
    for (size_t i = 0; i < xbe.kernel_imports.size(); ++i) {
        const uint32_t ordinal = xbe.kernel_imports[i];
        const host::KernelExport* e = host::kernel_export(ordinal);
        const uint32_t slot = xbe.kthunk + 4 * uint32_t(i);
        if (e && e->data) {
            rt::st32(m, slot, data_slot, 0);
            host::init_kernel_data(c, ordinal, data_slot);
            data_slot += 256;
        } else {
            rt::st32(m, slot, host::kernel_addr(ordinal), 0);
        }
    }
    // Read-only data (.rdata with the thunks just filled, DOLBY): read-only
    // from now on. `qilin lift` folds the x87 constants it reads there
    // (lifter.cpp, read_only: preloaded, neither writable nor code), so a
    // write would leave the lifted code out of step with memory; the
    // console has no such protection, so if the game ever wrote there, the
    // run stops at the write, naming it, rather than going on wrong.
    for (const XbeSection& s : xbe.sections) {
        if (!s.preload() || s.writable() || s.code) continue;
        std::string why;
        if (!host::protect_guest_pages(s.va, s.vsize, &why)) {
            std::fprintf(stderr, "qilin_run: can't make %s read-only: %s\n", s.name.c_str(), why.c_str());
            return 2;
        }
    }

    // Code regions, for naming what the game calls.
    std::vector<host::Region> regions;
    if (supported)
        for (const auto& r : game::kTextRegions) regions.push_back({r.lo, r.hi, r.name});
    for (const auto& s : xbe.sections)
        if (s.code && (s.name != ".text" || !supported || game::kTextRegions.empty())) regions.push_back({s.va, s.va + s.vsize, s.name});
    host::set_regions(std::move(regions));

    // RAM between the image and the main stack, for contiguous memory.
    host::vm().init(c.mem, (xbe.image_end() + 0xFFFFu) & ~0xFFFFu, mm.stack_bottom() & ~0xFFFFu);
    // And the title's virtual memory, above it.
    host::virtual_memory().init(c.mem, mm.ram_size, rt::kVirtualLimit, true);

    host::register_kernel();
#ifdef QILIN_DARK_SUMMIT_BRINGUP
    headless = true;
    host::register_debug_output(dark_summit::kOutputDebugString);
    host::register_dark_summit_d3d(d3d);
    host::register_dark_summit_xinput();
    host::register_dark_summit_dsound(dump_audio);
#elif defined(QILIN_CRASH_TAG_TEAM_RACING_BRINGUP)
    headless = true;
    host::register_crash_tag_team_racing_natives();
#elif defined(QILIN_HIT_AND_RUN_BRINGUP)
    headless = true;
    host::register_hle(0x126B7A, "XAPI flat startup", host::xapi_flat_startup<0x35DAE0>);
    host::register_debug_output(0x20B17E);
    host::register_hit_and_run_xinput();
#elif defined(QILIN_SCARFACE_BRINGUP)
    headless = true;
    host::register_hle(0x235B8C, "XAPI flat startup", host::xapi_flat_startup<0x4C5ED8>);
    host::register_debug_output(0x309380);
#endif
    if (supported) {
        host::register_game_natives();
        // The settings (roadrage.ini in the data folder): written with the defaults the first time.
        const std::filesystem::path data_folder = data_dir ? qilin::native_path(data_dir) : platform::default_data_folder();
        static platform::Settings settings = platform::load_settings(data_folder);
        fullscreen = fullscreen || settings.fullscreen;
        if (!audio_channels) audio_channels = settings.channels;
        // The game's text language (game_hooks.cpp), and the console's.
        host::set_console_language(settings.language);
        // The picture's shape: 4:3, or wider with the game's cameras widened (aspect.cpp).
        const float aspect = host::game_aspect_ratio(platform::aspect_ratio(settings, headless ? 0.0f : platform::Window::main_screen_aspect()));
        host::set_game_aspect(m, aspect, false);
        d3d.settings = &settings;
        d3d.settings_folder = qilin::utf8_path(data_folder);
        // The window: where there's no display, the game still runs and draws.
        static std::unique_ptr<platform::Window> window;
        if (!headless) {
            std::string why;
            window = platform::Window::create(std::string(game::kTitle).c_str(), uint32_t(std::lround(480.0f * aspect)), 480, fullscreen, &why);
            if (!window) std::printf("qilin_run: no window (%s); running without one\n", why.c_str());
        }
        // Controllers, read through the window's events; without a window, none.
        static std::unique_ptr<platform::Input> input;
        if (window) {
            input = std::make_unique<platform::Input>();
            input->start();
            input->set_keys(settings.keys);
            input->set_rumble(settings.rumble);
        }
        d3d.window = window.get();
        d3d.input = input.get();
        host::register_xinput(input.get());
        // Outside the partitions, so the game's disk never sees it.
        d3d.pipeline_cache = qilin::utf8_path(data_folder / "vulkan_pipelines.cache");
        host::register_d3d(d3d);
        // Sound: the mixer's output to the playback device the settings name
        // (or the system's default), unless asked not to. A device that fails
        // to open, or goes away, is tried again each second while mixing.
        static std::unique_ptr<platform::AudioOut> sound;
        if (!headless && !mute) {
            sound = std::make_unique<platform::AudioOut>();
            sound->start(audio::kOutputRate, audio_channels, settings.sound_device);
        }
        host::set_audio_surround(sound && sound->channels() == 6);
        host::register_dsound(dump_audio, sound.get());
    }
    std::filesystem::path disc = game_dir ? qilin::native_path(game_dir)
                                 : std::filesystem::is_directory(qilin::native_path(path)) ? qilin::native_path(path)
                                                                                       : qilin::native_path(path).parent_path();
    if (disc.empty()) disc = ".";
    std::filesystem::path data = data_dir ? qilin::native_path(data_dir) : runner_data_folder();
    // A test run (selftest.txt, which the Direct3D side plays) gets a hard
    // disk of its own, empty each time: the player's saves aren't touched,
    // and the run starts the same way every time.
    if (std::error_code ec; std::filesystem::exists(data / "selftest.txt", ec)) {
        data /= "selftest-disk";
        std::filesystem::remove_all(data, ec);
        std::filesystem::create_directories(data, ec);
    }
    // With a window, the disc's files are read through once in the background (kernel_io.cpp, warm_disc);
    // a headless run (a test, virtual time) reads only what the game does.
    host::register_kernel_io({disc, data, !headless});
    std::printf("qilin_run: disc %s, hard disk %s\n", qilin::utf8_path(disc).c_str(), qilin::utf8_path(data).c_str());

    // The first thread: its information block (fs:[0] = end of the exception
    // chain) and the x87 control word the kernel starts a thread with. The
    // kernel puts the thread's TLS block at the top of its stack, below
    // StackBase, and starts the stack under it.
    const uint32_t tls = tls_size(m, xbe.tls_addr);
    host::init_main_thread(c, mm.kpcr(), mm.kthread(), mm.stack_top(), host::MemoryMap::kStackSize, tls);
    // Before init_main, which copies these registers as the starting state of
    // every thread created later and of DPCs: the kernel starts each thread
    // with this control word (all exceptions masked, 53-bit precision).
    c.fpcw = 0x027F;
    host::sched::init_main(c, mm.kthread(), host::call_guest);
    c.esp = (mm.stack_top() - tls) & ~15u;
    push(c, host::kReturnSentinel);
    host::set_current(&c);

    std::printf("qilin_run: %u MB of guest RAM, %zu replacements registered; calling the entry point at %08X\n", ram_mb, host::hle_count(),
                xbe.entry);
    std::fflush(stdout);
    rt::call(c, xbe.entry);
    if (c.ret_to != host::kReturnSentinel) rt::trap(xbe.entry, "the entry point returned somewhere else");
    std::printf("qilin_run: the entry point returned %u\n", c.eax);
    std::fflush(stdout);
    // On the console the kernel's start-up thread ends here and the threads
    // the entry point created (XAPI's: the title's main thread) carry on.
    // This thread is the host's first, which the window's events belong to
    // (macOS), so it stays: it gives the processor up for good, waking only
    // to do the host's housekeeping. QILIN_EXIT_AFTER_ENTRY=1 ends the
    // process instead (the test programs, which create no thread).
    if (const char* v = std::getenv("QILIN_EXIT_AFTER_ENTRY"); v && *v && *v != '0') { host::shutdown_player(); std::_Exit(0); }
    for (;;) {
        host::sched::sleep_until(host::clock::now() + std::chrono::milliseconds(10));
        host::idle(c);
    }
}

#if defined(QILIN_IOS)
namespace {

// The game's data: on iPadOS there's no command line, so it's the one
// extracted disc folder (holding default.xbe) in the app's Documents, where
// the Mac app's "Play on iPad" copies it (Documents/<the folder's name>) and
// the Files app shows it (On My iPad, Road Rage). None, or more than
// one: a message saying what to do, and "Check again". Empty in the self test.
std::string disc_folder_in_documents() {
    for (;;) {
        const std::vector<std::filesystem::path> found = platform::ios::disc_folders();
        if (found.size() == 1) return qilin::utf8_path(found[0]);
        std::string text;
        if (found.empty()) {
            text = "No game data here yet. Road Rage is built from your own disc: put the folder you extracted it into "
                   "(the one holding default.xbe, the .rcf files and the art, movies and sound folders) in this app's folder. "
                   "The Mac app's \"Play on iPad\" copies it there; or use the Files app (On My iPad, Road Rage). Then press Check again.";
        } else {
            text = "There's more than one game folder in this app's folder:";
            for (const auto& f : found) text += " " + qilin::utf8_path(f.filename()) + ",";
            text.back() = '.';
            text += " Leave only one there (the Files app: On My iPad, Road Rage), then press Check again.";
        }
        if (platform::ios::self_test()) {
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: no game data: %s\n", text.c_str());
            return {};
        }
        if (!platform::ios::ask(found.empty() ? "No game data" : "More than one game folder", text.c_str(), "Check again", "Quit"))
            std::_Exit(0);
    }
}

// The self test's look at the guest's address space, which the game makes
// first thing: 4 GB reserved, RAM at 0 and at the kernel's two windows (the
// Mach memory entry guest_ram.cpp maps on iOS), a byte written through each
// seen through the others, in RAM's first and last pages; and a page of the
// virtual memory above RAM committed, written and freed. Through a volatile
// pointer: the compiler knows nothing of two addresses being one page, and
// with a plain one it answered the comparisons itself, from the last value
// it had stored at each address (the first three runs of this test in CI
// failed that way, whatever the mapping).
bool self_test_memory() {
    std::string why;
    const uint32_t ram = host::kRetailRamMb << 20;
    volatile uint8_t* const base = host::map_guest_ram(ram, &why);
    if (!base) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: %s\n", why.c_str());
        return false;
    }
    const uint64_t views[3] = {0, rt::kRamCachedAlias, rt::kRamWriteCombinedAlias};
    uint8_t value = 0x5A;
    for (const uint32_t at : {uint32_t(0x1234), ram - 0x1234})
        for (const uint64_t written : views) {
            base[written + at] = ++value;
            for (const uint64_t read : views)
                if (base[read + at] != value) {
                    std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: a write at %08llX isn't seen at %08llX\n",
                                 static_cast<unsigned long long>(written + at), static_cast<unsigned long long>(read + at));
                    return false;
                }
        }
    const uint32_t above = ram + 0x100000;
    host::commit_guest_pages(above, 0x1000);
    base[above] = value;
    if (base[above] != value) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: a committed page of the virtual memory doesn't keep a write\n");
        return false;
    }
    host::free_guest_pages(above, 0x10000);
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: 4 GB reserved, %u MB of RAM at 3 addresses\n", host::kRetailRamMb);
    return true;
}

// The self test's second half (CI, in the Simulator): the window, MoltenVK's
// device and a few frames presented, as the game's renderer makes them.
int self_test_display() {
    std::string why;
    std::unique_ptr<platform::Window> window = platform::Window::create(std::string(game::kTitle), 640, 480, true, &why);
    if (!window) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: no window: %s\n", why.c_str());
        return 1;
    }
    platform::Window* w = window.get();
    gfx::Config gc;
    gc.surface.instance_extensions = w->vulkan_instance_extensions();
    gc.surface.loader = w->vulkan_loader();
    gc.surface.create = [w](void* instance, std::string* error) { return w->create_surface(instance, error); };
    gc.surface.size = [w](uint32_t* pw, uint32_t* ph) { w->pixel_size(pw, ph); };
    std::unique_ptr<gfx::Renderer> renderer = gfx::Renderer::create(gc, &why);
    if (!renderer) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: no renderer: %s\n", why.c_str());
        return 1;
    }
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: drawing with %s\n", renderer->device_name().c_str());
    static const float grey[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    for (int frame = 0; frame < 60; ++frame) {
        w->pump();
        if (w->quit_requested()) {
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: the window was closed at frame %d\n", frame);
            break;
        }
        if (frame < 3 || frame % 20 == 0) std::fprintf(stderr, "QILIN_IOS_SELFTEST: frame %d\n", frame);
        renderer->clear(nullptr, 0, gfx::kClearColor | gfx::kClearDepth, grey, 1.0f, 0);
        renderer->present();
    }
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: passed\n");
    std::fflush(nullptr);
    std::_Exit(0);  // what a quit does: no teardown
}

std::string g_program, g_folder;
char* g_args[3];

}  // namespace

int main(int argc, char** argv) {
    platform::ios::start();
    std::printf("qilin_run: %s for iPadOS; data folder %s\n", std::string(game::kTitle).c_str(),
                qilin::utf8_path(platform::default_data_folder()).c_str());
    g_folder = disc_folder_in_documents();
    if (platform::ios::self_test()) {
        // On a stack of the game's size, switched to as the game's start-up is (below).
        platform::ios::log_endings();
        platform::ios::run_on_big_stack([](void*) { return self_test_memory() ? self_test_display() : 1; }, nullptr, size_t(16) << 20);
        // (A pass ends the program itself. Returning would leave UIKit's app running.)
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: ended by a failed check\n");
        std::fflush(nullptr);
        std::_Exit(1);
    }
    g_program = argc > 0 && argv[0] ? argv[0] : "qilin_run";
    g_args[0] = g_program.data(), g_args[1] = g_folder.data(), g_args[2] = nullptr;
    // On a stack as large as Windows gives the desktop game's main thread
    // (iOS gives the main thread 1 MB): the start-up runs lifted code here,
    // and the thread stays to pump SDL's events (UIKit's run loop).
    const int code = platform::ios::run_on_big_stack([](void*) {
        try {
            return qilin_run_main(2, g_args);
        } catch (const std::exception& e) {  // nothing may be thrown past the stack's switch
            std::fprintf(stderr, "qilin_run: %s\n", e.what());
        } catch (...) {
            std::fprintf(stderr, "qilin_run: an exception nobody caught\n");
        }
        return 70;
    }, nullptr, size_t(16) << 20);
    std::fflush(nullptr);
    if (code != 0) {
        const std::string text = "The game couldn't start (code " + std::to_string(code) + "): the log says why.";
        platform::ios::show_fatal(text.c_str());
    }
    std::_Exit(code);
}
#endif
