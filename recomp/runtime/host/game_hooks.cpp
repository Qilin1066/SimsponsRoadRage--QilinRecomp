// Native code the lifted game runs before or after some of its own
// functions (game.hpp's conventions, before_entry and after_return): where an
// enhancement adjusts what the game's code passes or computed. Each is added
// from a reading of this game's code (docs/runtime.md).
#include "host.hpp"
#include "car_steps.hpp"
#include "frame_share.hpp"
#include "road_rage_extras.hpp"
#include "clock.hpp"
#include "console_save.hpp"
#include "held_save.hpp"
#include "sched.hpp"
#include "settings.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "dark_summit_build.hpp"
#include "road_rage_e3_build.hpp"
#include "scarface_build.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <unordered_map>
#include <utility>
#include <vector>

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

// A save's signature is worked out anew as it is loaded (0x93A80, thiscall,
// where to put it, ret 4; the save's bytes lie at +0x2169), and the one read
// from the file, which the caller (up to 0x94C36) has put 20 bytes past that
// place, must be the same. A save from an Xbox has the console's own
// (console_save.hpp): it gets this runtime's there, and the game signs it so
// for good when it next saves. The player is told of it, and of a damaged one
// what the game leaves out: that there are earlier states to go back to.
constexpr uint32_t kLoadedSignatureReturn = 0x94C24, kSaveData = 0x2169;
void save_signature(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) != kLoadedSignatureReturn) return;
    const uint32_t read_at = rt::ld32(m, c.esp + 4, 0) + uint32_t(console_save::kSignature);
    console_save::Signature read{}, own{};
    std::array<uint8_t, console_save::kData> data{};
    for (uint32_t k = 0; k < read.size(); ++k) read[k] = rt::ld8(m, read_at + k, 0);
    for (uint32_t k = 0; k < data.size(); ++k) data[k] = rt::ld8(m, c.ecx + kSaveData + k, 0);
    switch (console_save::judge(read, data, &own)) {
    case console_save::Kind::Own: return;
    case console_save::Kind::Console:
        for (uint32_t k = 0; k < own.size(); ++k) rt::st8(m, read_at + k, own[k], 0);
        return saves::unread_saves().say_of_save("This save comes from an Xbox. The game takes it; save again to make it this computer's own.");
    case console_save::Kind::Damaged:
        return saves::unread_saves().say_of_save("This save is damaged, so the game can't load it.\n"
                                                 "Earlier states of your saves are kept: settings menu, \"At the next start\".");
    }
}

// What a car knocks over it keeps in a list of 25 (its object manager, +0x30)
// while they move. Once a frame they are looked through (0x2BAD0), then
// (0x2B020) each that has left the car's reach loses a fifth of its speed
// along the ground and a tenth of its spin; one near something fixed does so
// in the first too, once for each such thing. At 240 frames a second that was
// four times as often, and a bin or a sign sent flying stopped four times as
// soon. Both are thiscall; between them nothing else changes the speeds. The
// first may also take up objects from those near the car (+0x1D0, 8 bytes each).
constexpr uint32_t kKnocked = 0x30, kKnockedCount = 25, kNearCount = 0x38, kNear = 0x1D0, kNearMost = 100;
constexpr uint32_t kObjectBody = 0x18, kBodySpeed = 0xB0, kBodyMomentum = 0xF4, kBodySpin = 0x100;
struct Knocked {
    uint32_t body;
    std::array<float, 3> speed, spin;
};
std::vector<Knocked> knocked;

std::array<float, 3> vector_at(const rt::Mem& m, uint32_t a) { return {f32(m, a), f32(m, a + 4), f32(m, a + 8)}; }

void knocked_slowing(rt::Context& c) {
    knocked.clear();
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, kGameStep, 0) >= car_steps::kShortestConsoleStep) return;
    const auto add = [&](uint32_t object) {
        const uint32_t body = object ? rt::ld32(m, object + kObjectBody, 0) : 0;
        if (!body || std::ranges::contains(knocked, body, &Knocked::body)) return;
        knocked.push_back({body, vector_at(m, body + kBodySpeed), vector_at(m, body + kBodySpin)});
    };
    const uint32_t list = rt::ld32(m, c.ecx + kKnocked, 0), near = std::min(rt::ld32(m, c.ecx + kNearCount, 0), kNearMost);
    for (uint32_t i = 0; i < kKnockedCount; ++i) add(rt::ld32(m, list + 4 * i, 0));
    for (uint32_t i = 0; i < near; ++i) add(rt::ld32(m, c.ecx + kNear + 8 * i, 0));
}

void knocked_slowed(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0);
    const auto scale = [&](uint32_t at, float by) { set_f32(m, at, f32(m, at) * by); };
    for (const Knocked& k : knocked) {
        const uint32_t along = std::abs(k.speed[0]) >= std::abs(k.speed[2]) ? 0 : 2;
        const float speed = car_steps::slowed_too_much(k.speed[along], f32(m, k.body + kBodySpeed + 4 * along), step);
        if (speed != 1.0f)
            for (const uint32_t i : {0u, 2u}) scale(k.body + kBodySpeed + 4 * i, speed);
        const uint32_t about = uint32_t(std::ranges::max_element(k.spin, {}, [](float v) { return std::abs(v); }) - k.spin.begin());
        const float spin = car_steps::slowed_too_much(k.spin[about], f32(m, k.body + kBodySpin + 4 * about), step);
        if (spin != 1.0f)
            for (uint32_t i = 0; i < 3; ++i) scale(k.body + kBodySpin + 4 * i, spin), scale(k.body + kBodyMomentum + 4 * i, spin);  // which goes by the spin
    }
    knocked.clear();
}

// Whether what was knocked over has come to rest goes by the mean of its speed
// in the last ten updates (0x2A990; the ring's index is at +0x28), under 0.3:
// 80 ms at the console's rate, 40 at 240 frames a second. Before a speed is
// noted (0x2AAB0, thiscall, the speed, ret 4; it moves on a place first): it
// takes the last one's place until the console's 8 ms have gone by.
constexpr uint32_t kSpeedIndex = 0x28, kSpeedsKept = 10;

void rest_speed(rt::Context& c) {
    static std::unordered_map<uint32_t, float> since;  // by ring: the game has 100
    const rt::Mem m{c.mem, c.mem_size};
    const float update = short_update(m);
    if (update == 0.0f) return;
    if (since.size() > 256) since.clear();
    if (car_steps::sample_due(since[c.ecx], update)) return;
    const uint32_t index = rt::ld32(m, c.ecx + kSpeedIndex, 0);
    rt::st32(m, c.ecx + kSpeedIndex, index == 0 ? kSpeedsKept - 1 : index - 1, 0);
}

// Before a knocked object's ground, a plane of its own (+4), is put under it
// (0x2B4E0, thiscall, the object, ret 4), once a frame: the plane's box, worked
// out when the plane was made and not again, gets a height (its half is at
// +0x14), so that an object that has sunk below the ground is still pushed out
// of it. This is so at every frame rate, and not what the console does: there
// the object falls some 250 m and is gone.
constexpr uint32_t kGroundPlane = 4, kShapeHalfHeight = 0x14;

void object_ground(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t plane = rt::ld32(m, c.ecx + kGroundPlane, 0);
    if (!plane) return;
    const float half = f32(m, plane + kShapeHalfHeight), deep = car_steps::ground_depth(half);
    if (deep != half) set_f32(m, plane + kShapeHalfHeight, deep);
}

// After the physics made a body's turn in one update (cars' and knocked
// objects' alike) into a quaternion (0xA61E0, cdecl: the turn, where to put
// it; al says whether there is one): the slow turns that only a short update
// is too short for are made here.
void body_turned(rt::Context& c) {
    if (c.eax & 0xFF) return;
    const rt::Mem m{c.mem, c.mem_size};
    const auto turn = car_steps::small_turn(vector_at(m, rt::ld32(m, c.esp, 0)), short_update(m));
    if (!turn) return;
    const uint32_t to = rt::ld32(m, c.esp + 4, 0);
    for (uint32_t i = 0; i < 4; ++i) set_f32(m, to + 4 * i, (*turn)[i]);
    c.eax |= 1;
}

// The arrow over the car points at a place (+8) that keeps 0.2 of what it was
// each frame and takes the rest from the one wanted (0x363F0, thiscall, the
// place, ret 0xC), or all of it when the byte at +0x5D is not 1.
constexpr uint32_t kArrowAim = 8, kArrowEased = 0x5D;
constexpr float kArrowKept = 0.2f;

void arrow_aim(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0);
    if (step >= car_steps::kShortestConsoleStep || rt::ld8(m, c.ecx + kArrowEased, 0) != 1) return;
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t at = c.ecx + kArrowAim + 4 * i;
        set_f32(m, at, car_steps::eased_from(f32(m, at), f32(m, c.esp + 4 + 4 * i), kArrowKept, step));
    }
}

// The chase camera (0x46560, up to 0x47000) follows the car by springs
// (0x48DB0, cdecl: where it is, its speed, the target, the step), each stepped
// once a cars' update: its place, what it looks at and the way it faces. A
// short update's step is made here, and the game's own then has none left.
// The spring's other users are left alone. A speed of 0 is a cut: the camera
// was just put on its target, whose last place says nothing.
constexpr uint32_t kChaseCameraSize = 0xAA0;

void camera_spring(rt::Context& c) {
    struct Followed {
        uint32_t spring = 0;
        float target = 0.0f;
    };
    static std::array<Followed, 32> springs{};  // eight a camera
    static uint32_t next = 0;
    static const uint32_t camera = find_build_address("chase camera");
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) - camera >= kChaseCameraSize) return;
    const float update = short_update(m);
    if (update == 0.0f) return;
    const uint32_t at = rt::ld32(m, c.esp + 4, 0), speed = rt::ld32(m, c.esp + 8, 0);
    const float target = f32(m, c.esp + 0xC), step = f32(m, c.esp + 0x10);
    Followed* followed = nullptr;
    for (Followed& f : springs)
        if (f.spring == at) followed = &f;
    const bool known = followed && f32(m, speed) != 0.0f;
    if (!followed) followed = &springs[next++ % springs.size()];
    const float way = known ? target - followed->target : 0.0f;
    *followed = {at, target};
    const auto s = car_steps::spring_share({f32(m, at), f32(m, speed)}, target, way, step, update);
    if (!s) return;
    set_f32(m, at, float(s->at));
    set_f32(m, speed, float(s->speed));
    set_f32(m, c.esp + 0x10, 0.0f);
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

// The bobbing of the driver (0x1DB40) and the passenger (0x1DE10; thiscall, the
// car's visual, the step in seconds): a spring between their place at rest and
// where in the world they were left the frame before, so what pulls it is the
// car's way in one frame. At 240 frames a second that is a quarter, and they
// bobbed little more than half as far. A short frame leaves them where a
// console's frame would have: as much further back along the car's way.
constexpr uint32_t kVisualMatrix = 0x84, kDriverRest = 0x494, kDriverWas = 0x4A0, kPassengerRest = 0x4DC, kPassengerWas = 0x4E8;
struct Seat {
    uint32_t at = 0, time = 0;
    std::array<float, 3> rest{};
};

void seat_bob(rt::Context& c, uint32_t rest_at, uint32_t was_at) {
    static std::array<Seat, 32> seats{};
    static uint32_t next = 0;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t step = rt::ld32(m, kGameStep, 0), now = rt::ld32(m, kGameTime, 0), at = c.ecx + rest_at;
    if (step >= car_steps::kShortestConsoleStep || step == 0) return;
    std::array<float, 3> rest{};
    for (uint32_t i = 0; i < 3; ++i) {
        rest[i] = f32(m, c.ecx + kVisualMatrix + 0x30 + 4 * i);
        for (uint32_t j = 0; j < 3; ++j) rest[i] += f32(m, at + 4 * j) * f32(m, c.ecx + kVisualMatrix + 0x10 * j + 4 * i);
    }
    Seat* seat = nullptr;
    for (Seat& s : seats)
        if (s.at == at) seat = &s;
    if (!seat) {
        seat = &seats[next++ % seats.size()];
        *seat = {at, now - 1000, rest};
    }
    if (now != seat->time && now - seat->time <= 2 * car_steps::kShortestConsoleStep) {
        const float more = car_steps::way_missing(now - seat->time);
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t was = c.ecx + was_at + 4 * i;
            set_f32(m, was, f32(m, was) - more * (rest[i] - seat->rest[i]));
        }
    }
    seat->time = now, seat->rest = rest;
}

// Before an emitter adds its new particles (0xD6AB0, thiscall, once a frame):
// how many are due is at +0x158, set anew by its update (0xD7D80).
constexpr uint32_t kParticlesDue = 0x158;

void particle_emission(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const float due = f32(m, c.ecx + kParticlesDue);
    const float now_due = car_steps::particles_due(due, rt::ld32(m, kGameTime, 0), rt::ld32(m, kGameStep, 0));
    if (now_due != due) set_f32(m, c.ecx + kParticlesDue, now_due);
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

// What else Hit & Run does once a frame however short it is, made to go by
// the frame's length. All of it is left alone at the console's own rate, and
// on a frame as long as the console's.
uint32_t hit_and_run_frame_ms = 16;
float hit_and_run_frame_part() {
    const auto* settings = d3d_config().settings;
    if (!settings || clock::is_virtual() || settings->frame_rate == platform::Settings::FrameRate::Original) return 1.0f;
    return frame_part(hit_and_run_frame_ms);
}
double hit_and_run_seconds() { return std::chrono::duration<double>(clock::now().time_since_epoch()).count(); }

// A joint of a loose body turned past its limit comes back by a hundredth of
// the excess each step of the physics, one a frame: the constant at
// `joint_loss`, which nothing but the joints reads, is made the frame's share.
void hit_and_run_frame(rt::Context& c, uint32_t joint_loss) {
    const rt::Mem m{c.mem, c.mem_size};
    hit_and_run_frame_ms = rt::ld32(m, c.esp + 4, 0);
    static const float console = f32(m, joint_loss);
    const float loss = eased(console, hit_and_run_frame_part());
    if (f32(m, joint_loss) != loss) set_f32(m, joint_loss, loss);
}

// A body's turn in a step (0x1C4450: the turn at the first argument, the
// rotation made of it at the second) is none below 0.0003 radians, so at 240
// frames a second nothing turned slower than four degrees a second, against
// one on the console. What the game compares is the square.
constexpr float kLeastTurnSquared = 1e-7f;
struct Turning {
    uint32_t by = 0, rotation = 0;
} turning;
void hit_and_run_turn(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    turning = {rt::ld32(m, c.esp + 4, 0), rt::ld32(m, c.esp + 8, 0)};
}
void hit_and_run_turn_end(rt::Context& c) {
    const float part = hit_and_run_frame_part();
    if (part == 1.0f || (c.eax & 0xFF)) return;
    const rt::Mem m{c.mem, c.mem_size};
    const auto turn = small_turn({f32(m, turning.by), f32(m, turning.by + 4), f32(m, turning.by + 8)}, std::sqrt(kLeastTurnSquared), part);
    if (!turn) return;
    for (uint32_t k = 0; k < 4; ++k) set_f32(m, turning.rotation + k * 4, (*turn)[k]);
    c.eax |= 1;
}

// The particles of coins, knocks, dust and smoke (0x116400; 0x2C bytes each,
// their count at +8) move by their whole speed once a frame, and one kind
// (bits 15 and 16 of +0x28) keeps 0.99 of its sideways speed: at 300 frames a
// second sparks flew five times as far. Their lives go by the time.
constexpr uint32_t kParticleBytes = 0x2C, kParticleSpeed = 0x0C, kParticleLife = 0x20, kParticleFlags = 0x28;
constexpr float kParticleSlowing = 0.99f;
struct Particle {
    uint32_t at;
    std::array<float, 3> place, speed;
    float life;
};
std::vector<Particle> particles;

void hit_and_run_particles(rt::Context& c) {
    particles.clear();
    if (hit_and_run_frame_part() == 1.0f) return;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t first = rt::ld32(m, c.ecx, 0), count = rt::ld16(m, c.ecx + 8, 0);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t p = first + i * kParticleBytes;
        if (!(rt::ld32(m, p + kParticleFlags, 0) & 1)) continue;
        const uint32_t v = p + kParticleSpeed;
        particles.push_back({p, {f32(m, p), f32(m, p + 4), f32(m, p + 8)}, {f32(m, v), f32(m, v + 4), f32(m, v + 8)}, f32(m, p + kParticleLife)});
    }
}

void hit_and_run_particles_moved(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const float part = hit_and_run_frame_part();
    for (const Particle& p : particles) {
        const uint32_t kind = rt::ld32(m, p.at + kParticleFlags, 0) >> 15 & 3;
        const float share = kind == 1 ? (2.0f - p.life) * part : part;
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t place = p.at + 4 * i, speed = place + kParticleSpeed;
            if (f32(m, place) != p.place[i]) set_f32(m, place, p.place[i] + p.speed[i] * share);  // else held, as in the pause menu
            if (kind == 3 && i != 1 && f32(m, speed) != p.speed[i]) set_f32(m, speed, p.speed[i] * std::pow(kParticleSlowing, part));
        }
    }
    particles.clear();
}

// A coin drawn to the player goes its age's share (+0x20, to 0.4) of the way
// once a frame, and counts frames to its next glint, as one thrown (its
// state at +0x28 is 1) does; all the coins drawn count them to the glint on
// one of them.
constexpr uint32_t kCoinPlace = 0x0C, kCoinAge = 0x20, kCoinState = 0x28;
FrameShare flying_glints;
uint32_t pulled_coin = 0;
float pulled_share = 0.0f;
std::array<float, 3> pulled_from;

void hit_and_run_glint(rt::Context& c, uint32_t counter, FrameShare& share) {
    const rt::Mem m{c.mem, c.mem_size};
    // The game takes 1 from it whatever happens.
    if (hit_and_run_frame_part() != 1.0f && !share.due(frames_shown(), hit_and_run_seconds())) rt::st32(m, counter, rt::ld32(m, counter, 0) + 1, 0);
}

void hit_and_run_coins_drawn(rt::Context& c, uint32_t counter) {
    static FrameShare share;
    hit_and_run_glint(c, counter, share);
}

void hit_and_run_coin_thrown(rt::Context& c, uint32_t counter) {
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, rt::ld32(m, c.esp + 4, 0) + kCoinState, 0) == 1) hit_and_run_glint(c, counter, flying_glints);
}

void hit_and_run_coin_pull(rt::Context& c, uint32_t counter) {
    const rt::Mem m{c.mem, c.mem_size};
    pulled_coin = 0;
    if (hit_and_run_frame_part() == 1.0f) return;
    const uint32_t coin = rt::ld32(m, c.esp + 4, 0);
    pulled_share = f32(m, coin + kCoinAge);
    if (pulled_share > 0.4f) return;  // it has arrived
    hit_and_run_glint(c, counter, flying_glints);
    pulled_coin = coin;
    for (uint32_t i = 0; i < 3; ++i) pulled_from[i] = f32(m, coin + kCoinPlace + 4 * i);
}

void hit_and_run_coin_pulled(rt::Context& c) {
    if (!pulled_coin) return;
    const rt::Mem m{c.mem, c.mem_size};
    const float part = hit_and_run_frame_part(), share = pulled_share > 0.0f ? eased(pulled_share, part) / pulled_share : part;
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t place = pulled_coin + kCoinPlace + 4 * i;
        set_f32(m, place, pulled_from[i] + (f32(m, place) - pulled_from[i]) * share);
    }
    pulled_coin = 0;
}

// The sparks a car throws as it scrapes along, a throw a frame, and those of
// the rocket car's wheels. A knock out of nowhere has its own at once.
void hit_and_run_car_knock(rt::Context& c) {
    if (hit_and_run_frame_part() == 1.0f) return;
    static std::unordered_map<uint32_t, FrameShare> cars;
    if (cars.size() > 256) cars.clear();
    if (!cars[c.ecx].due(frames_shown(), hit_and_run_seconds())) rt::st32(rt::Mem{c.mem, c.mem_size}, c.esp + 4, 0, 0);
}

void hit_and_run_sparks(rt::Context& c, uint32_t wheels) {
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) != wheels || hit_and_run_frame_part() == 1.0f) return;
    static FrameShare share;
    // It throws 10 to 20 times the amount, and one more: none for -1.
    if (!share.due(frames_shown(), hit_and_run_seconds())) set_f32(m, c.esp + 0x0C, -1.0f);
}

// What a function reads from its object, changed for the length of the call.
struct Lent {
    std::array<uint32_t, 2> at{};
    std::array<uint32_t, 2> was{}, now{};
    void lend(const rt::Mem& m, uint32_t i, uint32_t address, float value) {
        if (at[i]) rt::st32(m, at[i], was[i], 0);  // a call within the call: the first loan ends early
        at[i] = address, was[i] = rt::ld32(m, address, 0), now[i] = std::bit_cast<uint32_t>(value);
        rt::st32(m, address, now[i], 0);
    }
    void take_back(const rt::Mem& m) {
        for (uint32_t i = 0; i < 2; ++i)
            if (at[i] && rt::ld32(m, at[i], 0) == now[i]) rt::st32(m, at[i], was[i], 0);
        at = {};
    }
};
Lent engine, rest, rail;

// The engine's revs, which its sound follows, rise by +0x26C and fall by
// +0x270 once an update of the car.
void hit_and_run_engine_revs(rt::Context& c) {
    const float part = hit_and_run_frame_part();
    if (part == 1.0f) return;
    const rt::Mem m{c.mem, c.mem_size};
    for (uint32_t i = 0; i < 2; ++i) engine.lend(m, i, c.ecx + 0x26C + 4 * i, f32(m, c.ecx + 0x26C + 4 * i) * part);
}

// Whether a car or a thing knocked over has come to rest goes by its speed
// and spin, each eased once an update by the shares at +0x84 and +0x8C: the
// shorter the frames, the sooner it stopped dead.
void hit_and_run_rest(rt::Context& c) {
    const float part = hit_and_run_frame_part();
    if (part == 1.0f) return;
    const rt::Mem m{c.mem, c.mem_size};
    for (uint32_t i = 0; i < 2; ++i) rest.lend(m, i, c.ecx + 0x84 + 8 * i, eased(f32(m, c.ecx + 0x84 + 8 * i), part));
}

// A car's windows (its shader at +0x1D0) fade as the player gets in and
// out, between 255 and 100, by one as the car is drawn: +0x1D4, to +0x1D8.
constexpr uint32_t kGlass = 0x1D0, kGlassNow = 0x1D4, kGlassWanted = 0x1D8;
uint32_t glass_car = 0, glass_wanted = 0;

// Something in a car's look turns with the way the car goes, from where it
// was drawn last (+0xF4) along its nose (+0x118), but not for a hundredth of a
// metre or less in a frame: at 240 frames a second it stood still below
// 2.4 m/s, not 0.6. The game doesn't turn it on cars whose +0xA4 isn't 0.
constexpr uint32_t kCarShownAt = 0xF4, kCarAt = 0xE8, kCarAhead = 0x118, kCarUnturned = 0xA4;
constexpr float kTurnLeast = 0.01f;
struct Turned {
    uint32_t visuals = 0;
    std::array<float, 3> at{};
} turned;

void hit_and_run_car_turned(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t car = rt::ld32(m, c.ecx, 0);
    turned.visuals = 0;
    if (hit_and_run_frame_part() == 1.0f || rt::ld32(m, car + kCarUnturned, 0)) return;
    float way = 0.0f;
    for (uint32_t i = 0; i < 3; ++i) {
        turned.at[i] = f32(m, c.ecx + kCarShownAt + 4 * i);
        way += (f32(m, car + kCarAt + 4 * i) - turned.at[i]) * f32(m, car + kCarAhead + 4 * i);
    }
    if (way_kept(way, kTurnLeast, hit_and_run_frame_part())) turned.visuals = c.ecx;
}
void hit_and_run_car_turned_end(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    for (uint32_t i = 0; turned.visuals && i < 3; ++i) set_f32(m, turned.visuals + kCarShownAt + 4 * i, turned.at[i]);
    turned.visuals = 0;
}

void hit_and_run_car_drawn(rt::Context& c) {
    hit_and_run_car_turned(c);
    static FrameShare share;
    const rt::Mem m{c.mem, c.mem_size};
    glass_car = 0;
    if (hit_and_run_frame_part() == 1.0f || !rt::ld32(m, c.ecx + kGlass, 0)) return;
    const uint32_t now = rt::ld32(m, c.ecx + kGlassNow, 0), wanted = rt::ld32(m, c.ecx + kGlassWanted, 0);
    if (now == wanted || share.due(frames_shown(), hit_and_run_seconds())) return;
    glass_car = c.ecx, glass_wanted = wanted;
    rt::st32(m, c.ecx + kGlassWanted, now, 0);
}
void hit_and_run_car_drawn_end(rt::Context& c) {
    hit_and_run_car_turned_end(c);
    if (glass_car) rt::st32(rt::Mem{c.mem, c.mem_size}, glass_car + kGlassWanted, glass_wanted, 0);
    glass_car = 0;
}

// The driver looks back once a car has been in reverse for 22 frames: +0x24
// keeps 0.9 of itself and takes 0.1 in reverse, and the answer is whether it is past 0.9.
constexpr uint32_t kReversed = 0x24, kFlareShown = 0x68;
constexpr float kReverseKept = 0.9f, kFlareStep = 0.1f;
uint32_t eased_object = 0;
float eased_from = 0.0f;
void hit_and_run_keep(rt::Context& c, uint32_t field) {
    eased_object = hit_and_run_frame_part() == 1.0f ? 0 : c.ecx + field;
    if (eased_object) eased_from = f32(rt::Mem{c.mem, c.mem_size}, eased_object);
}
void hit_and_run_reversing(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (!eased_object || f32(m, eased_object) == eased_from) return;  // no car, or there already
    const float end = f32(m, eased_object) > eased_from ? 1.0f : 0.0f;
    const float now = end + (eased_from - end) * std::pow(kReverseKept, hit_and_run_frame_part());
    set_f32(m, eased_object, now);
    c.eax = now > kReverseKept;
}
// A jump (its action's rise at +0x18, gravity at +0x2C, state 0x20002 while
// in the air) was 3% higher at 300 frames a second than at 60.
constexpr uint32_t kJumpState = 0x10, kJumpRise = 0x18, kJumpGravity = 0x2C, kJumpFlags = 0x48;
uint32_t jumping = 0;
float jump_added = 0.0f;
void hit_and_run_jump(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    jumping = 0;
    if (hit_and_run_frame_part() == 1.0f || rt::ld32(m, c.ecx + kJumpState, 0) != 0x20002 || rt::ld8(m, c.ecx + kJumpFlags, 0) & 0xC0) return;
    jump_added = jump_step(f32(m, c.ecx + kJumpGravity), f32(m, c.esp + 4));
    if (jump_added == 0.0f) return;
    jumping = c.ecx;
    set_f32(m, c.ecx + kJumpRise, f32(m, c.ecx + kJumpRise) + jump_added);
}
void hit_and_run_jumped(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (jumping) set_f32(m, jumping + kJumpRise, f32(m, jumping + kJumpRise) - jump_added);
    jumping = 0;
}

// The sun's flare comes and goes by a tenth as it is drawn.
void hit_and_run_flare_drawn(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (eased_object) set_f32(m, eased_object, faded(eased_from, f32(m, eased_object), kFlareStep, hit_and_run_frame_part()));
}

// A playing sound (its state at +0x44 is 4, or 5 as it stops) has its volume
// (+0x34) and pitch (+0x40) follow what the game asks by a tenth at most each
// time it is serviced, once a frame, and its fade (+0x2C) goes up or down by
// a tenth: at 300 frames a second a sound was cut off in a fifth of the time.
constexpr uint32_t kSoundFade = 0x2C, kSoundVolumeNow = 0x34, kSoundPitchNow = 0x40, kSoundState = 0x44, kSoundPlaying = 4, kSoundStopping = 5;
constexpr float kSoundStep = 0.1f;
struct Sound {
    uint32_t at = 0, state = 0;
    float volume = 0.0f, pitch = 0.0f, fade = 0.0f;
};
Sound sound;
// PAL's kSoundVolume is where the USA/Japan release has its kStreamServiced:
// which of the two was called, by where it returns to.
bool sound_volume_asked = false;
static_assert(hit_and_run::kSoundVolume == hit_and_run_usa::kStreamServiced);
void hit_and_run_sound_volume(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t state = rt::ld32(m, c.ecx + kSoundState, 0);
    sound = {};
    if (hit_and_run_frame_part() == 1.0f || (state != kSoundPlaying && state != kSoundStopping)) return;
    sound = {c.ecx, state, f32(m, c.ecx + kSoundVolumeNow), f32(m, c.ecx + kSoundPitchNow), 0.0f};
}
void hit_and_run_sound_volume_set(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (sound.at) set_f32(m, sound.at + kSoundVolumeNow, stepped(sound.volume, f32(m, sound.at + kSoundVolumeNow), kSoundStep, hit_and_run_frame_part()));
}
void hit_and_run_sound_serviced(rt::Context& c) {  // its pitch has been set since, and goes to the mixer now
    const rt::Mem m{c.mem, c.mem_size};
    if (sound.at != c.ecx) sound = {};
    if (!sound.at) return;
    set_f32(m, sound.at + kSoundPitchNow, stepped(sound.pitch, f32(m, sound.at + kSoundPitchNow), kSoundStep, hit_and_run_frame_part()));
    sound.fade = f32(m, sound.at + kSoundFade);
}
void hit_and_run_sound_faded(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    // One that has ended is ready for the next, its fade whole again.
    if (sound.at && rt::ld32(m, sound.at + kSoundState, 0) == sound.state)
        set_f32(m, sound.at + kSoundFade, faded(sound.fade, f32(m, sound.at + kSoundFade), kSoundStep, hit_and_run_frame_part()));
    sound = {};
}

// A car sliding with its brakes on and no throttle is found to skid on one
// frame and not on the next, over and over, and the sounds of its engine and
// tyres go by it: stopped and begun anew. A stopped sound takes some 60 ms to
// be done with, so at several hundred frames a second the game ran out of its
// 64 and stopped with a fault. How much a car (in ecx) skids, this function's
// result, changes no more often than the console's.
uint32_t skid_heard_car = 0;
void hit_and_run_skid_heard(rt::Context& c) {
    static FrameShare share;
    static std::unordered_map<uint32_t, HeldAnswer> cars;
    if (hit_and_run_frame_part() == 1.0f) return;
    if (cars.size() > 256) cars.clear();
    const double now = hit_and_run_seconds();
    double& skid = c.st[c.ftop & 7];
    skid = cars[skid_heard_car].told(float(skid), share.due(frames_shown(), now), now);
}

// The camera's move to a rail's or a fixed place's camera is timed by the
// frame's milliseconds times 30, the camera's own share and its pace (this
// function's result), truncated each frame: 0.6 of a frame's length as a rule,
// so 1 ms of 1.8 at 333 frames a second and nothing at all at 1,000. The pace
// goes back as the one whose product truncates to the time with its remainder.
uint32_t blended_camera = 0, blend_of = 0;
float blend_rest = 0.0f;
void hit_and_run_camera_blend(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t from = rt::ld32(m, c.esp, 0);
    blended_camera = from == hit_and_run::kFixedCameraPaceReturn || from == hit_and_run_usa::kFixedCameraPaceReturn ? c.ecx : 0;
}
void hit_and_run_camera_blended(rt::Context& c) {
    if (!blended_camera || hit_and_run_frame_part() == 1.0f) return;
    const rt::Mem m{c.mem, c.mem_size};
    if (blend_of != blended_camera) blend_of = blended_camera, blend_rest = 0.0f;
    const float share = f32(m, c.esp + 0x0C) * float(int32_t(rt::ld32(m, c.esp + 0x38, 0)));
    double& pace = c.st[c.ftop & 7];
    if (share > 0.0f && pace > 0.0) pace = (whole_ms(share * float(pace), blend_rest) + 0.5f) / share;
}

// A rail camera out of the player's reach goes a quarter of a stretch of its
// rail towards the player each frame: from the rail's start, where a camera
// begins, it came along four times as fast at 240 frames a second.
constexpr uint32_t kRailStride = 0x344;
void hit_and_run_rail_step(rt::Context& c) {
    const float part = hit_and_run_frame_part();
    if (part == 1.0f) return;
    const rt::Mem m{c.mem, c.mem_size};
    rail.lend(m, 0, c.ecx + kRailStride, f32(m, c.ecx + kRailStride) * part);
}

// The cheat that makes cars jump pushes the car up (by the argument, how far
// the horn's button is down) each frame until all its wheels are off the
// ground: shorter frames got in more pushes, and a jump far higher. Each car
// (the function's `this`) by itself: the bonus game's players can jump at once.
void hit_and_run_cheat_jump(rt::Context& c) {
    static std::unordered_map<uint32_t, FrameApart> pushes;
    if (hit_and_run_frame_part() != 1.0f && !pushes[c.ecx].due(hit_and_run_seconds())) rt::st32(rt::Mem{c.mem, c.mem_size}, c.esp + 4, 0, 0);
}

// While the player's horn sounds, each car near it has one chance in ten each
// frame to answer. The event is the first argument; 0 is none of the traffic's.
constexpr uint32_t kHornEvent = 0xE7;
void hit_and_run_traffic_event(rt::Context& c) {
    static FrameApart rolls;
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp + 4, 0) != kHornEvent || hit_and_run_frame_part() == 1.0f) return;
    if (!rolls.due(hit_and_run_seconds())) rt::st32(m, c.esp + 4, 0, 0);
}

// The street's people: one is tried for on one frame and one too far away
// taken off on the next, so a street filled, and changed, four times as fast
// at 240 frames a second. The frames between the console's have the turn of
// adding one (`turn` is not 0 before it) with none left to add (+0xF4), and
// the turn stays where it was. Their fading in goes on.
constexpr uint32_t kPeopleToAdd = 0xF4;
struct Street {
    uint32_t people = 0, to_add = 0, turn = 0;
    uint8_t was = 0;
} street;
void hit_and_run_pedestrians(rt::Context& c, uint32_t turn) {
    static FrameShare share;
    street.people = 0;
    if (hit_and_run_frame_part() == 1.0f || share.due(frames_shown(), hit_and_run_seconds())) return;
    const rt::Mem m{c.mem, c.mem_size};
    street = {c.ecx, rt::ld32(m, c.ecx + kPeopleToAdd, 0), turn, uint8_t(rt::ld8(m, turn, 0))};
    rt::st32(m, c.ecx + kPeopleToAdd, 0, 0);
    rt::st8(m, turn, 1, 0);
}
void hit_and_run_pedestrians_end(rt::Context& c) {
    if (!street.people) return;
    const rt::Mem m{c.mem, c.mem_size};
    rt::st32(m, street.people + kPeopleToAdd, street.to_add, 0);
    rt::st8(m, street.turn, street.was, 0);
    street.people = 0;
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

// The state object's cheats and the controllers that typed a driver's
// (road_rage_extras.hpp). The game's states are at 0x206918, the one it is in
// at +0x2C, a bit each: 0x8000 (the legal screens, 0x92FE0) and 0x2000 come
// before 2, the films at the start; then 4, the title, and the rest of 0x13FC. Its switch for a start without them
// (0x2067EE, which nothing on the disc turns on) has their screen go to the
// title at its first look (0x91534); it is let go of once the title has been
// up for a while, as the films' end (0x91090) and the front end's own films ask it too.
constexpr uint32_t kCheats = 0x207B8C, kTypedBy = 0x207B90, kGameState = 0x206944, kNoFilms = 0x2067EE, kFilmsState = 2, kPlayStates = 0x13FC;

void road_rage_extras(rt::Context& c) {
    static uint32_t our_cheats = 0;  // the bits that came from here
    static uint32_t looks_past_films = 0;
    static const uint8_t* memory = nullptr;
    if (std::exchange(memory, c.mem) != c.mem) our_cheats = 0, looks_past_films = 0;  // (the tests' next game)
    const auto* settings = d3d_config().settings;
    if (!settings) return;
    const rt::Mem m{c.mem, c.mem_size};
    const size_t car = size_t(settings->hidden_car);
    const uint32_t car_bit = car < extras::kHiddenCars.size() ? extras::kHiddenCars[car] : 0;
    const uint32_t wanted = extras::cheat_bits(settings->cheats) | car_bit;
    const uint32_t before = rt::ld32(m, kCheats, 0), were = our_cheats, now = extras::with_cheats(before, wanted, our_cheats);
    if (now != before) rt::st32(m, kCheats, now, 0);
    for (const uint32_t bit : extras::kHiddenCars) {
        if (!bit) continue;
        const uint32_t by = kTypedBy + 4 * uint32_t(std::countr_zero(bit));
        if (our_cheats & bit) {
            if (rt::ld32(m, by, 0) != 0) rt::st32(m, by, 0, 0);  // player 1's
        } else if (were & bit) {
            rt::st32(m, by, extras::kNobody, 0);
        }
    }
    constexpr uint32_t kFilmsEnded = 60;
    if (looks_past_films > kFilmsEnded) return;
    const uint32_t state = rt::ld32(m, kGameState, 0);
    if (state & kPlayStates) {
        if (++looks_past_films > kFilmsEnded) rt::st8(m, kNoFilms, 0, 0);
    } else if (state != kFilmsState) rt::st8(m, kNoFilms, settings->opening_films ? 0 : 1, 0);  // (not once they play: their screen is made by it)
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
        case hit_and_run::kParticlesMove:
        case hit_and_run_usa::kParticlesMove: return host::hit_and_run_particles_moved(c);
        case hit_and_run::kCoinPull:
        case hit_and_run_usa::kCoinPull: return host::hit_and_run_coin_pulled(c);
        case hit_and_run::kEngineRevs:
        case hit_and_run_usa::kEngineRevs: return host::engine.take_back({c.mem, c.mem_size});
        case hit_and_run::kCarDrawn:
        case hit_and_run_usa::kCarDrawn: return host::hit_and_run_car_drawn_end(c);
        case hit_and_run::kReversing:
        case hit_and_run_usa::kReversing: return host::hit_and_run_reversing(c);
        case hit_and_run::kLensFlareDrawn:
        case hit_and_run_usa::kLensFlareDrawn: return host::hit_and_run_flare_drawn(c);
        case hit_and_run::kJumpMove:
        case hit_and_run_usa::kJumpMove: return host::hit_and_run_jumped(c);
        case hit_and_run::kFixedCameraPace:
        case hit_and_run_usa::kFixedCameraPace: return host::hit_and_run_camera_blended(c);
        case hit_and_run_usa::kSoundVolume: return host::hit_and_run_sound_volume_set(c);
        case hit_and_run::kSkidHeard:
        case hit_and_run_usa::kSkidHeard: return host::hit_and_run_skid_heard(c);
        case hit_and_run::kClipServiced:
        case hit_and_run_usa::kClipServiced:
        case hit_and_run::kStreamServiced: return host::hit_and_run_sound_faded(c);
        case hit_and_run::kSoundVolume: return host::sound_volume_asked ? host::hit_and_run_sound_volume_set(c) : host::hit_and_run_sound_faded(c);
        case hit_and_run::kRailStep:
        case hit_and_run_usa::kRailStep: return host::rail.take_back({c.mem, c.mem_size});
        case hit_and_run::kTurnMade:
        case hit_and_run_usa::kTurnMade: return host::hit_and_run_turn_end(c);
        case hit_and_run::kPedestrians:
        case hit_and_run_usa::kPedestrians: return host::hit_and_run_pedestrians_end(c);
        case hit_and_run::kPropRest:
        case hit_and_run_usa::kPropRest:
        case hit_and_run::kCarRest:
        case hit_and_run_usa::kCarRest:
        case hit_and_run::kCarParked:
        case hit_and_run_usa::kCarParked:
        case hit_and_run::kCarFrame:
        case hit_and_run_usa::kCarFrame: return host::rest.take_back({c.mem, c.mem_size});
        case crash_tag_team_racing::kSwitchToFiber:
        case scarface::kSwitchToFiber: return host::guest_fibers::after_switch(c, fn);
        case road_rage_e3::kCameraBoundsVisibility:
        case road_rage_e3::kCameraPointVisibility:
        case road_rage_e3::kCameraApply: return host::road_rage_distance_end(c);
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
    static const uint32_t knocked_slowed = host::find_build_address("knocked objects slowed");
    if (fn == knocked_slowed) return host::knocked_slowed(c);
    static const uint32_t body_turn = host::find_build_address("body turn");
    if (fn == body_turn) return host::body_turned(c);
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
        case hit_and_run::kFrameUpdate: return host::hit_and_run_frame(c, hit_and_run::kJointLoss);
        case hit_and_run_usa::kFrameUpdate: return host::hit_and_run_frame(c, hit_and_run_usa::kJointLoss);
        case hit_and_run::kParticlesMove:
        case hit_and_run_usa::kParticlesMove: return host::hit_and_run_particles(c);
        case hit_and_run::kSparks: return host::hit_and_run_sparks(c, hit_and_run::kWheelSparksReturn);
        case hit_and_run_usa::kSparks: return host::hit_and_run_sparks(c, hit_and_run_usa::kWheelSparksReturn);
        case hit_and_run::kCoinPull: return host::hit_and_run_coin_pull(c, hit_and_run::kCoinPullGlint);
        case hit_and_run_usa::kCoinPull: return host::hit_and_run_coin_pull(c, hit_and_run_usa::kCoinPullGlint);
        case hit_and_run::kCoinThrown: return host::hit_and_run_coin_thrown(c, hit_and_run::kCoinPullGlint);
        case hit_and_run_usa::kCoinThrown: return host::hit_and_run_coin_thrown(c, hit_and_run_usa::kCoinPullGlint);
        case hit_and_run::kCoinsDrawn: return host::hit_and_run_coins_drawn(c, hit_and_run::kCoinDrawnGlint);
        case hit_and_run_usa::kCoinsDrawn: return host::hit_and_run_coins_drawn(c, hit_and_run_usa::kCoinDrawnGlint);
        case hit_and_run::kCarKnock:
        case hit_and_run_usa::kCarKnock: return host::hit_and_run_car_knock(c);
        case hit_and_run::kEngineRevs:
        case hit_and_run_usa::kEngineRevs: return host::hit_and_run_engine_revs(c);
        case hit_and_run::kCarDrawn:
        case hit_and_run_usa::kCarDrawn: return host::hit_and_run_car_drawn(c);
        case hit_and_run::kReversing:
        case hit_and_run_usa::kReversing: return host::hit_and_run_keep(c, host::kReversed);
        case hit_and_run::kLensFlareDrawn:
        case hit_and_run_usa::kLensFlareDrawn: return host::hit_and_run_keep(c, host::kFlareShown);
        case hit_and_run::kJumpMove:
        case hit_and_run_usa::kJumpMove: return host::hit_and_run_jump(c);
        case hit_and_run::kFixedCameraPace:
        case hit_and_run_usa::kFixedCameraPace: return host::hit_and_run_camera_blend(c);
        case hit_and_run_usa::kSoundVolume: return host::hit_and_run_sound_volume(c);
        case hit_and_run::kSkidHeard:
        case hit_and_run_usa::kSkidHeard: host::skid_heard_car = c.ecx; return;
        case hit_and_run::kClipServiced:
        case hit_and_run_usa::kClipServiced:
        case hit_and_run::kStreamServiced: return host::hit_and_run_sound_serviced(c);
        case hit_and_run::kSoundVolume:
            host::sound_volume_asked = rt::ld32(rt::Mem{c.mem, c.mem_size}, c.esp, 0) == hit_and_run::kSoundVolumeReturn;
            return host::sound_volume_asked ? host::hit_and_run_sound_volume(c) : host::hit_and_run_sound_serviced(c);
        case hit_and_run::kRailStep:
        case hit_and_run_usa::kRailStep: return host::hit_and_run_rail_step(c);
        case hit_and_run::kCheatJump:
        case hit_and_run_usa::kCheatJump: return host::hit_and_run_cheat_jump(c);
        case hit_and_run::kTrafficEvent:
        case hit_and_run_usa::kTrafficEvent: return host::hit_and_run_traffic_event(c);
        case hit_and_run::kTurnMade:
        case hit_and_run_usa::kTurnMade: return host::hit_and_run_turn(c);
        case hit_and_run::kPedestrians: return host::hit_and_run_pedestrians(c, hit_and_run::kPedestriansTurn);
        case hit_and_run_usa::kPedestrians: return host::hit_and_run_pedestrians(c, hit_and_run_usa::kPedestriansTurn);
        case hit_and_run::kPropRest:
        case hit_and_run_usa::kPropRest:
        case hit_and_run::kCarRest:
        case hit_and_run_usa::kCarRest:
        case hit_and_run::kCarParked:
        case hit_and_run_usa::kCarParked:
        case hit_and_run::kCarFrame:
        case hit_and_run_usa::kCarFrame: return host::hit_and_run_rest(c);
        case dark_summit::kOpeningScreenUpdate: return host::yield_for_dark_summit_opening(c);
        case road_rage_e3::kCameraSetFov: return host::projection_built(c);
        case road_rage_e3::kCameraBoundsVisibility:
        case road_rage_e3::kCameraPointVisibility:
        case road_rage_e3::kCameraApply: return host::road_rage_distance_begin(c);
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
    static const uint32_t save_signature = host::find_build_address("save signature");
    if (fn == save_signature) return host::save_signature(c);
    static const uint32_t skid_mark = host::find_build_address("skid mark");
    if (fn == skid_mark) return host::skid_mark(c);
    static const uint32_t driver_bob = host::find_build_address("driver bob");
    static const uint32_t passenger_bob = host::find_build_address("passenger bob");
    if (fn == driver_bob) return host::seat_bob(c, host::kDriverRest, host::kDriverWas);
    if (fn == passenger_bob) return host::seat_bob(c, host::kPassengerRest, host::kPassengerWas);
    static const uint32_t traffic_follow = host::find_build_address("traffic follow");
    if (fn == traffic_follow) return host::traffic_follow(c);
    static const uint32_t particle_emission = host::find_build_address("particle emission");
    if (fn == particle_emission) return host::particle_emission(c);
    static const uint32_t knocked_objects = host::find_build_address("knocked objects");
    if (fn == knocked_objects) return host::knocked_slowing(c);
    static const uint32_t rest_speed = host::find_build_address("knocked object speed");
    if (fn == rest_speed) return host::rest_speed(c);
    static const uint32_t object_ground = host::find_build_address("object ground");
    if (fn == object_ground) return host::object_ground(c);
    static const uint32_t arrow_aim = host::find_build_address("arrow aim");
    if (fn == arrow_aim) return host::arrow_aim(c);
    static const uint32_t camera_spring = host::find_build_address("camera spring");
    if (fn == camera_spring) return host::camera_spring(c);
    if (host::is_road_rage_distance_hook(fn)) return host::road_rage_distance_begin(c);
    if (fn == set_fov) return host::projection_built(c);  // the cameras' SetFOV
    if (fn == tick_count) {
        static const bool release = host::find_build_address("holiday costume") != 0;
        if (release) host::road_rage_extras(c);
        return host::sched::refresh_tick_count();
    }  // XAPI's GetTickCount, the game's frame clock
    trap(fn, "a function marked before_entry that has no hook (host/game_hooks.cpp)");
}

}  // namespace qilin::rt
