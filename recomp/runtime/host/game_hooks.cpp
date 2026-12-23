// Native code the lifted game runs before or after some of its own
// functions (game.hpp's conventions, before_entry and after_return): where an
// enhancement adjusts what the game's code passes or computed. Each is added
// from a reading of this game's code (docs/runtime.md).
#include "host.hpp"
#include "frame_share.hpp"
#include "clock.hpp"
#include "sched.hpp"
#include "settings.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "dark_summit_build.hpp"
#include "scarface_build.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"

#include <bit>
#include <cmath>

namespace qilin::host::guest_fibers {
void before_switch(rt::Context& c, uint32_t fn);
void after_switch(rt::Context& c, uint32_t fn);
void before_delete(rt::Context& c, uint32_t fn);
}  // namespace qilin::host::guest_fibers

namespace qilin::host {
namespace {

// The game's language: an index at 0x2079EC (the game-state object at
// 0x207918, +0xD4) into its list of language letters at 0x9247C: e
// (English), u, g (German), f (French), s (Spanish), i (Italian), j. The game
// never reads the console's language (it calls neither XGetLanguage nor
// ExQueryNonVolatileSetting for it). 0x14C40 resets the game's settings,
// language 0 among them; 0x15170 loads them from a save, language included
// (0x15220 stores it). What the index picks on this disc is the loading
// screen's caption, loading.rcf's loadtxt<letter>.png, which the disc has for
// e, f, g, i and s; the menus' text is drawn in English and the voices
// (sound\dialog\english) are English only. After either function the
// settings' language (the console's, XC_LANGUAGE) goes in, so the menu's
// choice holds over a saved one.
constexpr uint32_t kLanguageIndex = 0x2079EC;
uint32_t game_language(uint32_t console_language) {
    switch (console_language) {
        case 3: return 2;    // German: g
        case 4: return 3;    // French: f
        case 5: return 4;    // Spanish: s
        case 6: return 5;    // Italian: i
        default: return 0;   // English: e, the game's own
    }
}

void language_set(rt::Context& c) { rt::st32(rt::Mem{c.mem, c.mem_size}, kLanguageIndex, game_language(console_language()), 0); }

// A car whose suspension is at its limit has its pitch and roll damped: the
// cars' update (0x20AA0) sets the factor, 0.85, in the car (+0x39C), asks each
// wheel for its force (0x23930; the wheel's car at +8), and if any was at its
// limit multiplies that spin by it, once an update whatever the update's
// length (0x20CC8, 0x20CF4). At 240 frames a second the cars lost it four
// times as fast and turned further for the same steering. The factor goes by
// the update's step (GameLoopInfo's, 0x206930, in ms) instead; the console's
// own steps, 15 ms and up, keep it as it is.
constexpr uint32_t kGameStep = 0x206930, kWheelCar = 8, kCarSpinDamping = 0x39C;
constexpr uint32_t kPerUpdateDamping = 0x3F59999A;  // 0.85
constexpr uint32_t kConsoleStep = 16, kShortestConsoleStep = 15;

void wheel_suspension(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0);
    if (step >= kShortestConsoleStep) return;
    const uint32_t factor = rt::ld32(m, c.ecx + kWheelCar, 0) + kCarSpinDamping;
    if (rt::ld32(m, factor, 0) != kPerUpdateDamping) return;  // done before an earlier wheel
    rt::st32(m, factor, std::bit_cast<uint32_t>(std::pow(std::bit_cast<float>(kPerUpdateDamping), float(step) / float(kConsoleStep))), 0);
}

// Hit & Run's smoke: a damaged car's (0x1169A0) and the slot cars' in the
// Android's Dungeon (0x1167B0) is added as each is drawn, some puffs a frame
// whatever its length, to the 150 the game has for all of it. At 300 frames a
// second the smoke stood three times as thick and held every one. Neither
// adds any for an amount of 0, the argument at `amount`.
void hit_and_run_smoke(rt::Context& c, uint32_t amount) {
    static FrameShare share;
    if (!share.due(frames_shown(), std::chrono::duration<double>(clock::now().time_since_epoch()).count()))
        rt::st32(rt::Mem{c.mem, c.mem_size}, c.esp + amount, 0, 0);
}

void yield_for_dark_summit_opening(rt::Context& c) {
    if (!clock::is_virtual()) return;
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.ecx + 0x84, 0) != 1) return;
    // The retail opening adds 5,000 ms at 0x62A1B and checks the result
    // at 0x3DE75. During that state the game repeatedly polls RadTime.
    // Yield for one timer tick, keeping the guest's deadline and update code.
    const uint64_t frequency = rt::ld64(m, 0x21D220, 0);
    if (!frequency) return;
    const uint64_t last = rt::ld64(m, 0x21D228, 0);
    const uint32_t elapsed = uint32_t(last / frequency * 1000 + (last % frequency) * 1000 / frequency);
    const uint32_t deadline = rt::ld32(m, 0x217250, 0);
    if (elapsed < deadline && deadline - elapsed <= 5000)
        sched::sleep_until(clock::now() + std::chrono::milliseconds(1));
}

}  // namespace

// The character of today's date, 0x14870's result: 0x11 Halloween Bart
// (October 31), 0x12 Pilgrim Marge (Thanksgiving), 0x13 Christmas Apu
// (December 25), 0x14 New Year's Krusty (January 1), 0x1A none. The one place
// the game reads the date: its character select asks it which costume the
// holiday slot shows (0x71721) and whether that is unlocked (0x14FB3,
// 0x70533), so its answer is all a costume needs on another day.
void holiday_costume_found(rt::Context& c) {
    using Costume = platform::Settings::HolidayCostume;
    const auto* settings = d3d_config().settings;
    if (!settings) return;
    switch (settings->holiday_costume) {
        case Costume::Calendar: return;
        case Costume::Halloween: c.eax = 0x11; return;
        case Costume::Thanksgiving: c.eax = 0x12; return;
        case Costume::Christmas: c.eax = 0x13; return;
        case Costume::NewYear: c.eax = 0x14; return;
    }
}

}  // namespace qilin::host

namespace qilin::rt {

void after_return(Context& c, uint32_t fn) {
    switch (fn) {
        case hit_and_run::kCameraSetFov:
        case hit_and_run_usa::kCameraSetFov: return host::hit_and_run_projection_finished(c);
        case hit_and_run::kCameraApply:
        case hit_and_run_usa::kCameraApply: return host::hit_and_run_camera_applied(c);
        case hit_and_run::kWorldSceneVisibility:
        case hit_and_run_usa::kWorldSceneVisibility: return host::hit_and_run_visibility_end(c);
        case crash_tag_team_racing::kSwitchToFiber:
        case scarface::kSwitchToFiber: return host::guest_fibers::after_switch(c, fn);
        default: break;
    }
    // Road Rage's, at this build's addresses as the lift found them
    // (game.hpp's kRuntimeAddresses; 0x14C40 and 0x15170 in the USA build).
    static const uint32_t settings_reset = host::find_build_address("settings reset");
    static const uint32_t settings_loaded = host::find_build_address("settings loaded");
    static const uint32_t holiday_costume = host::find_build_address("holiday costume");
    if (fn == holiday_costume) return host::holiday_costume_found(c);
    if (fn == settings_reset || fn == settings_loaded) return host::language_set(c);
    if (host::is_road_rage_distance_hook(fn)) return host::road_rage_distance_end(c);
    trap(fn, "a function marked after_return that has no hook (host/game_hooks.cpp)");
}

void before_entry(Context& c, uint32_t fn) {
    switch (fn) {
        case crash_tag_team_racing::kSwitchToFiber:
        case scarface::kSwitchToFiber: return host::guest_fibers::before_switch(c, fn);
        case crash_tag_team_racing::kDeleteFiber:
        case scarface::kDeleteFiber: return host::guest_fibers::before_delete(c, fn);
        case hit_and_run::kCameraSetFov:
        case hit_and_run_usa::kCameraSetFov: return host::hit_and_run_projection_built(c);
        case hit_and_run::kCameraApply:
        case hit_and_run_usa::kCameraApply: return host::hit_and_run_camera_apply(c);
        case hit_and_run::kViewBegin:
        case hit_and_run_usa::kViewBegin: return host::hit_and_run_view_begin(c);
        case hit_and_run::kViewEnd:
        case hit_and_run_usa::kViewEnd: return host::hit_and_run_view_end(c);
        case hit_and_run::kWorldSceneVisibility:
        case hit_and_run_usa::kWorldSceneVisibility: return host::hit_and_run_visibility_begin(c);
        case hit_and_run::kCarSmoke:
        case hit_and_run_usa::kCarSmoke: return host::hit_and_run_smoke(c, 0x10);
        case hit_and_run::kGagSmoke:
        case hit_and_run_usa::kGagSmoke: return host::hit_and_run_smoke(c, 8);
        case dark_summit::kOpeningScreenUpdate: return host::yield_for_dark_summit_opening(c);
        default: break;
    }
    // Road Rage's (0xD39D0 and 0x960B2 in the USA build).
    static const uint32_t set_fov = host::find_build_address("cameras SetFOV");
    static const uint32_t tick_count = host::find_build_address("GetTickCount");
    static const uint32_t suspension = host::find_build_address("wheel suspension");
    if (fn == suspension) return host::wheel_suspension(c);
    if (host::is_road_rage_distance_hook(fn)) return host::road_rage_distance_begin(c);
    if (fn == set_fov) return host::projection_built(c);  // the cameras' SetFOV
    if (fn == tick_count) return host::sched::refresh_tick_count();  // XAPI's GetTickCount, the game's frame clock
    trap(fn, "a function marked before_entry that has no hook (host/game_hooks.cpp)");
}

}  // namespace qilin::rt
