// Controllers, through SDL3's gamepad API, as the Xbox's four controller
// ports. Any controller SDL knows (Xbox, PlayStation, Switch, generic, over
// USB or Bluetooth) is read through its standard layout and mapped onto the
// Xbox controller's: the face buttons, Black and White on the shoulder
// buttons, the triggers, both sticks and the d-pad.
//
// On Windows, when SDL lists no gamepad, Windows' own XInput is read
// directly instead (its four slots as the four ports), so an Xbox-compatible
// controller works whatever SDL makes of it.
//
// Controllers take the lowest free port as they connect, and keep it until
// they're removed. The keyboard also drives port 1 (index 0): merged with
// the controller there, and on its own when no controller is connected, so
// the game can be played without one. The settings can give it to another
// port, for two players sharing one controller and the keyboard: it is that
// port's controller for as long as port 1 has a real one (without, port 1
// would have nothing to play or work the game's menus with).
//
// While the game's window lacks the keyboard focus the controllers read as
// idle and their motors rest: a pad used in another program would otherwise
// play the game too (SDL reports controllers in the background, which
// hot-plugging needs). A run with no window never loses the focus.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "phone_motor.hpp"
#include "quick_presses.hpp"
#include "settings.hpp"

union SDL_Event;
struct SDL_Gamepad;
struct SDL_Sensor;

namespace qilin::platform {

// One port's state, in the Xbox's terms (XINPUT_GAMEPAD).
struct PadState {
    bool connected = false;
    uint16_t buttons = 0;        // XINPUT_GAMEPAD_DPAD_UP 0x1, DOWN 0x2, LEFT 0x4, RIGHT 0x8, START 0x10, BACK 0x20,
                                 // LEFT_THUMB 0x40, RIGHT_THUMB 0x80
    uint8_t analog[8] = {};      // A, B, X, Y, BLACK, WHITE, LEFT_TRIGGER, RIGHT_TRIGGER: 0 (released) to 255
    int16_t thumbs[4] = {};      // left x, left y, right x, right y; y is positive up
    uint8_t extras = 0;          // bit n: the controller's own button kExtraPaddle1 + n (settings.hpp); never the game's
    bool operator==(const PadState&) const = default;
};

enum PadButton : uint16_t {
    kPadUp = 0x1, kPadDown = 0x2, kPadLeft = 0x4, kPadRight = 0x8, kPadStart = 0x10, kPadBack = 0x20,
    kPadLeftThumb = 0x40, kPadRightThumb = 0x80,
};
enum PadAnalog : uint8_t { kPadA, kPadB, kPadX, kPadY, kPadBlack, kPadWhite, kPadLeftTrigger, kPadRightTrigger };

// A control one press holds and the next lets go.
class Latch {
public:
    bool held(bool pressed, bool active) {
        if (!active) on_ = false;
        else if (pressed && !was_) on_ = !on_;
        was_ = pressed;
        return active ? on_ : pressed;
    }

private:
    bool was_ = false, on_ = false;
};

// How far to a side a controller leaned that way steers: `side` is how much of
// gravity (`whole`) its right side has, less than none as it goes down. Two
// degrees either way are the hands' own.
int16_t tilt_steer(float side, float whole, uint32_t full_degrees);
// How much of gravity the right side of the screen has, for a phone's sensor
// (`top`: along its own top) held with its right side up or its left.
float phone_side(float top, bool right_up);

// A stick pushed by a key: over `full_ms` to its end, back twice as fast, and
// to the other side from the middle. A key is all or nothing, and steered a
// car as far as it goes at each tap.
class SteadyTurn {
public:
    int16_t turned(int16_t target, uint32_t full_ms, uint64_t now);

private:
    float value_ = 0;
    uint64_t at_ = 0;
};

class Input {
public:
    static constexpr uint32_t kPorts = 4;

    // Starts SDL's gamepad support. False (with a message printed) if it
    // can't; the ports then have the keyboard only.
    Input() = default;
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    bool start();
    ~Input();

    // Mappings for controllers SDL doesn't know, from a file in SDL's
    // gamecontrollerdb.txt form (the data folder's): how many it took for
    // this system, or -1 when there is no such file or it can't be read.
    // A joystick already connected that it makes a gamepad is taken at once.
    int add_mappings(const std::filesystem::path& file);
    void on_event(const SDL_Event& e);  // connections, removals and the window's focus; the window forwards relevant events

    PadState state(uint32_t port) const;  // as of the last events handled
    // A controller SDL doesn't list, read through Windows' XInput directly:
    // its state as it is (the Xbox layout, before the settings' layout and
    // dead zone), for the settings menu, which otherwise sees only SDL's
    // events. False when there is none (always, off Windows).
    bool direct_pad(uint32_t port, PadState* out) const;
    bool has_controller(uint32_t port) const;  // a real one, not the keyboard
    uint32_t connected_ports() const;     // bit n: port n has a controller (or the keyboard)
    // A stable identity until the device leaves the port, or zero when absent.
    // Port 1 is always the virtual keyboard and controller combination.
    uint64_t connection_id(uint32_t port) const;
    // The port (from 0) SDL's gamepad `id` plays, or -1: a fifth controller
    // waits for one to be let go.
    int port_of(uint32_t id) const;

    // Rumble, the two motors' speeds from 0 to 65535 (the Xbox's left motor
    // is the low-frequency one). Lasts until changed: kept while the motors
    // rest (rumble off, the window without the focus, the game paused under
    // the settings menu) and taken up again after.
    void rumble(uint32_t port, uint16_t left, uint16_t right);
    void set_rumble(bool on);
    // The settings' rumble strength (0-100 percent of what the game asks
    // for) and stick dead zone (stick_dead_zone, 0-50 percent).
    void set_rumble_strength(uint32_t percent);
    void set_stick_deadzone(uint32_t percent);
    void set_stick_sensitivity(uint32_t percent);  // stick_response, 50-200
    void set_trigger_deadzone(uint32_t percent);   // trigger_dead_zone, 0-50
    // Steering by leaning the controller to a side, or the phone while none is
    // connected: how many degrees steer all the way, 0: not at all. Only while
    // `racing` (steering_wanted): in a menu it would move the choice.
    void set_tilt_steering(uint32_t degrees);
    void steering_wanted(bool racing) { racing_.store(racing, std::memory_order_relaxed); }
    // The gas that stays down: a press of A (1) or the right trigger (2) holds it, the next lets it go; 0: off. While racing alone.
    void set_gas_latch(uint32_t which) { gas_latch_ = which; }
    // Two players at one keyboard: the arrows and the keys beside them are
    // controller 2 (kSecondKeys), and no longer the first player's.
    void set_second_keys(bool on);
    bool second_keys() const { return second_keys_ && keyboard_port() == 0; }
    void set_keyboard_steering(uint32_t ms);       // how long the left stick's keys take to push it fully; 0: at once
    // The controller that plays port 1 from now on, and the one it had takes
    // its port: for two players who sat down the wrong way round, or a
    // pad that is no player's first in line. False if it plays already or has no port.
    bool make_first(uint32_t port);
    // The same for SDL's gamepad `id`, one that waits for a port too (past the fourth): the one that played port 1 waits in its place.
    bool make_first_id(uint32_t id);
    // The A, B, X and Y of a controller with Nintendo's letters by what is printed on them, not by where they are (face_letters.hpp).
    void set_face_letters(bool on) { face_letters_ = on; }
    bool letters_of(::SDL_Gamepad* pad) const;
    // Joysticks SDL has no layout for, connected now, and one of them given the usual one (joystick_mapping), kept in the
    // player's gamecontrollerdb.txt (`file`) for the next start. False: SDL took no layout for it.
    struct UnknownPad {
        uint32_t id = 0;
        std::string name;
    };
    std::vector<UnknownPad> unknown_pads() const;
    bool use_unknown(uint32_t id, const std::filesystem::path& file);
    // The port (from 0) the keyboard plays while port 1 has a controller.
    void set_keyboard_port(uint32_t port) { keyboard_port_ = port < kPorts ? port : 0; }
    uint32_t keyboard_port() const;  // the one it plays now
    // Every controller's motors run for a moment at the settings' strength,
    // paused or not: how strong that is, felt from the settings menu.
    // keep_rumbling ends it.
    void try_rumble();
    // One's alone: which of several it is, felt in the hand.
    void try_rumble(uint32_t port);
    // Linux: controllers connected as it started that this account may not
    // read, by name (SDL lists none of them): for the menu, too.
    const std::vector<std::string>& refused_pads() const { return refused_pads_; }
    bool focused() const { return focused_; }  // the window has the keyboard focus (always, with no window)
    // The motors stopped and what the game asked for forgotten (the end):
    // they start again when the game sets them.
    void stop_rumble();
    // The motors rest while paused (the settings menu up, the app in the
    // background) and take up what the game last asked for after; each
    // pause_rumble(true) is undone by a pause_rumble(false).
    void pause_rumble(bool paused);
    // Called every frame or so: SDL ends a rumble after about 65 s whatever
    // it's asked, so one the game set once and left (as XInput's motors run
    // until changed) is asked for again before then.
    void keep_rumbling();
    // What the game may see of a controller's Back and Start (kBack 1, kStart
    // 2: ui/menu_shortcut.hpp), `physical` as they are held now, `id` SDL's of
    // it, or kDirectId + port for one read through Windows' XInput directly.
    // Set by the settings menu before the game runs; called on the game's thread.
    static constexpr uint32_t kDirectId = 0xFFFFFFF0u;  // apart from SDL's joystick ids (counted up from 1)
    using ChordFilter = std::function<unsigned(uint32_t id, unsigned physical)>;
    void set_chord_filter(ChordFilter filter) { chord_filter_ = std::move(filter); }
    // Every port's buttons and triggers read as let go until each is (the
    // settings menu just closed by a press: Start, or A on Close, was the
    // game's too as it resumed, and paused it or chose in its menus). The
    // sticks are read as they are.
    void hold_until_released();
    // The keyboard's keys for each control (SDL's key names).
    void set_keys(const std::vector<std::string> (&names)[kControlCount]);
    // The controllers' button for each control (Settings::pad), on every port.
    void set_pad(const PadMap& map) { pad_ = map; }
    // The controller drawn on the screen (touch_controls.hpp), as the fingers
    // hold it: player 1's, with controller 1 and the keyboard. Its buttons
    // are named on it, so the controllers' own mapping isn't applied; the
    // stick sensitivity is.
    void set_touch(const PadState& s);
    // The phone's own motor plays controller 1's rumble while none is connected (Android).
    void set_phone_rumble(bool on);
    void touch_tick() { motor_.tick(); }  // under a button pressed on the screen

private:
    struct Port {
        uint32_t id = 0;  // SDL_JoystickID, 0 for none
        ::SDL_Gamepad* pad = nullptr;
        uint16_t left = 0, right = 0;  // rumble asked for
        uint16_t sent_left = 0, sent_right = 0;  // the motors as last set (SDL)
        uint64_t sent_at = 0;                    // when, in SDL's milliseconds (0: resting)
    };
    std::array<Port, kPorts> ports_{};
    bool started_ = false;
    bool rumble_on_ = true;
    uint32_t rumble_paused_ = 0;  // pause_rumble(true)s not yet undone (the menu, and the app away, can overlap)
    mutable std::array<std::atomic<uint32_t>, kPorts> wait_release_{};  // hold_until_released: the controls not let go since (PadButton's bits, PadAnalog's above them)
    void apply_rumble(uint32_t port, bool again = false);  // the motors to what's asked (now resting or not)
    bool focused_ = true;  // the window has the keyboard focus (true with no window)
    uint32_t rumble_strength_ = 100, stick_deadzone_ = 0, stick_sensitivity_ = 100, trigger_deadzone_ = 0, keyboard_steering_ = 0;
    bool face_letters_ = false;
    mutable SteadyTurn steering_, second_steering_;  // (under quick_mutex_)
    void steer_gently(PadState* keys, SteadyTurn* turn) const;
    uint32_t tilt_degrees_ = 0, gas_latch_ = 0;
    mutable std::array<Latch, kPorts> latches_{};  // (under quick_mutex_)
    std::atomic<bool> racing_{false};
    ::SDL_Sensor* lean_ = nullptr;  // the phone's own
    struct Lean {
        float side = 0, whole = 0;  // (whole 0: none yet)
        uint64_t at = 0;
    };
    mutable std::array<Lean, kPorts> leans_{};  // (under quick_mutex_)
    int16_t tilt(uint32_t port) const;
    void sense_tilt(::SDL_Gamepad* pad) const;
    uint32_t keyboard_port_ = 0;
    int try_port_ = -1;       // the one tried, or every one
    uint64_t try_until_ = 0;  // try_rumble's end, in SDL's milliseconds (0: none under way)
    ChordFilter chord_filter_;
    // Presses too short for the game to see (quick_presses.hpp): the
    // controllers' by control, the keyboard's by scancode.
    mutable std::mutex quick_mutex_;
    mutable std::array<QuickPresses<kPadInputCount>, kPorts> quick_pads_{};
    mutable QuickPresses<512> quick_keys_, quick_second_;  // (the second: for the other player at the keyboard, who looks at other times)
    void quick_press(const SDL_Event& e);
    void drop_quick();
    void add_quick(uint32_t port, PadState& s) const;
    std::vector<uint32_t> mapped_wheels_;  // steering wheels given a layout this run (wheel.hpp): each once
    bool map_wheel(uint32_t id);
    std::array<std::vector<int>, kControlCount> keys_;  // SDL scancodes
    bool second_keys_ = false;
    std::array<std::vector<int>, kControlCount> first_, second_;  // the keys of each with second_keys_
    void share_keys();
    PadMap pad_ = default_pad_map();
    mutable std::mutex touch_mutex_;  // (on iPadOS the events' thread isn't the game's)
    PadState touch_;
    PhoneMotor motor_;
    bool phone_rumble_ = false;
    std::vector<uint32_t> unused_;  // controllers past the fourth, already said so in the log
    std::vector<uint32_t> unknown_;  // joysticks without a gamepad mapping, already said so in the log
    mutable std::array<std::atomic<uint16_t>, kPorts> pad_held_{};  // each port's remapped buttons last read (remap_pad's held)
    mutable std::atomic<bool> alt_enter_{false};  // Enter went down with Alt (the full screen's) and isn't let go yet
    void say_unknown(uint32_t id);
    std::vector<std::string> refused_pads_;
    void attach(uint32_t id);
    void detach(uint32_t id);
    bool any_sdl_pad() const;  // a gamepad is open through SDL (Windows' XInput is read directly only when none is)
};

// The mouse's buttons as keys: their names in the settings file, by SDL's
// number less 1, and the numbers they have here, past SDL's scancodes.
inline constexpr std::array<const char*, 5> kMouseKeys = {"Mouse left", "Mouse middle", "Mouse right", "Mouse back", "Mouse forward"};
inline constexpr int kMouseKeyBase = 512;
// A key's number by its name (SDL's scancode, or a mouse button's), 0 for none of that name.
int key_number(const std::string& name);

// A key held as if on the keyboard (a test run's script presses the game's
// keys this way): `name` is SDL's name for it ("Return", "Space", "W",
// "Keypad 4"). False if SDL knows no such key.
bool hold_key(const std::string& name, bool down);

// A controller's state with its controls moved as `map` has them: control c
// reads the controller's own control map[c] (none: idle). A button pressed
// by a stick direction or trigger needs it pushed a quarter of the way, and
// is let go below three sixteenths (`held`: the buttons pressed at the last
// read), so one resting at the line doesn't chatter; a stick direction or
// trigger pressed by a button is pushed fully.
PadState remap_pad(const PadState& raw, const PadMap& map, uint16_t held = 0);
// A controller's state as the controls it presses (bit c: Control c): a
// button, a stick pushed most of the way one way, an analog button or
// trigger pressed most of the way. What the settings menu binds.
uint32_t pressed_controls(const PadState& s);

// A stick's dead zone, round: within `percent` (0-50) of its travel from
// the centre it reads as the centre; beyond, the rest of its travel is
// stretched over the whole range, so a stick pushed fully still reads fully.
void stick_dead_zone(int16_t* x, int16_t* y, uint32_t percent);
// A trigger's (0-255), the same way.
uint8_t trigger_dead_zone(uint8_t v, uint32_t percent);

// How fast a stick answers: 100 percent as it is, 200 much sooner (a push a
// quarter of the way reads as half), 50 later (half reads as a quarter), for
// finer steering. The centre and a full push stay what they are, and so does
// the direction.
void stick_response(int16_t* x, int16_t* y, uint32_t percent);

}  // namespace qilin::platform
