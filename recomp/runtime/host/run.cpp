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
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "qilin/host/thread_priority.hpp"
#include "start_began.hpp"
#include "audio.hpp"
#include "audio_out.hpp"
#include "build.hpp"
#include "clock.hpp"
#include "command_line.hpp"
#include "file_store.hpp"
#include <SDL3/SDL_messagebox.h>
#include "game_file.hpp"
#include "gfx.hpp"
#include "host.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "xapi_startup.hpp"
#include "input.hpp"
#include "moved_saves.hpp"
#include "sched.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "short_memory.hpp"
#include "save_box.hpp"
#include "start_up.hpp"
#include "window.hpp"
#include "xbe.hpp"
#include "log.hpp"
#include "menu_language.hpp"

#if defined(__ANDROID__)
#include <SDL3/SDL_main.h>
#endif

#if defined(QILIN_IOS)
// iPadOS and iOS: SDL's own main starts UIKit and calls this file's main
// (renamed SDL_main) on the main thread; the desktops' main is
// qilin_run_main, which it calls with the game's folder from Documents.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <exception>
#include "ios.hpp"
#include "path.hpp"
int qilin_run_main(int argc, char** argv);
#endif

using namespace qilin;

#ifndef QILIN_RUNNER_KEY
#define QILIN_RUNNER_KEY "roadrage"
#endif

#if defined(__ANDROID__)
// Which game a libmain.so was linked for, readable from the file itself: the
// app builds one per game, and tools/player-kit/check-android-libs.py looks.
extern "C" {
extern const char qilin_runner_game[];
[[gnu::used, gnu::visibility("default")]] const char qilin_runner_game[] = QILIN_RUNNER_KEY;
}
#endif

namespace {

constexpr const SupportedBuild* selected_build() {
    for (const auto* build : kGameBuilds)
        if (build->key == QILIN_RUNNER_KEY) return build;
    return nullptr;
}
static_assert(selected_build(), "QILIN_RUNNER_KEY must name a registered game build");
constexpr const SupportedBuild& kRunnerBuild = *selected_build();

struct RunnerProfile {
    const SupportedBuild& build;
    void (*natives)();
    void (*graphics)(const host::D3dConfig&);
    void (*input)(platform::Input*);
    void (*sound)(const std::string&, platform::AudioOut*);
    uint32_t startup = 0;
    host::HleFn startup_handler = nullptr;
    uint32_t debug_output = 0;
    uint32_t verify_media = 0;
    uint32_t ram_mb = host::kRetailRamMb;
};

constexpr RunnerProfile kRunnerProfiles[] = {
    {kRoadRageE3, host::register_road_rage_e3_natives, host::register_road_rage_e3_d3d,
     host::register_road_rage_e3_xinput, host::register_road_rage_e3_dsound,
     // The development kit's memory, which its program doesn't decline (the
     // limit's bit isn't in its flags): 64 MB is full as a race loads.
     0, nullptr, 0, 0, 128},
    {kDarkSummit, host::register_dark_summit_natives, host::register_dark_summit_d3d,
     host::register_dark_summit_xinput, host::register_dark_summit_dsound},
    {kCrashTagTeamRacing, host::register_crash_tag_team_racing_natives, host::register_crash_tag_team_racing_d3d,
     host::register_crash_tag_team_racing_xinput, host::register_crash_dsound},
    {kHitAndRun, host::register_hit_and_run_bink, host::register_hit_and_run_d3d,
     host::register_hit_and_run_xinput, host::register_hit_and_run_dsound,
     hit_and_run::kXapiStartup, host::xapi_flat_startup<hit_and_run::kXapiStartupState>, hit_and_run::kOutputDebugString,
     hit_and_run::kXapiVerifyMedia},
    {kHitAndRunUsa, host::register_hit_and_run_usa_bink, host::register_hit_and_run_usa_d3d,
     host::register_hit_and_run_usa_xinput, host::register_hit_and_run_usa_dsound,
     hit_and_run_usa::kXapiStartup, host::xapi_flat_startup<hit_and_run_usa::kXapiStartupState>, hit_and_run_usa::kOutputDebugString,
     hit_and_run_usa::kXapiVerifyMedia},
    {kScarface, host::register_scarface_bink, host::register_scarface_d3d,
     host::register_scarface_xinput, host::register_scarface_dsound,
     0x235B8C, host::xapi_flat_startup<0x4C5ED8>, 0x309380},
};

constexpr const RunnerProfile* runner_profile() {
    for (const auto& profile : kRunnerProfiles)
        if (profile.build.key == kRunnerBuild.key) return &profile;
    return nullptr;
}
// What the window, its messages and the log's first line call the game: the E3 demo not by the release's name alone.
constexpr std::string_view kRunnerName = kRunnerBuild.key == kRoadRageE3.key ? kRunnerBuild.title : kRunnerBuild.game;
constexpr uint32_t kRunnerRamMb = runner_profile() ? runner_profile()->ram_mb : host::kRetailRamMb;
// The retail games have the retail console's memory: only the demo of an
// alpha development kit has more.
static_assert(std::ranges::all_of(kRunnerProfiles, [](const RunnerProfile& p) {
    return p.ram_mb == (p.build.key == kRoadRageE3.key ? 128u : host::kRetailRamMb);
}));

struct ShaderWarmup {
    const SupportedBuild& build;
    uint64_t frames;
    std::string_view input;
    bool virtual_time;
    int64_t stride = 1;     // clock::use_virtual's
    std::string_view tapped = {};  // buttons tapped every 90 frames from frame 500 on, instead of `input`
};

// Each route is tied to the exact executable checked before running it.
// Change the revision when the routes change so existing installs can warm them once.
constexpr std::string_view kShaderWarmupRevision = "2";
constexpr ShaderWarmup kShaderWarmups[] = {
    {kRoadRage, 4200, "300:start,600:start,900:start,1200:start,1500:start,1800:start,2100:start,"
                     "2400:a,2700:a,3000:a,3300:a,3400:a/700", true},
    // Into a race, to the first passenger.
    {kRoadRageE3, 5100, "640:start,780:a,960:a,1200:a,1400:a,1600:a,1800:start,2000:a,2200:start,2400:a,2600:start,"
                   "2700:a,2800:start,3300:a/80,3384:b/42,3470:a/80,3500:a+lr/18,3554:b/42,3640:a/80,3724:b/42,"
                   "3810:a/80,3840:a+ll/18,3894:b/42,3980:a/80,4064:b/42,4150:a/80,4180:a+lr/18,4234:b/42,4320:a/70,"
                   "4402:a/80,4486:b/42,4536:a/52,4590:b/28,4960:a/120", true},
    {kDarkSummit, 900, "45:a+start,85:a+start,125:a+start,170:a+start,225:a+start,270:a+start,315:a+start,"
                       "360:a+start,405:a+start,460:a/20,510:a/20,560:a/20,610:a/20,650:start/30,710:start/15,"
                       "760:a/20,810:a/20", false},
    {kCrashTagTeamRacing, 400, "", false},
    // Until its time is up: past the opening movies, the front end and the first
    // level's loading into Springfield (just within the 14 seconds on an Apple M1). By
    // the plain virtual clock the movies' waits took all of it: it ended in
    // the third movie, and the first play still made every scene's pipelines
    // as they were drawn (0.3 seconds at the front end, and again in the level).
    {kHitAndRun, 200000, "", true, 8, "start+a"},
    {kHitAndRunUsa, 200000, "", true, 8, "start+a"},
    {kScarface, 525, "80:a/15,150:a/15,225:a/15,300:a+start/15,415:a/15,520:a/15", false},
};

constexpr ShaderWarmup shader_warmup(std::string_view sha256) {
    for (const auto& route : kShaderWarmups)
        if (route.build.sha256 == sha256) return route;
    return {kRunnerBuild, 120, "", false};
}

// The data folder: QILIN_SAVE_DIR as it is (the launcher passes the game's
// own folder there, its name already added; a player's D:\Saves\RR was
// made D:\Saves\roadrage, the launcher's crash report and the game then
// looking in different folders), else qilin/<the build's key>. On phones and
// tablets the two releases of Hit & Run use the PAL one's together, as their
// app looks for them there; elsewhere each has its own, where the launcher's
// saves backup looks (folder_with_saves brings those kept in the PAL one's).
std::filesystem::path runner_data_folder() {
    const char* save_dir = std::getenv("QILIN_SAVE_DIR");
    if (save_dir && *save_dir) return platform::default_data_folder();
#if defined(__ANDROID__) || defined(QILIN_IOS)
    constexpr std::string_view folder = is_hit_and_run(kRunnerBuild) ? kHitAndRun.key : kRunnerBuild.key;
#else
    constexpr std::string_view folder = kRunnerBuild.key;
#endif
    return platform::default_data_folder().parent_path() / native_path(folder);
}

// For a crash's report (host::g_lifted_function_at): the lifted function
// starting nearest at or before a host code address. Past 256 KB it's some
// other code, linked after the game's.
uint32_t lifted_function_at(uintptr_t pc, uintptr_t* offset) {
    uintptr_t best = 0;
    uint32_t function = 0;
    for (size_t k = 0; k < gen::kFunctionCount; ++k)
        if (const auto at = reinterpret_cast<uintptr_t>(gen::kFunctions[k].fn); at <= pc && at > best) best = at, function = gen::kFunctions[k].addr;
    *offset = pc - best;
    return best && pc - best < 0x40000 ? function : 0;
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

// Said in the log, and in a box where there's a screen: the player started
// the game from an icon and sees no log.
// (The log has it in English, the box in the player's language: main has chosen it.)
void tell_player(const std::string& text, bool headless) {
    qilin::log_error("qilin_run: %s\n", text.c_str());
    if (!headless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, std::string(kRunnerName).c_str(), qilin::text::say(text).c_str(), nullptr);
}

// The data folder this run uses, with the saves in it: Hit & Run's USA release
// kept them in the PAL one's until it had its own (platform/moved_saves.hpp).
// Where they can't be brought over the game goes on with them there, so that
// none is ever missing.
std::filesystem::path folder_with_saves(const std::filesystem::path& own) {
#if !defined(__ANDROID__) && !defined(QILIN_IOS)
    if constexpr (kRunnerBuild.key == kHitAndRunUsa.key) {
        const char* save_dir = std::getenv("QILIN_SAVE_DIR");
        if ((save_dir && *save_dir) || platform::saves_brought(own)) return own;
        const std::filesystem::path shared = own.parent_path() / native_path(kHitAndRun.key);
        std::error_code ec;
        std::string said;
        if (std::filesystem::status(shared / "partition1", ec).type() == std::filesystem::file_type::not_found) {
            platform::bring_saves(shared, own, &said);  // (noted: the PAL game's own, made later, aren't this one's)
            return own;
        }
        // (Never copied while a game writes them: claim_data_folder says so then.)
        if (!platform::lock_folder(shared, "qilin_run.lock", 3000)) return shared;
        const bool brought = platform::bring_saves(shared, own, &said);
        platform::unlock_folder();
        qilin::log_out("qilin_run: %s\n", said.c_str());
        if (!brought) return shared;
    }
#endif
    return own;
}

// The data folder for this run alone, every game's. One copy of a game at a
// time (a second double-click, a shortcut while the launcher's copy runs):
// two would write over each other's saves and settings. False while another
// copy holds it.
bool claim_data_folder(const std::filesystem::path& folder, bool headless) {
    std::error_code ec;
    const std::filesystem::path whole = std::filesystem::absolute(folder, ec);
    const std::string shown = utf8_path(ec ? folder : whole);
    std::string note;
    if (!platform::lock_folder(folder, "qilin_run.lock", 3000, &note)) {
        tell_player(std::string(kRunnerName) + " is already running with the data folder " + shown +
                        ". Close it first: two copies would write over each other's saves and settings.",
                    headless);
        return false;
    }
    if (!note.empty()) qilin::log_out("qilin_run: %s\n", note.c_str());
    // A folder nothing can be written to (under Program Files, on a
    // write-protected drive, a full disk) showed only as the game's own
    // save error, after a race or a mission: said before it's played.
    const std::filesystem::path probe = folder / ".write-test";
    if (!platform::atomic_write(probe, "qilin")) {
        const auto space = std::filesystem::space(folder, ec);
        const bool full = !ec && space.available < 64 * 1024;
        tell_player("Nothing can be saved: the data folder " + shown +
                        (full ? " is on a disk with no free space. Free some, or progress in this session is lost."
                              : " can't be written to. Check its permissions, or choose another folder; "
                                "until then, progress is lost when the game closes."),
                    headless);
        return true;
    }
    std::filesystem::remove(probe, ec);
    // What a crash or a power cut in the middle of a write left (the
    // settings, the pipeline cache): the folder is this run's alone now.
    if (const size_t stale = note.empty() ? platform::remove_stale_temporaries(folder) : 0)
        qilin::log_out("qilin_run: removed %zu unfinished temporary file%s left in the data folder by an earlier run\n", stale,
                    stale == 1 ? "" : "s");
    return true;
}

}  // namespace

// Its arguments are UTF-8 everywhere (command_line.hpp: on Windows, read
// from the UTF-16 command line), so a disc folder with any name opens.
#if defined(QILIN_IOS)
int qilin_run_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
    qilin::start_began();
#endif
    host::announce_build(std::string(kRunnerName).c_str());  // the log's first line (iPadOS: made already)
#if !defined(QILIN_IOS)
    host::report_crashes();  // (the iPad has its own: platform/ios.cpp)
#endif
    host::g_lifted_function_at = lifted_function_at;
    host::watch_memory();
    const qilin::CommandLine command_line(argc, argv);
    argc = command_line.count();
    argv = command_line.values();
    host::raise_through_desktop();  // (Linux: where the player has no right to one)
    host::sched::run_above_background();
    const char* path = nullptr;
    const char* game_dir = nullptr;
    const char* data_dir = nullptr;
    const char* shader_disk = nullptr;
    host::save_box::Command saves_command;
    bool any_build = false, mute = false, headless = false, fullscreen = false;
    host::D3dConfig d3d;
    std::string dump_audio;
    uint32_t audio_channels = 0;  // the device's own
    uint32_t ram_mb = kRunnerRamMb;
    bool options = true;
    std::vector<std::string_view> given;  // the options seen, each allowed once
    std::array<bool, 4> pressed{};        // the ports a --press script was given for
    const auto number = [](const char* text, auto& value) {
        const std::string_view input(text);
        const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), value);
        return !input.empty() && error == std::errc{} && end == input.data() + input.size();
    };
    for (int k = 1; k < argc; ++k) {
        const std::string_view a = argv[k];
        if (options && a == "--") { options = false; continue; }
        if (!options) {
            if (path || a.empty()) { qilin::log_error("qilin_run: expected one game path\n"); return 2; }
            path = argv[k];
            continue;
        }
        constexpr std::array valued = {"--ram-mb", "--game-dir", "--data-dir", "--prepare-shaders", "--dump-audio", "--audio-channels",
                                      "--press", "--press-port", "--dump-frames", "--dump-every", "--frames", "--gpu",
                                      "--export-saves", "--import-saves", "--restore-saves"};
        constexpr std::array switches = {"--mute", "--headless", "--virtual-time", "--fullscreen", "--any-build", "--list-saves"};
        if (a.starts_with('-') && !std::ranges::contains(valued, a) && !std::ranges::contains(switches, a)) {
            qilin::log_error("qilin_run: unknown option %s\n", argv[k]); return 2;
        }
        // (--press "" too: an empty variable in a script ran with no presses, unsaid.)
        if (std::ranges::contains(valued, a) &&
            (k + 1 >= argc || std::string_view(argv[k + 1]).starts_with("--") || std::string_view(argv[k + 1]).empty())) {
            qilin::log_error("qilin_run: missing value for %s\n", argv[k]); return 2;
        }
        // An option given twice: the second replaced the first, unsaid
        // (--frames twice, --data-dir twice).
        if (a.starts_with("--") && a != "--press" && a != "--press-port") {
            if (std::ranges::contains(given, a)) {
                qilin::log_error("qilin_run: %s given twice\n", argv[k]);
                return 2;
            }
            given.push_back(a);
        }
        if (a.empty()) { qilin::log_error("qilin_run: empty game path\n"); return 2; }
        if (a == "--ram-mb" && k + 1 < argc) {
            if (!number(argv[++k], ram_mb) || ram_mb < host::kRetailRamMb || ram_mb > host::kMaxRamMb || ram_mb % 4) {
                qilin::log_error("qilin_run: --ram-mb takes a multiple of 4 from %u to %u\n", host::kRetailRamMb, host::kMaxRamMb);
                return 2;
            }
        } else if (a == "--game-dir" && k + 1 < argc) {
            game_dir = argv[++k];
        } else if (a == "--data-dir" && k + 1 < argc) {
            data_dir = argv[++k];
        } else if (a == "--prepare-shaders" && k + 1 < argc) {
            shader_disk = argv[++k];
        } else if (a == "--dump-audio" && k + 1 < argc) {
            dump_audio = argv[++k];
        } else if (a == "--mute") {
            mute = true;
        } else if (a == "--audio-channels" && k + 1 < argc) {
            if (!number(argv[++k], audio_channels) || (audio_channels != 2 && audio_channels != 6)) {
                qilin::log_error("qilin_run: --audio-channels takes 2 or 6\n");
                return 2;
            }
        } else if (a == "--press" || a == "--press-port") {
            uint32_t port = 0;
            if (a == "--press-port") {
                const std::string_view value = k + 1 < argc ? std::string_view(argv[++k]) : std::string_view();
                if (value.size() != 1 || value.front() < '1' || value.front() > '4') {
                    qilin::log_error("qilin_run: --press-port takes a controller port from 1 to 4\n");
                    return 2;
                }
                port = uint32_t(value.front() - '1');
            }
            if (k + 1 >= argc || !*argv[k + 1]) {
                qilin::log_error("qilin_run: controller presses require a script\n");
                return 2;
            }
            if (std::exchange(pressed[port], true)) {
                // The second replaced the first, unsaid.
                qilin::log_error("qilin_run: two scripts for controller port %u: give one\n", port + 1);
                return 2;
            }
            std::string why;
            if (!host::set_input_script(argv[++k], &why, port)) {
                qilin::log_error("qilin_run: controller script on port %u: %s\n", port + 1, why.c_str());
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
            if (!number(argv[++k], d3d.dump_every) || !d3d.dump_every) {
                qilin::log_error("qilin_run: --dump-every requires a positive integer\n"); return 2;
            }
        } else if (a == "--frames" && k + 1 < argc) {
            if (!number(argv[++k], d3d.max_frames) || !d3d.max_frames) {  // (0 meant never stopping)
                qilin::log_error("qilin_run: --frames requires a positive integer\n"); return 2;
            }
        } else if (a == "--gpu" && k + 1 < argc) {
            if (!number(argv[++k], d3d.gpu) || d3d.gpu < 0) {
                qilin::log_error("qilin_run: --gpu requires a nonnegative device index\n"); return 2;
            }
        } else if (a == "--any-build") {
            any_build = true;
        } else if (a == "--list-saves" || a == "--export-saves" || a == "--import-saves" || a == "--restore-saves") {
            using What = host::save_box::Command::What;
            if (saves_command.what != What::None) { qilin::log_error("qilin_run: one of the saves' options at a time\n"); return 2; }
            saves_command.what = a == "--list-saves" ? What::List : a == "--export-saves" ? What::Export : a == "--import-saves" ? What::Import : What::Restore;
            if (saves_command.what != What::List) saves_command.value = argv[++k];
        } else if (!path) {
            path = argv[k];
        } else {
            // Said, not only the usage: most often a path with a space in it, unquoted.
            qilin::log_error("qilin_run: one game path only: \"%s\" and \"%s\" (a path with spaces needs quotes)\n", path, argv[k]);
            path = nullptr;
            break;
        }
    }
    if (d3d.dump_every > 1 && d3d.dump_dir.empty()) {
        qilin::log_error("qilin_run: --dump-every goes with --dump-frames DIR\n");
        return 2;
    }
    host::save_box::set_title(kRunnerBuild.title_id, kRunnerBuild.key == std::string_view("roadrage") ? "road-rage" : std::string_view(kRunnerBuild.key));
    if (saves_command.what != host::save_box::Command::What::None)
        return host::save_box::run(saves_command, qilin::long_folder(data_dir ? native_path(data_dir) : folder_with_saves(runner_data_folder())));
    if (!path) {
        qilin::log_error("usage: qilin_run [--ram-mb N] [--game-dir DIR] [--data-dir DIR] [--dump-audio FILE.wav] [--mute] [--audio-channels 2|6]\n"
                     "                 [--headless] [--fullscreen] [--dump-frames DIR [--dump-every N]] [--frames N] [--press SCRIPT]\n"
                     "                 [--press-port N SCRIPT] [--prepare-shaders DIR] [--virtual-time] [--gpu N] [--any-build] [--] <game>\n"
                     "       qilin_run --list-saves | --export-saves FILE | --import-saves FILE | --restore-saves N  [--data-dir DIR]\n"
                     "  <game>           an extracted disc's folder, or its default.xbe\n"
                     "  --ram-mb N       guest RAM in MB (%u by default, as the console the game was made for)\n"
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
                     "  --prepare-shaders DIR  warm the game's startup shaders headlessly using an empty temporary hard disk\n"
                     "  --press SCRIPT   controller presses on port 1 by frame: FRAME:BUTTONS[/FRAMES],... (e.g. 2100:start/8,2400:lu/60)\n"
                     "  --press-port N SCRIPT  use the same format for controller port N (1 through 4)\n"
                     "  --virtual-time   time moves as the game runs, not by the host's clock: a run goes the same way\n"
                     "                   every time, however fast the host (for --press scripts; no sound device)\n"
                     "  --gpu N          the Vulkan device to draw with, by index (default: the best)\n"
                     "  --any-build      allow other XBEs in the Road Rage developer runner\n"
                     "  --list-saves     the saves, and the backups made of them\n"
                     "  --export-saves FILE.zip  all of them in one file, to keep or to take to another computer\n"
                     "  --import-saves FILE.zip  put in place the saves of such a file, or of a folder; the ones there are backed up first\n"
                     "  --restore-saves N  the same from backup N of --list-saves\n",
                     kRunnerRamMb, qilin::utf8_path(runner_data_folder()).c_str());
        return 2;
    }
    // The executable, and that it is the one the lifted code was made from.
    if (is_disc_image(path)) {
        qilin::log_error("qilin_run: %s is a disc image: the runtime reads an extracted disc (qilin extract <image> --out <folder>)\n", path);
        return 2;
    }
    auto file = load_game_executable(path);
    qilin::start_step("the game's program read");
    if (!file) {
        qilin::log_error("qilin_run: %s\n", file.error().c_str());
        return 2;
    }
    const std::string sha256 = sha256_hex(*file);
    // Road Rage's lift records the SHA-256 of what it lifted (gen/build.cpp):
    // the pinned USA build, or a release lifted unchecked (build.hpp's
    // kBuilds, named in kBuildName); that one runs too. The other games'
    // lifts name no release: their pinned SHA-256 alone.
    const bool road_rage_lift = kRunnerBuild.key == kRoadRage.key && gen::kBuildName[0];
    const bool lifted_release = road_rage_lift && sha256 == gen::kBuildSha256;
    const std::string lifted_name =
        road_rage_lift ? std::string(kRoadRage.game) + " (" + gen::kBuildName + ")" : std::string(kRunnerBuild.title);
    const bool matches = kRunnerBuild.matches_hash(sha256) || lifted_release;
    const bool supported = matches && kRunnerBuild.key == kRoadRage.key;
    if (!matches && (shader_disk || !any_build || kRunnerBuild.key != kRoadRage.key)) {
        qilin::log_error("qilin_run: this is not the build the game was made from, %s: its SHA-256 is %s, not %s.\n"
                     "  Give that release's extracted disc folder%s.\n",
                     lifted_name.c_str(), sha256.c_str(), road_rage_lift ? gen::kBuildSha256 : std::string(kRunnerBuild.sha256).c_str(),
                     !shader_disk && kRunnerBuild.key == kRoadRage.key ? ", or --any-build to try this one all the same" : "");
        return 4;
    }
    // A --game-dir that isn't a folder would only show when the game first
    // opens a file from it, as that file missing (the game's disc-error
    // screen): said here instead, before the window and the sound device open.
    if (std::error_code ec; game_dir && !std::filesystem::is_directory(native_path(game_dir), ec)) {
        qilin::log_error("qilin_run: the disc folder %s isn't a folder%s%s\n", game_dir, ec ? ": " : "", ec ? ec.message().c_str() : "");
        return 2;
    }
    // A folder that isn't the extracted disc (its parent, or another game's)
    // shows only as the game's disc-error screen: every extracted disc has
    // its default.xbe (the E3 demo's: simpsons.xbe) at the top.
    if (game_dir && std::ranges::none_of(kProgramNames, [&](std::string_view name) {
            std::error_code ec;
            return std::filesystem::exists(qilin::existing_any_case(native_path(game_dir) / native_path(name)), ec);
        }))
        qilin::log_error("qilin_run: the disc folder %s has no default.xbe: is it the extracted disc's own folder?\n", game_dir);
    namespace fs = std::filesystem;
    const fs::path player_data = data_dir ? native_path(data_dir) : shader_disk ? runner_data_folder() : folder_with_saves(runner_data_folder());
    // The data folder holds the saves, the settings and the game's caches.
    // One that can't be made (a file by that name, no permission) only showed
    // as the game failing to save: said here. A --data-dir given stops the
    // run, as a --game-dir that isn't a folder does; the default goes on,
    // the game as it would be with a damaged hard disk.
    if (std::error_code made_ec, folder_ec;
        !shader_disk && !fs::create_directories(player_data, made_ec) && !fs::is_directory(player_data, folder_ec)) {
        std::error_code absolute_ec;
        const fs::path shown = fs::absolute(player_data, absolute_ec);
        // A file where the folder (or one it's in) would be: said as that,
        // not as the system's "a file already exists".
        fs::path in_the_way;
        for (fs::path p = player_data; !p.empty(); p = p.parent_path()) {
            std::error_code exists_ec;
            if (fs::exists(p, exists_ec)) {
                if (!fs::is_directory(p, exists_ec)) in_the_way = p;
                break;
            }
            if (p == p.parent_path()) break;
        }
        const std::string why = !in_the_way.empty() ? "a file, " + utf8_path(in_the_way) + ", is where a folder should be"
                                : made_ec          ? made_ec.message()
                                : folder_ec        ? folder_ec.message()
                                                   : "it isn't a folder";
        const std::string text = "The data folder " + utf8_path(absolute_ec ? player_data : shown) + " can't be used (" + why +
                                 "): the game's saves, settings and caches are kept there.";
        if (data_dir) {
            qilin::log_error("qilin_run: %s Give --data-dir a folder that can be written to.\n", text.c_str());
            return 2;
        }
        qilin::log_error("qilin_run: %s The game runs without them.\n", text.c_str());
    }
    fs::path data = player_data;
    if (matches) d3d.pipeline_cache = utf8_path(player_data / "vulkan_pipelines.cache");
    if (shader_disk) {
        data = native_path(shader_disk);
        std::error_code ec;
        if (!fs::is_directory(data, ec) || !fs::is_empty(data, ec) || ec) {
            qilin::log_error("qilin_run: --prepare-shaders requires an existing empty hard disk directory\n");
            return 2;
        }
        if (fs::exists(player_data, ec) && fs::equivalent(data, player_data, ec)) {
            qilin::log_error("qilin_run: --prepare-shaders requires a separate hard disk directory\n");
            return 2;
        }
        if (ec) {
            qilin::log_error("qilin_run: could not check shader preparation paths: %s\n", ec.message().c_str());
            return 2;
        }
        const auto stamp = player_data / native_path("shader-warmup-" + std::string(kShaderWarmupRevision) + "-" + sha256 + ".done");
        if (fs::is_regular_file(stamp, ec) && gfx::has_pipeline_library(d3d.pipeline_cache)) {
            qilin::log_out("qilin_run: this startup shader profile already ran\n");
            return 0;
        }
        fs::create_directories(player_data, ec);
        if (ec) {
            qilin::log_error("qilin_run: could not create shader cache directory: %s\n", ec.message().c_str());
            return 2;
        }
        constexpr ShaderWarmup warmup = shader_warmup(kRunnerBuild.sha256);
        std::string input(warmup.input);
        if (!warmup.tapped.empty())
            for (uint64_t frame = 500; frame < warmup.frames; frame += 90)
                input += (input.empty() ? "" : ",") + std::to_string(frame) + ":" + std::string(warmup.tapped) + "/5";
        if (!input.empty()) {
            std::string why;
            if (!host::set_input_script(input, &why, 0)) {
                qilin::log_error("qilin_run: invalid shader warm-up input: %s\n", why.c_str());
                return 2;
            }
        }
        if (warmup.virtual_time) host::clock::use_virtual(warmup.stride);
        mute = headless = true;
        // Leave time to flush the caches before the launcher's 18-second cap.
        d3d.shader_warmup = host::D3dConfig::ShaderWarmup{stamp, std::chrono::steady_clock::now() + std::chrono::seconds(14)};
        d3d.max_frames = warmup.frames;
        d3d.dump_dir.clear();
        dump_audio.clear();
    }
    if (!d3d.dump_dir.empty()) {
        std::error_code error;
        std::filesystem::create_directories(native_path(d3d.dump_dir), error);
        if (error) {
            qilin::log_error("qilin_run: cannot create frame output directory: %s\n", error.message().c_str()); return 2;
        }
    }
    auto loaded = Xbe::parse(*file);
    if (!loaded) {
        qilin::log_error("qilin_run: %s: %s\n", path, loaded.error().c_str());
        return 2;
    }
    const Xbe& xbe = *loaded;
    // What the lift found in this build: its XDK symbols and the addresses
    // the runtime hooks or calls by name (gen/build.cpp), before anything
    // registers by them.
    {
        std::vector<host::XdkSymbol> symbols;
        for (size_t k = 0; k < gen::kXdkSymbolCount; ++k)
            symbols.push_back({gen::kXdkSymbols[k].address, gen::kXdkSymbols[k].library, gen::kXdkSymbols[k].name});
        std::vector<host::BuildAddress> addresses;
        for (size_t k = 0; k < gen::kBuildAddressCount; ++k) addresses.push_back({gen::kBuildAddresses[k].name, gen::kBuildAddresses[k].address});
        host::set_build_tables(std::move(symbols), std::move(addresses));
    }
    host::set_memory_map(host::MemoryMap{ram_mb << 20});
    const host::MemoryMap& mm = host::memory_map();
    if (xbe.image_end() > mm.stack_bottom()) {
        qilin::log_error("qilin_run: the image ends at %08X, inside the stack\n", xbe.image_end());
        return 2;
    }

    // Guest RAM, with the image at its base address.
    // Mapped at 0 and at the kernel's two windows onto it; pages the guest
    // never touches cost nothing. The mapping lasts until the process exits.
    std::string ram_error;
    uint8_t* const ram_base = host::map_guest_ram(mm.ram_size, &ram_error);
    if (!ram_base) {
        qilin::log_error("qilin_run: can't set up %u MB of guest RAM: %s\n", ram_mb, ram_error.c_str());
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
    // (An alpha kit's executable has none of those.)
    const bool alpha = xbe.kind == "alpha";
    if (!alpha) {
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
    // The alpha kernel's loader gives the entry point the program's image: an
    // object of which XAPI reads the header's address (+8), the tables' after
    // the fixed header (+0xC, whose lengths it adds up) and the sections'
    // (+0x20). And KeTickCount, which NtGetTickCount counts by there.
    uint32_t image_object = 0;
    if (alpha) {
        image_object = data_slot;
        rt::st32(m, image_object + 8, xbe.base, 0);
        rt::st32(m, image_object + 0xC, xbe.base + 0x60, 0);
        rt::st32(m, image_object + 0x20, xbe.base + 0x98, 0);
        data_slot += 256;
        host::init_kernel_data(c, 156, data_slot);
        data_slot += 256;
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
            qilin::log_error("qilin_run: can't make %s read-only: %s\n", s.name.c_str(), why.c_str());
            return 2;
        }
    }

    // Code regions, for naming what the game calls: .text's as the lift found
    // them (Road Rage's; another game's lift records none).
    std::vector<host::Region> regions;
    if (supported)
        for (size_t k = 0; k < gen::kBuildRegionCount; ++k)
            regions.push_back({gen::kBuildRegions[k].lo, gen::kBuildRegions[k].hi, gen::kBuildRegions[k].name});
    for (const auto& s : xbe.sections)
        if (s.code && (s.name != ".text" || !supported || gen::kBuildRegionCount == 0)) regions.push_back({s.va, s.va + s.vsize, s.name});
    host::set_regions(std::move(regions), supported);

    // RAM between the image and the main stack, for contiguous memory.
    host::vm().init(c.mem, (xbe.image_end() + 0xFFFFu) & ~0xFFFFu, mm.stack_bottom() & ~0xFFFFu);
    // And the title's virtual memory, above it.
    host::virtual_memory().init(c.mem, mm.ram_size, rt::kVirtualLimit, true);

    host::register_kernel();
    // What may have to be said before the menu is there, or as the game stops, in the player's language.
    if (!headless) qilin::text::choose_language(platform::menu_language_in(player_data));
    if (!shader_disk && !claim_data_folder(player_data, headless)) return 5;
    // A run the player looks at (not a test's or the shaders' preparation).
    const bool played = !headless && !shader_disk && !d3d.max_frames;
    if (played) {
        host::begin_start(player_data);
        if (const std::string report = host::take_crash_report(player_data); !report.empty()) {
            qilin::log_out("qilin_run: the run before this one crashed or stopped: its report is %s in the data folder\n", report.c_str());
            d3d.first_notice = "The game stopped by itself the last time. Its report, for the project's page: crash-report.txt in the data folder.";
        }
        host::keep_crash_report(player_data);
    }
#if defined(__linux__) && !defined(__ANDROID__)
    // Steam's game mode (gamescope) shows every window over the whole screen: a smaller one was drawn
    // small and enlarged, blurred.
    fullscreen = fullscreen || (!headless && !shader_disk && platform::Window::in_game_mode());
#endif
    if (!headless) gfx::load_driver_ahead();  // (while the game is read and the window made)
    host::log_computer();
    if (const auto* profile = runner_profile()) {
        constexpr bool hit_and_run_runner = is_hit_and_run(kRunnerBuild), e3_runner = kRunnerBuild.key == kRoadRageE3.key;
        constexpr bool settings_menu = hit_and_run_runner || e3_runner;
        static platform::Settings settings = settings_menu && !shader_disk ? platform::load_settings(player_data)
                                                                                 : platform::default_settings();
        fullscreen = fullscreen || settings.fullscreen;
        if (!audio_channels) audio_channels = settings_menu ? settings.channels : 2;
        host::set_console_language(settings.language);
        host::set_output_volume(settings.muted ? 0.0f : float(settings.volume) / 100.0f);
        host::set_night_mode(settings.night_mode);
        host::set_output_sides(settings.mono, float(settings.balance) / 100.0f);
        platform::AudioOut::set_cushion(settings.sound_latency);
        d3d.game_title = kRunnerName;
        float aspect = 4.0f / 3.0f;
        if (e3_runner) {
            // As the release: its cameras widen while the game runs.
            d3d.settings = &settings;
            d3d.settings_folder = utf8_path(player_data);
            host::log_settings(settings);
            aspect = host::game_aspect_ratio(platform::aspect_ratio(settings, headless ? 0.0f : platform::Window::main_screen_aspect()));
            host::road_rage_select_e3();
            host::set_game_aspect(m, aspect, false);
        }
        if (hit_and_run_runner) {
            d3d.settings = &settings;
            d3d.settings_folder = utf8_path(player_data);
            host::log_settings(settings);
            aspect = host::game_aspect_ratio(platform::aspect_ratio(settings, headless ? 0.0f : platform::Window::main_screen_aspect()));
            // Pure3D chooses and caches its native 4:3/16:9 mode at startup.
            // Keep presentation at that mode until restart, including after a
            // settings change; Road Rage's camera hooks do not apply to H&R.
            // Auto headless/shader preparation stays at the console's 4:3.
            // Explicit shapes also work headless for reproducible captures.
            if (headless && (!settings.aspect_w || !settings.aspect_h)) aspect = 4.0f / 3.0f;
            d3d.boot_aspect = aspect;
            d3d.native_aspect = aspect >= 1.7f ? 16.0f / 9.0f : 4.0f / 3.0f;
            host::set_console_widescreen(d3d.native_aspect > 4.0f / 3.0f);
        }
        static std::unique_ptr<platform::Window> runner_window;
        static std::unique_ptr<platform::Input> runner_input;
        if (!headless) {
            std::string why;
            runner_window = platform::Window::create(std::string(d3d.game_title), uint32_t(std::lround(480.0f * aspect)), 480, fullscreen, &why,
                                                     false, player_data / "window.txt");
            // As Road Rage below: without a window there's no input and no
            // way to close it, so only a run that stops by itself goes on.
            if (!runner_window && !d3d.max_frames) {
                tell_player("The game's window can't be opened (" + why + "). Check the graphics driver supports Vulkan 1.3.", headless);
                return 3;
            }
            if (!runner_window) qilin::log_out("qilin_run: no window (%s); running without one\n", why.c_str()), headless = true;
        }
        if (runner_window) {
            runner_input = std::make_unique<platform::Input>();
            if (runner_input->start()) runner_input->add_mappings(player_data / "gamecontrollerdb.txt");
            host::at_stop([] { runner_input->stop_rumble(); });
            runner_input->set_keys(settings.keys);
            runner_input->set_pad(settings.pad);
            runner_input->set_rumble(settings.rumble);
            d3d.window = runner_window.get();
            d3d.input = runner_input.get();
        }
        static std::unique_ptr<platform::AudioOut> runner_sound;
        if (!headless && !mute) {
            runner_sound = std::make_unique<platform::AudioOut>();
            runner_sound->start(audio::kOutputRate, audio_channels, settings.sound_device);
        }
        host::set_audio_surround(runner_sound && runner_sound->channels() == 6);
        if (profile->startup) host::register_hle(profile->startup, "XAPI flat startup", profile->startup_handler);
        if (profile->verify_media) host::register_xapi_mounted_disc(profile->verify_media, matches);
        if (profile->debug_output) host::register_debug_output(profile->debug_output);
        profile->natives();
        profile->graphics(d3d);
        profile->input(runner_input.get());
        profile->sound(dump_audio, runner_sound.get());
    }
    if (supported) {
        host::register_game_natives();
        // The settings (roadrage.ini in the data folder): written with the defaults the first time.
        static platform::Settings settings = shader_disk ? platform::default_settings() : platform::load_settings(player_data);
        fullscreen = fullscreen || settings.fullscreen;
        if (!audio_channels) audio_channels = settings.channels;
        // The game's text language (game_hooks.cpp), and the console's.
        host::set_console_language(settings.language);
        // The picture's shape: 4:3, or wider with the game's cameras widened (aspect.cpp).
        const float aspect = host::game_aspect_ratio(platform::aspect_ratio(settings, headless ? 0.0f : platform::Window::main_screen_aspect()));
        host::set_game_aspect(m, aspect, false);
        d3d.settings = &settings;
        d3d.settings_folder = utf8_path(data);
        host::log_settings(settings);
        // The window: where there's no display, the game still runs and draws.
        static std::unique_ptr<platform::Window> window;
        if (!headless) {
            std::string why;
            window = platform::Window::create(std::string(game::kTitle).c_str(), uint32_t(std::lround(480.0f * aspect)), 480, fullscreen, &why,
                                              false, player_data / "window.txt");
            // Without one there's no input, menu or way to close it: the game
            // ran on unseen, with sound, until ended in the task manager. A
            // run that stops by itself (--frames) goes on as --headless does.
            if (!window && !d3d.max_frames) {
                tell_player("The game's window can't be opened (" + why + "). Check the graphics driver supports Vulkan 1.3.", headless);
                return 3;
            }
            if (!window) qilin::log_out("qilin_run: no window (%s); running without one\n", why.c_str()), headless = true;
        }
        // Controllers, read through the window's events; without a window, none.
        static std::unique_ptr<platform::Input> input;
        if (window) {
            input = std::make_unique<platform::Input>();
            if (input->start()) input->add_mappings(player_data / "gamecontrollerdb.txt");
            host::at_stop([] { input->stop_rumble(); });
            input->set_keys(settings.keys);
            input->set_pad(settings.pad);
            input->set_rumble(settings.rumble);
        }
        d3d.window = window.get();
        d3d.input = input.get();
        host::register_xinput(input.get());
        qilin::start_step("the settings, the window and the controllers");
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
        qilin::start_step("the sound device");
        host::register_dsound(dump_audio, sound.get());
    }
    std::filesystem::path disc = game_dir ? qilin::native_path(game_dir)
                                 : std::filesystem::is_directory(qilin::native_path(path)) ? qilin::native_path(path)
                                                                                       : qilin::native_path(path).parent_path();
    if (disc.empty()) disc = ".";
    // Whole paths: a relative one ("disc", from a script's folder) made the
    // drive's root a path with no parent, and the game's open of the disc's
    // root (\Device\CdRom0\) failed as if the folder weren't there.
    if (std::error_code ec; disc.is_relative()) {
        if (auto whole = std::filesystem::absolute(disc, ec); !ec) disc = whole;
    }
    if (std::error_code ec; data.is_relative()) {
        if (auto whole = std::filesystem::absolute(data, ec); !ec) data = whole;
    }
    disc = qilin::long_folder(disc);
    data = qilin::long_folder(data);
    // A test run (selftest.txt, which the Direct3D side plays) gets a hard
    // disk of its own, empty each time: the player's saves aren't touched,
    // and the run starts the same way every time.
    if (std::error_code ec; !shader_disk && std::filesystem::exists(data / "selftest.txt", ec)) {
        data /= "selftest-disk";
        std::filesystem::remove_all(data, ec);
        std::filesystem::create_directories(data, ec);
    }
    // With a window, the disc's files are read through once in the background (kernel_io.cpp, warm_disc);
    // a headless run (a test, virtual time) reads only what the game does.
    // No more of them than a third of the computer's memory.
    const int memory_mb = SDL_GetSystemRAM();
    host::register_kernel_io({disc, data, !headless || std::getenv("QILIN_WARM_DISC"), memory_mb > 0 ? uint64_t(memory_mb) * (1u << 20) / 3 : UINT64_MAX,
                              shader_disk ? std::filesystem::path() : player_data / "mods"});
    qilin::log_out("qilin_run: disc %s, hard disk %s\n", qilin::utf8_path(disc).c_str(), qilin::utf8_path(data).c_str());
    if (!shader_disk)
        if (const std::string why = host::save_box::back_up_at_start(data); !why.empty())
            qilin::log_error("qilin_run: no backup of the saves was made at this start: %s\n", why.c_str());
    host::catch_quit_requests(!headless);
    if (!headless) host::watch_session_end();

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
    if (alpha) push(c, image_object);
    push(c, host::kReturnSentinel);
    host::set_current(&c);

    qilin::start_step("the disc, the hard disk and the game's memory");
    qilin::log_out("qilin_run: %u MB of guest RAM, %zu replacements registered; calling the entry point at %08X\n", ram_mb, host::hle_count(),
                xbe.entry);
    std::fflush(stdout);
    rt::call(c, xbe.entry);
    if (c.ret_to != host::kReturnSentinel) rt::trap(xbe.entry, "the entry point returned somewhere else");
    // In one write: Microsoft's printf sends an unbuffered stream that isn't
    // a console one character at a time, and warm_disc's line, on its own
    // thread, came out in the middle of this one.
    char returned[64];
    const int returned_length = std::snprintf(returned, sizeof returned, "qilin_run: the entry point returned %u\n", c.eax);
    std::fwrite(returned, 1, size_t(returned_length), stdout);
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
// the Files app shows it under the game's app. None, or more than
// one: a message saying what to do, and "Check again". Empty in the self test.
std::string disc_folder_in_documents() {
    for (;;) {
        const std::vector<std::filesystem::path> found = platform::ios::disc_folders();
        if (found.size() == 1) return qilin::utf8_path(found[0]);
        std::string text;
        if (found.empty()) {
            text = "No game data here yet. Put the folder from your own disc (the one holding default.xbe and the game files) "
                   "in this app's folder. The Mac app's \"Play on iPad\" copies it there. You can also use the Files app. Then press Check again.";
        } else {
            text = "There's more than one game folder in this app's folder:";
            for (const auto& f : found) text += " " + qilin::utf8_path(f.filename()) + ",";
            text.back() = '.';
            text += " Leave only one in the app's folder in Files, then press Check again.";
        }
        if (platform::ios::self_test()) {
            qilin::log_error("QILIN_IOS_SELFTEST: no game data: %s\n", text.c_str());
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
        qilin::log_error("QILIN_IOS_SELFTEST: guest memory: %s\n", why.c_str());
        return false;
    }
    const uint64_t views[3] = {0, rt::kRamCachedAlias, rt::kRamWriteCombinedAlias};
    uint8_t value = 0x5A;
    for (const uint32_t at : {uint32_t(0x1234), ram - 0x1234})
        for (const uint64_t written : views) {
            base[written + at] = ++value;
            for (const uint64_t read : views)
                if (base[read + at] != value) {
                    qilin::log_error("QILIN_IOS_SELFTEST: guest memory: a write at %08llX isn't seen at %08llX\n",
                                 static_cast<unsigned long long>(written + at), static_cast<unsigned long long>(read + at));
                    return false;
                }
        }
    const uint32_t above = ram + 0x100000;
    host::commit_guest_pages(above, 0x1000);
    base[above] = value;
    if (base[above] != value) {
        qilin::log_error("QILIN_IOS_SELFTEST: guest memory: a committed page of the virtual memory doesn't keep a write\n");
        return false;
    }
    host::free_guest_pages(above, 0x10000);
    qilin::log_error("QILIN_IOS_SELFTEST: guest memory: 4 GB reserved, %u MB of RAM at 3 addresses\n", host::kRetailRamMb);
    return true;
}

// The self test's second half (CI, in the Simulator): the window, MoltenVK's
// device and a few frames presented, as the game's renderer makes them.
int self_test_display() {
    std::string why;
    std::unique_ptr<platform::Window> window = platform::Window::create(std::string(game::kTitle), 640, 480, true, &why);
    if (!window) {
        qilin::log_error("QILIN_IOS_SELFTEST: no window: %s\n", why.c_str());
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
        qilin::log_error("QILIN_IOS_SELFTEST: no renderer: %s\n", why.c_str());
        return 1;
    }
    qilin::log_error("QILIN_IOS_SELFTEST: drawing with %s\n", renderer->device_name().c_str());
    static const float grey[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    for (int frame = 0; frame < 60; ++frame) {
        w->pump();
        if (w->quit_requested()) {
            qilin::log_error("QILIN_IOS_SELFTEST: the window was closed at frame %d\n", frame);
            break;
        }
        if (frame < 3 || frame % 20 == 0) qilin::log_error("QILIN_IOS_SELFTEST: frame %d\n", frame);
        renderer->clear(nullptr, 0, gfx::kClearColor | gfx::kClearDepth, grey, 1.0f, 0);
        renderer->present();
    }
    qilin::log_error("QILIN_IOS_SELFTEST: passed\n");
    std::fflush(nullptr);
    std::_Exit(0);  // what a quit does: no teardown
}

std::string g_program, g_folder;
char* g_args[3];

}  // namespace

int main(int argc, char** argv) {
    host::announce_build(std::string(kRunnerName).c_str());  // log.txt's first line once start has made it the output
    const auto data = runner_data_folder();
    platform::ios::start(kRunnerName, data);
    qilin::log_out("qilin_run: %s for iOS and iPadOS; data folder %s\n", std::string(kRunnerName).c_str(),
                qilin::utf8_path(data).c_str());
    g_folder = disc_folder_in_documents();
    if (platform::ios::self_test()) {
        // On a stack of the game's size, switched to as the game's start-up is (below).
        platform::ios::log_endings();
        platform::ios::run_on_big_stack([](void*) { return self_test_memory() ? self_test_display() : 1; }, nullptr, size_t(16) << 20);
        // (A pass ends the program itself. Returning would leave UIKit's app running.)
        qilin::log_error("QILIN_IOS_SELFTEST: ended by a failed check\n");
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
            qilin::log_error("qilin_run: %s\n", e.what());
        } catch (...) {
            qilin::log_error("qilin_run: an exception nobody caught\n");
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
