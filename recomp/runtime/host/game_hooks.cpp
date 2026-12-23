// Native code the lifted game runs before or after some of its own
// functions (game.hpp's conventions, before_entry and after_return): where an
// enhancement adjusts what the game's code passes or computed. Each is added
// from a reading of this game's code (docs/runtime.md).
#include "host.hpp"
#include "car_steps.hpp"
#include "frame_share.hpp"
#include "clock.hpp"
#include "sched.hpp"
#include "settings.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "dark_summit_build.hpp"
#include "scarface_build.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"

#include <array>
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

// What the cars' update does once an update, whatever the update's length
// (car_steps.hpp). The console's own frames (GameLoopInfo's step, 0x206930,
// 15 ms and up) keep all of it as it is.
// - A car whose suspension is at its limit has its pitch and roll damped: the
//   cars' update (0x20AA0) sets the factor, 0.85, in the car (+0x39C), asks
//   each wheel for its force (0x23930; the wheel's car at +8), and if any was
//   at its limit multiplies that spin by it (0x20CC8, 0x20CF4).
// - A wheel that found no ground (+4) keeps 0.985 of how far its spring is
//   pressed in (+0x38, the wheel's height, less +0x20, its height at rest):
//   0x232F0, called by the wheel's own update, 0x23B40.
// - With one of the game's cheats on (0x10000 of its word, 0x1C746), the
//   handbrake above a speed of 50 adds to the car's spin by its speed and the
//   call's argument (0x208C0).
constexpr uint32_t kGameStep = 0x206930, kSimulation = 0x207D90, kUpdateSeconds = 0x54;
constexpr uint32_t kWheelCar = 8, kCarSpinDamping = 0x39C;
constexpr uint32_t kWheelGrounded = 4, kWheelRest = 0x20, kWheelHeight = 0x38;
constexpr float kSpinDamping = 0.85f, kSpringKept = 0.985f;

float f32(const rt::Mem& m, uint32_t a) { return std::bit_cast<float>(rt::ld32(m, a, 0)); }
void set_f32(const rt::Mem& m, uint32_t a, float v) { rt::st32(m, a, std::bit_cast<uint32_t>(v), 0); }

// The length of the cars' update now running, in seconds; 0 at the console's rate.
float short_update(const rt::Mem& m) {
    if (rt::ld32(m, kGameStep, 0) >= car_steps::kShortestConsoleStep) return 0.0f;
    const uint32_t simulation = rt::ld32(m, kSimulation, 0);
    return simulation ? f32(m, simulation + kUpdateSeconds) : 0.0f;
}

void wheel_suspension(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const float update = short_update(m);
    if (update == 0.0f) return;
    const uint32_t factor = rt::ld32(m, c.ecx + kWheelCar, 0) + kCarSpinDamping;
    if (f32(m, factor) == kSpinDamping) set_f32(m, factor, car_steps::decay(kSpinDamping, update));  // else done before an earlier wheel
}

void wheel_update(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const float update = short_update(m);
    if (update == 0.0f || rt::ld8(m, c.ecx + kWheelGrounded, 0)) return;
    const float rest = f32(m, c.ecx + kWheelRest), height = f32(m, c.ecx + kWheelHeight);
    set_f32(m, c.ecx + kWheelHeight, rest + (height - rest) * (car_steps::decay(kSpringKept, update) / kSpringKept));  // the update's own 0.985 comes after
}

void cheat_spin(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const float update = short_update(m);
    if (update != 0.0f) set_f32(m, c.esp + 4, f32(m, c.esp + 4) * car_steps::share(update));
}

// The traffic's update (0x34A90) adds to a car's speed (+0x150) by the step,
// then 0x343E0 multiplies it by (distance - 8) / 21, once a frame, while the
// car ahead is within 20: at 240 frames a second it braked in a quarter of the
// time, and crept at a quarter of the speed.
constexpr uint32_t kTrafficSpeed = 0x150;
uint32_t traffic_car = 0;  // the one whose speed is being set, and what it was
float traffic_speed = 0.0f;

void traffic_follow(rt::Context& c) {
    traffic_car = c.ecx;
    traffic_speed = f32(rt::Mem{c.mem, c.mem_size}, c.ecx + kTrafficSpeed);
}

void traffic_followed(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0);
    if (step >= car_steps::kShortestConsoleStep || !traffic_car) return;
    const float after = f32(m, traffic_car + kTrafficSpeed), kept = car_steps::following(traffic_speed, after, step);
    if (kept != after) set_f32(m, traffic_car + kTrafficSpeed, kept);
}

// A skidding wheel's mark on the road (0x6BFD0, thiscall: the place, half its
// width, how strong, which wheel's, the ground; once a frame a wheel) is a
// ring of some 25 pieces, a new one for each frame the wheel moved 0.35: at
// 240 frames a second the pieces were shorter, and the marks behind a fast car
// with them. The function does nothing for wheel 10 itself.
constexpr uint32_t kGameTime = 0x20691C, kMarkStrips = 4, kMarkStride = 0x3A4, kMarkActive = 0x398, kNoMark = 10;

void skid_mark(rt::Context& c) {
    static std::array<uint32_t, 64> laid{};  // by wheel, the game's time of its last piece
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0), wheel = rt::ld32(m, c.esp + 0x10, 0), ground = rt::ld32(m, c.esp + 0x14, 0);
    if (step >= car_steps::kShortestConsoleStep || wheel >= laid.size() || wheel == kNoMark || wheel == kNoMark + 1) return;
    if (!(f32(m, c.esp + 0xC) > 0.0f) || ground == 3 || ground == 4) return;  // it ends the mark
    const uint32_t now = rt::ld32(m, kGameTime, 0);
    const bool going_on = rt::ld8(m, rt::ld32(m, c.ecx + kMarkStrips, 0) + wheel * kMarkStride + kMarkActive, 0) != 0;
    if (going_on && !car_steps::mark_due(now, laid[wheel], step)) return rt::st32(m, c.esp + 0x10, kNoMark, 0);
    laid[wheel] = now;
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
    static const uint32_t traffic_follow = host::find_build_address("traffic follow");
    if (fn == holiday_costume) return host::holiday_costume_found(c);
    if (fn == traffic_follow) return host::traffic_followed(c);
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
    static const uint32_t wheel_update = host::find_build_address("wheel update");
    static const uint32_t cheat_spin = host::find_build_address("cheat spin");
    if (fn == suspension) return host::wheel_suspension(c);
    if (fn == wheel_update) return host::wheel_update(c);
    if (fn == cheat_spin) return host::cheat_spin(c);
    static const uint32_t skid_mark = host::find_build_address("skid mark");
    if (fn == skid_mark) return host::skid_mark(c);
    static const uint32_t traffic_follow = host::find_build_address("traffic follow");
    if (fn == traffic_follow) return host::traffic_follow(c);
    if (host::is_road_rage_distance_hook(fn)) return host::road_rage_distance_begin(c);
    if (fn == set_fov) return host::projection_built(c);  // the cameras' SetFOV
    if (fn == tick_count) return host::sched::refresh_tick_count();  // XAPI's GetTickCount, the game's frame clock
    trap(fn, "a function marked before_entry that has no hook (host/game_hooks.cpp)");
}

}  // namespace qilin::rt
