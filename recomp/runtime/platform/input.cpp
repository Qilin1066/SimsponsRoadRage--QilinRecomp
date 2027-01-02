#include "input.hpp"

#include "face_letters.hpp"
#include "file_store.hpp"
#include "log.hpp"
#include "wheel.hpp"

#include <cmath>
#include <SDL3/SDL.h>

#include <algorithm>
#include <bitset>
#include <utility>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <set>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include <cerrno>
#include <unistd.h>

#include "linux_pads.hpp"
#endif

namespace qilin::platform {
namespace {

#ifdef _WIN32
// Windows' own XInput, read directly: the fallback for an Xbox-compatible
// controller that SDL doesn't list (seen in the field: Windows had the
// controller, SDL reported none for the whole run). Loaded at run time,
// so nothing links against it; its structures as xinput.h has them. Only
// used while SDL has no gamepad open, so a controller is never read twice.
struct XiGamepad {
    WORD buttons;
    BYTE left_trigger, right_trigger;
    SHORT lx, ly, rx, ry;
};
struct XiState {
    DWORD packet;
    XiGamepad pad;
};
struct XiVibration {
    WORD left, right;
};
struct XInputApi {
    DWORD(WINAPI* get_state)(DWORD, XiState*) = nullptr;
    DWORD(WINAPI* set_state)(DWORD, XiVibration*) = nullptr;
    bool present[4] = {};
    XiVibration sent[4] = {};
    bool sent_any[4] = {};  // `sent` is what the slot's motors have (not after a new connection)
    std::chrono::steady_clock::time_point checked[4] = {};
    bool said[4] = {};
    XInputApi() {
        for (const char* dll : {"XInput1_4.dll", "XInput1_3.dll", "XInput9_1_0.dll"}) {
            const HMODULE lib = LoadLibraryExA(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!lib) continue;
            get_state = reinterpret_cast<DWORD(WINAPI*)(DWORD, XiState*)>(reinterpret_cast<void*>(GetProcAddress(lib, "XInputGetState")));
            set_state = reinterpret_cast<DWORD(WINAPI*)(DWORD, XiVibration*)>(reinterpret_cast<void*>(GetProcAddress(lib, "XInputSetState")));
            if (get_state) break;
            set_state = nullptr;
            FreeLibrary(lib);
        }
    }
    // The slot's state, or false with nothing there. An empty slot costs a
    // device scan to ask about, so it's asked once a second.
    bool read(uint32_t slot, XiState* out) {
        if (!get_state || slot >= 4) return false;
        const auto now = std::chrono::steady_clock::now();
        if (!present[slot] && now - checked[slot] < std::chrono::seconds(1)) return false;
        checked[slot] = now;
        const bool was = present[slot];
        present[slot] = get_state(slot, out) == ERROR_SUCCESS;
        if (present[slot] != was) sent_any[slot] = false;  // (a controller plugged in has its motors at rest)
        if (present[slot] && !said[slot]) {
            said[slot] = true;
            qilin::log_out("qilin_run: controller %u: Windows' XInput slot %u, read directly (SDL didn't list it)\n", slot + 1, slot + 1);
        } else if (was && !present[slot]) {
            said[slot] = false;
            qilin::log_out("qilin_run: controller %u removed\n", slot + 1);
        }
        return present[slot];
    }

    bool vibrate(uint32_t slot, uint16_t left, uint16_t right) {
        if (!set_state || slot >= 4) return false;
        XiState state{};
        if (!present[slot] && !read(slot, &state)) return false;
        // The game sets its motors every frame: only a change is a command
        // to the controller (each one a report over the air for a wireless pad).
        if (sent_any[slot] && sent[slot].left == left && sent[slot].right == right) return true;
        XiVibration vibration{left, right};
        const DWORD result = set_state(slot, &vibration);
        if (result == ERROR_DEVICE_NOT_CONNECTED) present[slot] = false;
        sent[slot] = vibration;
        sent_any[slot] = result == ERROR_SUCCESS;
        return result == ERROR_SUCCESS;
    }

    void stop_rumble() {
        if (!set_state) return;
        XiVibration zero{};
        for (uint32_t slot = 0; slot < 4; ++slot)
            if (present[slot]) set_state(slot, &zero), sent_any[slot] = false;
    }
};
XInputApi& xinput() {
    static XInputApi api;
    return api;
}

// Windows' XInput slot `port` as the Xbox controller reads it, or false with
// nothing there. Its buttons' low byte and its sticks are the Xbox
// controller's own layout (y positive up); the shoulders are White and
// Black, as SDL's are read.
bool xinput_pad(uint32_t port, PadState& s) {
    XiState xi{};
    if (!xinput().read(port, &xi)) return false;
    s = PadState{};
    s.connected = true;
    s.buttons = uint16_t(xi.pad.buttons & 0xFF);
    auto digital = [&](PadAnalog a, uint32_t bit) { s.analog[a] = (xi.pad.buttons & bit) ? 255 : 0; };
    digital(kPadA, 0x1000);
    digital(kPadB, 0x2000);
    digital(kPadX, 0x4000);
    digital(kPadY, 0x8000);
    digital(kPadWhite, 0x0100);
    digital(kPadBlack, 0x0200);
    s.analog[kPadLeftTrigger] = xi.pad.left_trigger;
    s.analog[kPadRightTrigger] = xi.pad.right_trigger;
    s.thumbs[0] = xi.pad.lx, s.thumbs[1] = xi.pad.ly, s.thumbs[2] = xi.pad.rx, s.thumbs[3] = xi.pad.ry;
    return true;
}
#endif

// The buttons only some controllers have. (The paddles by SDL's numbers:
// right upper, left upper, right lower, left lower.)
constexpr std::pair<uint32_t, SDL_GamepadButton> kExtras[] = {
    {kExtraPaddle1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1}, {kExtraPaddle2, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1},
    {kExtraPaddle3, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2}, {kExtraPaddle4, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2},
    {kExtraTouchpad, SDL_GAMEPAD_BUTTON_TOUCHPAD},     {kExtraMisc, SDL_GAMEPAD_BUTTON_MISC1}};

// SDL's buttons and triggers as the controls they are (not the sticks).
constexpr std::pair<uint32_t, SDL_GamepadButton> kSdlButtons[] = {
    {kCtlA, SDL_GAMEPAD_BUTTON_SOUTH}, {kCtlB, SDL_GAMEPAD_BUTTON_EAST}, {kCtlX, SDL_GAMEPAD_BUTTON_WEST}, {kCtlY, SDL_GAMEPAD_BUTTON_NORTH},
    {kCtlWhite, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {kCtlBlack, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}, {kCtlStart, SDL_GAMEPAD_BUTTON_START},
    {kCtlBack, SDL_GAMEPAD_BUTTON_BACK}, {kCtlUp, SDL_GAMEPAD_BUTTON_DPAD_UP}, {kCtlDown, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {kCtlLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {kCtlRight, SDL_GAMEPAD_BUTTON_DPAD_RIGHT}, {kCtlLeftThumb, SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {kCtlRightThumb, SDL_GAMEPAD_BUTTON_RIGHT_STICK}};
constexpr std::pair<uint32_t, uint16_t> kDigital[] = {
    {kCtlUp, kPadUp}, {kCtlDown, kPadDown}, {kCtlLeft, kPadLeft}, {kCtlRight, kPadRight}, {kCtlStart, kPadStart},
    {kCtlBack, kPadBack}, {kCtlLeftThumb, kPadLeftThumb}, {kCtlRightThumb, kPadRightThumb}};

// SDL's trigger axes run 0 to 32767; the Xbox's analog buttons 0 to 255.
uint8_t trigger(int16_t v) { return uint8_t(std::clamp(int(v), 0, 32767) * 255 / 32767); }

// SDL's stick y runs positive down, the Xbox's positive up: negated, with
// -32768 (full down in SDL's terms) becoming 32767.
int16_t flip(int16_t v) { return int16_t(v == -32768 ? 32767 : -v); }

// Two inputs on one stick axis (controller and keyboard): the larger push wins.
int16_t stronger(int16_t a, int16_t b) { return std::abs(int(a)) >= std::abs(int(b)) ? a : b; }

// Keys a test run holds (hold_key), by scancode.
std::array<bool, SDL_SCANCODE_COUNT> g_held{};

// The keyboard, as a controller, by the settings' keys (the defaults: settings.cpp's control table, and the
// players' READMEs' Controls).
// `quick`: the keys pressed and let go since the game's last look.
PadState keyboard(const std::array<std::vector<int>, kControlCount>& keys, const std::bitset<512>& quick, bool focused, std::atomic<bool>& alt_enter) {
    PadState k;
    int key_count = 0;
    const bool* key = focused ? SDL_GetKeyboardState(&key_count) : nullptr;
    const SDL_MouseButtonFlags mouse = focused ? SDL_GetMouseState(nullptr, nullptr) : SDL_MouseButtonFlags(0);
    // Alt+Enter switches full screen (window.cpp): its Enter isn't also the
    // game's Start (which paused a race as the window changed), nor is
    // Alt+Tab's Tab its Back where the system lets the game see it.
    const bool alt = key && key_count > SDL_SCANCODE_RALT && (key[SDL_SCANCODE_LALT] || key[SDL_SCANCODE_RALT]);
    // An Enter pressed with Alt stays the full screen's until it is let go:
    // Alt let go first, with Enter still down for a moment, was a press of
    // Start all the same (and paused a race as the window changed).
    const bool enter = key && key_count > SDL_SCANCODE_KP_ENTER && (key[SDL_SCANCODE_RETURN] || key[SDL_SCANCODE_KP_ENTER]);
    if (!enter) alt_enter.store(false, std::memory_order_relaxed);
    else if (alt) alt_enter.store(true, std::memory_order_relaxed);
    const bool alt_held_enter = alt_enter.load(std::memory_order_relaxed);
    auto down = [&](Control c) {
        return std::ranges::any_of(keys[c], [&](int s) {
            if (s >= kMouseKeyBase) return (mouse & SDL_BUTTON_MASK(s - kMouseKeyBase + 1)) != 0;
            if (s <= SDL_SCANCODE_UNKNOWN || s >= SDL_SCANCODE_COUNT) return false;
            const bool held = g_held[static_cast<size_t>(s)];
            if ((alt || alt_held_enter) && (s == SDL_SCANCODE_RETURN || s == SDL_SCANCODE_KP_ENTER) && !held) return false;
            if (alt && s == SDL_SCANCODE_TAB && !held) return false;
            return (key && s < key_count && (key[s] || quick[static_cast<size_t>(s)])) || g_held[static_cast<size_t>(s)];
        });
    };
    auto axis = [&](Control neg, Control pos) { return int16_t((down(pos) ? 32767 : 0) - (down(neg) ? 32767 : 0)); };
    static constexpr std::pair<Control, uint16_t> kButtons[] = {
        {kCtlUp, kPadUp}, {kCtlDown, kPadDown}, {kCtlLeft, kPadLeft}, {kCtlRight, kPadRight}, {kCtlStart, kPadStart},
        {kCtlBack, kPadBack}, {kCtlLeftThumb, kPadLeftThumb}, {kCtlRightThumb, kPadRightThumb}};
    for (const auto& [c, bit] : kButtons)
        if (down(c)) k.buttons |= bit;
    static constexpr std::pair<Control, PadAnalog> kAnalog[] = {
        {kCtlA, kPadA}, {kCtlB, kPadB}, {kCtlX, kPadX}, {kCtlY, kPadY}, {kCtlWhite, kPadWhite}, {kCtlBlack, kPadBlack},
        {kCtlLeftTrigger, kPadLeftTrigger}, {kCtlRightTrigger, kPadRightTrigger}};
    for (const auto& [c, a] : kAnalog)
        if (down(c)) k.analog[a] = 255;
    k.thumbs[0] = axis(kCtlLeftStickLeft, kCtlLeftStickRight);
    k.thumbs[1] = axis(kCtlLeftStickDown, kCtlLeftStickUp);
    k.thumbs[2] = axis(kCtlRightStickLeft, kCtlRightStickRight);
    k.thumbs[3] = axis(kCtlRightStickDown, kCtlRightStickUp);
    return k;
}

}  // namespace

bool Input::start() {
    if (started_) return true;
    // Controllers stay readable while the window is in the background, so a
    // second screen or a overlay doesn't stop the game seeing them.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        qilin::log_out("qilin_run: no controllers (SDL: %s); the keyboard is controller 1\n", SDL_GetError());
        return false;
    }
    started_ = true;
    // What SDL sees now: every joystick, and whether it knows it as a gamepad
    // (one without a mapping can't be read as a controller). Gamepads are
    // opened here rather than left to their SDL_EVENT_GAMEPAD_ADDED events,
    // so one already connected is there from the first frame; the events
    // that follow for them change nothing (attach skips a known id).
    int count = 0;
    SDL_JoystickID* sticks = SDL_GetJoysticks(&count);
    if (count == 0) qilin::log_out("qilin_run: no controllers connected (one plugged in later is picked up); the keyboard is controller 1\n");
#ifdef _WIN32
    if (count == 0) {
        // What Windows itself reports, so the log says where a controller went missing.
        uint32_t seen = 0;
        XiState st{};
        for (uint32_t slot = 0; slot < 4; ++slot) seen += xinput().read(slot, &st) ? 1 : 0;
        if (!xinput().get_state) qilin::log_out("qilin_run: Windows' XInput couldn't be loaded either\n");
        else if (!seen) qilin::log_out("qilin_run: Windows' XInput reports no controller in any of its four slots\n");
    }
#endif
    for (int k = 0; k < count; ++k) {
        if (SDL_IsGamepad(sticks[k]) || map_wheel(uint32_t(sticks[k]))) attach(uint32_t(sticks[k]));
        else say_unknown(uint32_t(sticks[k]));
    }
#if defined(__linux__) && !defined(__ANDROID__)
    // A controller the account may not read (no udev rules for it) is one
    // SDL never lists: "no controllers" with one plugged in, and no reason.
    // (Player 2's was passed over without a word while player 1's was there.)
    {
        std::vector<std::pair<uint16_t, uint16_t>> seen;
        for (int k = 0; k < count; ++k) seen.emplace_back(SDL_GetJoystickVendorForID(sticks[k]), SDL_GetJoystickProductForID(sticks[k]));
        std::string list;
        if (std::FILE* const f = std::fopen("/proc/bus/input/devices", "r")) {  // (no size to read it by)
            char part[4096];
            for (size_t got; (got = std::fread(part, 1, sizeof part, f)) > 0;) list.append(part, got);
            std::fclose(f);
        }
        refused_pads_ = unreadable_pads(listed_pads(list), seen, [](const std::string& event) { return access(("/dev/input/" + event).c_str(), R_OK) != 0 && errno == EACCES; });
        for (const std::string& name : refused_pads_)
            qilin::log_out("qilin_run: %s is connected, but this account may not read it, so it isn't used; the steam-devices package (or your "
                        "distribution's udev rules for controllers) allows it\n", name.c_str());
    }
#endif
    SDL_free(sticks);
    return true;
}

// Once a joystick: one plugged in while the game ran was passed over
// without a word, and each found at the start was announced again after it.
void Input::say_unknown(uint32_t id) {
    if (std::ranges::find(unknown_, id) != unknown_.end()) return;
    unknown_.push_back(id);
    const char* name = SDL_GetJoystickNameForID(SDL_JoystickID(id));
    qilin::log_out("qilin_run: %s isn't known to SDL as a gamepad (no mapping), so it isn't used; the settings menu's Controls page can take it, "
                "or a gamecontrollerdb.txt with its mapping in the data folder\n", name ? name : "a joystick");
}

std::vector<Input::UnknownPad> Input::unknown_pads() const {
    std::vector<UnknownPad> found;
    for (const uint32_t id : unknown_) {
        if (SDL_IsGamepad(SDL_JoystickID(id))) continue;  // (taken since)
        const char* const name = SDL_GetJoystickNameForID(SDL_JoystickID(id));
        found.push_back({id, name ? name : ""});
    }
    return found;
}

namespace {
// What a layout is made from: the joystick's axes, where each rests, its buttons and hats.
struct Joystick {
    std::string guid, name;
    int axes = 0, buttons = 0, hats = 0;
    std::vector<int16_t> rest;
};
std::optional<Joystick> read_joystick(SDL_JoystickID which) {
    SDL_Joystick* const j = SDL_OpenJoystick(which);
    if (!j) return std::nullopt;
    Joystick s;
    s.axes = std::max(SDL_GetNumJoystickAxes(j), 0), s.buttons = std::max(SDL_GetNumJoystickButtons(j), 0), s.hats = std::max(SDL_GetNumJoystickHats(j), 0);
    s.rest.resize(size_t(s.axes));
    for (int a = 0; a < s.axes; ++a) {
        Sint16 v = 0;
        s.rest[size_t(a)] = SDL_GetJoystickAxisInitialState(j, a, &v) ? v : SDL_GetJoystickAxis(j, a);
    }
    if (const char* const given = SDL_GetJoystickName(j)) s.name = given;
    SDL_CloseJoystick(j);
    char guid[33]{};
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(which), guid, sizeof guid);
    s.guid = guid;
    return s;
}
}  // namespace

bool Input::use_unknown(uint32_t id, const std::filesystem::path& file) {
    const SDL_JoystickID which = SDL_JoystickID(id);
    const std::optional<Joystick> j = started_ ? read_joystick(which) : std::nullopt;
    if (!j) return false;
    const std::string line = joystick_mapping(j->guid, j->name, j->axes, j->buttons, j->hats, j->rest);
    if (SDL_AddGamepadMapping(line.c_str()) < 0 || !SDL_IsGamepad(which)) {
        qilin::log_out("qilin_run: \"%s\" can't be given a layout: %s\n", j->name.c_str(), SDL_GetError());
        return false;
    }
    qilin::log_out("qilin_run: \"%s\" has the usual layout now (%d axes, %d buttons)\n", j->name.c_str(), j->axes, j->buttons);
    std::erase(unknown_, id);
    attach(id);
    // Beside what the player's file has. One that can't be read is left alone.
    std::string text;
    std::error_code ec;
    if (std::filesystem::exists(file, ec) && !read_file(file, text)) return true;
    text = normalized_text(text);
    if (!text.empty() && !text.ends_with('\n')) text += '\n';
    if (!atomic_write(file, text + line + "platform:" + SDL_GetPlatform() + ",\n")) qilin::log_out("qilin_run: gamecontrollerdb.txt can't be written: the layout is for this run alone\n");
    return true;
}

// A steering wheel, which SDL lists only as a joystick: its layout made from
// what it has (wheel.hpp), so that it is a controller like any other. True if
// it now is one. (A gamecontrollerdb.txt of the player's still replaces it.)
bool Input::map_wheel(uint32_t id) {
    const SDL_JoystickID which = SDL_JoystickID(id);
    if (SDL_GetJoystickTypeForID(which) != SDL_JOYSTICK_TYPE_WHEEL || std::ranges::find(mapped_wheels_, id) != mapped_wheels_.end()) return false;
    mapped_wheels_.push_back(id);
    const std::optional<Joystick> j = read_joystick(which);
    if (!j) {
        qilin::log_out("qilin_run: can't open a steering wheel: %s\n", SDL_GetError());
        return false;
    }
    const std::string& name = j->name;
    const std::string line = wheel_mapping(j->guid, name, j->axes, j->buttons, j->hats, j->rest);
    if (SDL_AddGamepadMapping(line.c_str()) < 0) {
        qilin::log_out("qilin_run: the steering wheel \"%s\" can't be given a layout: %s\n", name.c_str(), SDL_GetError());
        return false;
    }
    qilin::log_out("qilin_run: \"%s\" is a steering wheel (%d axes, %d buttons): it steers as the left stick, its pedals are the triggers\n",
                name.c_str(), j->axes, j->buttons);
    return SDL_IsGamepad(which);
}

int Input::add_mappings(const std::filesystem::path& file) {
    std::error_code ec;
    if (!started_ || !std::filesystem::is_regular_file(file, ec)) return -1;
    std::string text;
    // (Read here: SDL's own reading of a path takes it in the system's code
    // page on Windows, and a data folder outside it wasn't found.)
    if (!read_file(file, text)) {
        qilin::log_out("qilin_run: gamecontrollerdb.txt can't be read\n");
        return -1;
    }
    text = normalized_text(text);  // (SDL finds no layout in UTF-16, and loses the first one after a UTF-8 mark)
    const int n = SDL_AddGamepadMappingsFromIO(SDL_IOFromConstMem(text.data(), text.size()), true);
    if (n < 0) qilin::log_out("qilin_run: gamecontrollerdb.txt can't be read (SDL: %s)\n", SDL_GetError());
    else qilin::log_out("qilin_run: gamecontrollerdb.txt: %d controller mappings for this system\n", n);
    // A joystick it has made a gamepad is taken now (SDL says so with a
    // remap, not an addition, for one already there).
    int count = 0;
    if (SDL_JoystickID* sticks = SDL_GetJoysticks(&count)) {
        for (int k = 0; k < count; ++k)
            if (SDL_IsGamepad(sticks[k])) attach(uint32_t(sticks[k]));
        SDL_free(sticks);
    }
    return n;
}

Input::~Input() {
    stop_rumble();
    set_tilt_steering(0);
    for (Port& p : ports_)
        if (p.pad) SDL_CloseGamepad(p.pad);
    if (started_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void Input::attach(uint32_t id) {
    for (const Port& p : ports_)
        if (p.id == id) return;
    for (uint32_t n = 0; n < kPorts; ++n) {
        Port& p = ports_[n];
        if (p.id) continue;
#ifdef _WIN32
        const bool switching_from_fallback = !any_sdl_pad();
#endif
        p.pad = SDL_OpenGamepad(SDL_JoystickID(id));
        if (!p.pad) {
            qilin::log_out("qilin_run: can't open a controller: %s\n", SDL_GetError());
            return;
        }
#ifdef _WIN32
        if (switching_from_fallback) xinput().stop_rumble();
#endif
        p.id = id;
        std::erase(unused_, id);
        // Port 1 is never unplugged for the game (connection_id: the keyboard
        // is there), and games send the motors only a change (Road Rage:
        // 0x1170B2), so a rumble it still holds is taken up here. The other
        // ports' controllers the game opens anew, at rest.
        if (n) p.left = p.right = 0;
        apply_rumble(n);
        sense_tilt(p.pad);
        SDL_SetGamepadPlayerIndex(p.pad, int(n));  // the player light, where the controller has one
        const char* name = SDL_GetGamepadName(p.pad);
        qilin::log_out("qilin_run: controller %u: %s\n", n + 1, name ? name : "(unnamed)");
        return;
    }
    // Said once a controller: SDL announces each twice (as a joystick and a
    // gamepad), and every removal looks again for one to take the vacancy.
    if (std::ranges::find(unused_, id) == unused_.end()) {
        unused_.push_back(id);
        qilin::log_out("qilin_run: a fifth controller isn't used (the Xbox has four ports)\n");
    }
}

void Input::detach(uint32_t id) {
    std::erase(unused_, id);
    for (uint32_t n = 0; n < kPorts; ++n) {
        Port& p = ports_[n];
        if (p.id != id) continue;
        SDL_RumbleGamepad(p.pad, 0, 0, 0);
        SDL_CloseGamepad(p.pad);
        const uint16_t left = p.left, right = p.right;
        p = Port{};
        if (!n) p.left = left, p.right = right;  // what the game still asks of port 1 (attach)
        qilin::log_out("qilin_run: controller %u removed\n", n + 1);
        // A pad ignored while all four ports were occupied can now take the
        // vacancy. Existing pads keep their ports; no replug is required.
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count; ++i) attach(uint32_t(ids[i]));
        SDL_free(ids);
        return;
    }
}

void Input::on_event(const SDL_Event& e) {
    // The keyboard still follows focus if gamepad initialization failed.
    // The motors rest without the focus, and take up the game's rumble again
    // with it (it was dropped: a rumble the game had set stayed off until it
    // set one again).
    if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED || e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        focused_ = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
        for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
        if (!focused_) drop_quick();
    }
    quick_press(e);
    if (!started_) return;
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) attach(uint32_t(e.gdevice.which));
    else if (e.type == SDL_EVENT_JOYSTICK_ADDED) {
        const uint32_t id = uint32_t(e.jdevice.which);
        if (SDL_IsGamepad(e.jdevice.which) || map_wheel(id)) attach(id);
        else say_unknown(id);
    }
    else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) detach(uint32_t(e.gdevice.which));
    else if (e.type == SDL_EVENT_JOYSTICK_REMOVED) std::erase(unknown_, uint32_t(e.jdevice.which)), detach(uint32_t(e.jdevice.which));
}

// A key, button or trigger that went down, for one let go again before the
// game looks.
void Input::quick_press(const SDL_Event& e) {
    if (!focused_) return;
    if (e.type == SDL_EVENT_KEY_DOWN) {
        // (Enter with Alt is the window's.)
        if (e.key.repeat || ((e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) && (e.key.mod & SDL_KMOD_ALT))) return;
        const std::lock_guard lock(quick_mutex_);
        quick_keys_.press(size_t(e.key.scancode)), quick_second_.press(size_t(e.key.scancode));
        return;
    }
    size_t input = kPadInputCount;
    int port = -1;
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        port = port_of(uint32_t(e.gbutton.which));
        const bool letters = port >= 0 && letters_of(ports_[size_t(port)].pad);
        for (const auto& [c, b] : kSdlButtons)
            if (b == (letters ? by_letter(SDL_GamepadButton(e.gbutton.button)) : SDL_GamepadButton(e.gbutton.button))) input = c;
        for (const auto& [c, b] : kExtras)
            if (b == SDL_GamepadButton(e.gbutton.button)) input = c;
    } else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.value >= 16384) {
        port = port_of(uint32_t(e.gaxis.which));
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) input = kCtlLeftTrigger;
        else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) input = kCtlRightTrigger;
    }
    // (A tap of Back or Start is the chord filter's to give the game.)
    if (port < 0 || (chord_filter_ && (input == kCtlBack || input == kCtlStart))) return;
    const std::lock_guard lock(quick_mutex_);
    quick_pads_[size_t(port)].press(input);
}

// What the menu took, or another program: no press of the game's.
void Input::drop_quick() {
    const std::lock_guard lock(quick_mutex_);
    quick_keys_.drop(), quick_second_.drop();
    for (auto& quick : quick_pads_) quick.drop();
}

// The presses the game's looks missed, as held at this one.
void Input::add_quick(uint32_t port, PadState& s) const {
    std::bitset<kPadInputCount> down;
    for (uint32_t a = 0; a < 8; ++a) down[a] = s.analog[a] >= 128;  // (Control's first eight, in PadAnalog's order)
    for (const auto& [c, bit] : kDigital) down[c] = (s.buttons & bit) != 0;
    for (const auto& [c, b] : kExtras) down[c] = (s.extras >> (c - kExtraPaddle1) & 1) != 0;
    std::bitset<kPadInputCount> more;
    {
        const std::lock_guard lock(quick_mutex_);
        more = quick_pads_[port].look(down, SDL_GetTicks());
    }
    if (more.none()) return;
    for (uint32_t a = 0; a < 8; ++a)
        if (more[a]) s.analog[a] = 255;
    for (const auto& [c, bit] : kDigital)
        if (more[c]) s.buttons |= bit;
    for (const auto& [c, b] : kExtras)
        if (more[c]) s.extras |= uint8_t(1u << (c - kExtraPaddle1));
}

bool Input::any_sdl_pad() const {
    for (const Port& p : ports_)
        if (p.pad) return true;
    return false;
}

// A controller's state as the controls it presses: a button, a stick pushed
// most of the way one way, a trigger pressed most of the way. Bit c: control c.
uint32_t pressed_controls(const platform::PadState& s) {
    uint32_t pressed = 0;
    const auto set = [&](Control c, bool down) { pressed |= down ? 1u << c : 0u; };
    static constexpr std::pair<Control, uint16_t> kButtons[] = {
        {kCtlUp, kPadUp},     {kCtlDown, kPadDown},           {kCtlLeft, kPadLeft},           {kCtlRight, kPadRight},
        {kCtlStart, kPadStart}, {kCtlBack, kPadBack}, {kCtlLeftThumb, kPadLeftThumb}, {kCtlRightThumb, kPadRightThumb}};
    for (const auto& [c, bit] : kButtons) set(c, (s.buttons & bit) != 0);
    static constexpr std::pair<Control, PadAnalog> kAnalog[] = {
        {kCtlA, kPadA},         {kCtlB, kPadB},         {kCtlX, kPadX},
        {kCtlY, kPadY},         {kCtlBlack, kPadBlack}, {kCtlWhite, kPadWhite},
        {kCtlLeftTrigger, kPadLeftTrigger}, {kCtlRightTrigger, kPadRightTrigger}};
    for (const auto& [c, a] : kAnalog) set(c, s.analog[a] >= 192);
    constexpr int kFar = 24000;  // (y positive up, as the Xbox's)
    set(kCtlLeftStickLeft, s.thumbs[0] <= -kFar), set(kCtlLeftStickRight, s.thumbs[0] >= kFar);
    set(kCtlLeftStickDown, s.thumbs[1] <= -kFar), set(kCtlLeftStickUp, s.thumbs[1] >= kFar);
    set(kCtlRightStickLeft, s.thumbs[2] <= -kFar), set(kCtlRightStickRight, s.thumbs[2] >= kFar);
    set(kCtlRightStickDown, s.thumbs[3] <= -kFar), set(kCtlRightStickUp, s.thumbs[3] >= kFar);
    return pressed;
}

bool Input::direct_pad(uint32_t port, PadState* out) const {
#ifdef _WIN32
    return port < kPorts && out && !any_sdl_pad() && xinput_pad(port, *out);
#else
    (void)port, (void)out;
    return false;
#endif
}

uint32_t Input::connected_ports() const {
    uint32_t mask = 0;
    for (uint32_t n = 0; n < kPorts; ++n)
        if (connection_id(n)) mask |= 1u << n;
    return mask;
}

uint64_t Input::connection_id(uint32_t port) const {
    if (port >= kPorts) return 0;
    if (port == 0) return uint64_t(1) << 32;
    if (has_controller(port)) return ports_[port].pad ? ports_[port].id : (uint64_t(1) << 32) + port;  // (SDL's, or one read directly)
    if (keyboard_port() == port || (port == 1 && second_keys())) return (uint64_t(1) << 32) + kPorts + port;  // the keyboard alone
    return 0;
}

bool Input::has_controller(uint32_t port) const {
    if (port >= kPorts) return false;
    if (ports_[port].pad) return SDL_GamepadConnected(ports_[port].pad);
#ifdef _WIN32
    XiState st{};
    return !any_sdl_pad() && xinput().read(port, &st);
#else
    return false;
#endif
}

uint32_t Input::keyboard_port() const { return keyboard_port_ && has_controller(0) ? keyboard_port_ : 0; }

int Input::port_of(uint32_t id) const {
    for (uint32_t n = 0; n < kPorts; ++n)
        if (id && ports_[n].pad && ports_[n].id == id) return int(n);
    return -1;
}

bool Input::letters_of(SDL_Gamepad* pad) const { return face_letters_ && letters_swapped(pad); }

PadState Input::state(uint32_t port) const {
    PadState s;
    if (port >= kPorts) return s;
    if (SDL_Gamepad* g = ports_[port].pad; g && SDL_GamepadConnected(g)) {
        s.connected = true;
        auto button = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
        auto axis = [&](SDL_GamepadAxis a) { return SDL_GetGamepadAxis(g, a); };
        if (button(SDL_GAMEPAD_BUTTON_DPAD_UP)) s.buttons |= kPadUp;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) s.buttons |= kPadDown;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) s.buttons |= kPadLeft;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) s.buttons |= kPadRight;
        if (button(SDL_GAMEPAD_BUTTON_START)) s.buttons |= kPadStart;
        if (button(SDL_GAMEPAD_BUTTON_BACK)) s.buttons |= kPadBack;
        if (button(SDL_GAMEPAD_BUTTON_LEFT_STICK)) s.buttons |= kPadLeftThumb;
        if (button(SDL_GAMEPAD_BUTTON_RIGHT_STICK)) s.buttons |= kPadRightThumb;
        // Face buttons by position (SDL's south, east, west, north), so the
        // layout is the Xbox's on every controller; on Xbox pads they're A B X Y.
        // The original controller's face buttons are pressure-sensitive; SDL's
        // aren't, so a press is fully pressed.
        // (Or by letter, where the player wants it so and the controller has Nintendo's.)
        const bool letters = letters_of(g);
        auto digital = [&](PadAnalog a, SDL_GamepadButton b) { s.analog[a] = button(letters ? by_letter(b) : b) ? 255 : 0; };
        digital(kPadA, SDL_GAMEPAD_BUTTON_SOUTH);
        digital(kPadB, SDL_GAMEPAD_BUTTON_EAST);
        digital(kPadX, SDL_GAMEPAD_BUTTON_WEST);
        digital(kPadY, SDL_GAMEPAD_BUTTON_NORTH);
        digital(kPadWhite, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        digital(kPadBlack, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        s.analog[kPadLeftTrigger] = trigger(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        s.analog[kPadRightTrigger] = trigger(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        s.thumbs[0] = axis(SDL_GAMEPAD_AXIS_LEFTX);
        s.thumbs[1] = flip(axis(SDL_GAMEPAD_AXIS_LEFTY));
        s.thumbs[2] = axis(SDL_GAMEPAD_AXIS_RIGHTX);
        s.thumbs[3] = flip(axis(SDL_GAMEPAD_AXIS_RIGHTY));
        for (const auto& [c, b] : kExtras)
            if (button(b)) s.extras |= uint8_t(1u << (c - kExtraPaddle1));
        add_quick(port, s);
    }
    uint32_t id = ports_[port].id;
#ifdef _WIN32
    // No controller through SDL: Windows' XInput slot of the same number.
    if (PadState xi; !any_sdl_pad() && xinput_pad(port, xi)) s = xi, id = kDirectId + port;
#endif
    if (s.connected && chord_filter_) {
        const unsigned shown = chord_filter_(id, ((s.buttons & kPadBack) ? 1u : 0u) | ((s.buttons & kPadStart) ? 2u : 0u));
        s.buttons = uint16_t((s.buttons & ~(kPadBack | kPadStart)) | ((shown & 1) ? kPadBack : 0) | ((shown & 2) ? kPadStart : 0));
    }
    if (stick_deadzone_) {  // the controller's sticks (not the keyboard's, added below)
        stick_dead_zone(&s.thumbs[0], &s.thumbs[1], stick_deadzone_);
        stick_dead_zone(&s.thumbs[2], &s.thumbs[3], stick_deadzone_);
    }
    if (stick_sensitivity_ != 100) {
        stick_response(&s.thumbs[0], &s.thumbs[1], stick_sensitivity_);
        stick_response(&s.thumbs[2], &s.thumbs[3], stick_sensitivity_);
    }
    if (trigger_deadzone_)
        for (const PadAnalog t : {kPadLeftTrigger, kPadRightTrigger}) s.analog[t] = trigger_dead_zone(s.analog[t], trigger_deadzone_);
    if (tilt_degrees_) s.thumbs[0] = stronger(s.thumbs[0], tilt(port));
    s = remap_pad(s, pad_, pad_held_[port].load(std::memory_order_relaxed));
    s.extras = 0;
    pad_held_[port].store(s.buttons, std::memory_order_relaxed);
    if (!focused_) {  // connected, with nothing held (the keyboard's keys SDL has already let go)
        const bool connected = s.connected;
        s = PadState{};
        s.connected = connected;
    }
    if (port == 0) s.connected = true;  // (never unplugged: connection_id)
    const auto quick_look = [this](QuickPresses<512>& keys) {
        std::bitset<512> held;
        int count = 0;
        if (const bool* const key = SDL_GetKeyboardState(&count))
            for (int n = 0; n < std::min(count, int(held.size())); ++n) held[size_t(n)] = key[n];
        const std::lock_guard lock(quick_mutex_);
        return keys.look(held, SDL_GetTicks());
    };
    if (port == keyboard_port()) {
        PadState k = keyboard(second_keys() ? first_ : keys_, quick_look(quick_keys_), focused_, alt_enter_);
        steer_gently(&k, &steering_);
        s.connected = true;
        s.buttons |= k.buttons;
        for (int i = 0; i < 8; ++i) s.analog[i] = std::max(s.analog[i], k.analog[i]);
        for (int i = 0; i < 4; ++i) s.thumbs[i] = stronger(s.thumbs[i], k.thumbs[i]);
    }
    if (port == 1 && second_keys()) {
        PadState k = keyboard(second_, quick_look(quick_second_), focused_, alt_enter_);
        steer_gently(&k, &second_steering_);
        s.connected = true;
        s.buttons |= k.buttons;
        for (int i = 0; i < 8; ++i) s.analog[i] = std::max(s.analog[i], k.analog[i]);
        for (int i = 0; i < 4; ++i) s.thumbs[i] = stronger(s.thumbs[i], k.thumbs[i]);
    }
    if (port == 0 && focused_) {
        PadState t;
        {
            const std::lock_guard lock(touch_mutex_);
            t = touch_;
        }
        for (int stick = 0; stick < 4; stick += 2) {
            stick_response(&t.thumbs[stick], &t.thumbs[stick + 1], stick_sensitivity_);
            for (int i = stick; i < stick + 2; ++i) s.thumbs[i] = stronger(s.thumbs[i], t.thumbs[i]);
        }
        s.buttons |= t.buttons;
        for (int i = 0; i < 8; ++i) s.analog[i] = std::max(s.analog[i], t.analog[i]);
    }
    if (uint32_t wait = wait_release_[port].load(std::memory_order_relaxed)) {
        // (Above 30 of 255: XInput's own trigger threshold, so a trigger
        // resting a little pressed counts as let go. Each control for itself:
        // one that hangs held every other back for good.)
        uint32_t held = s.buttons;
        for (uint32_t i = 0; i < 8; ++i)
            if (s.analog[i] > 30) held |= 0x10000u << i;
        wait &= held;
        wait_release_[port].store(wait, std::memory_order_relaxed);
        s.buttons = uint16_t(s.buttons & ~wait);
        for (uint32_t i = 0; i < 8; ++i)
            if (wait & (0x10000u << i)) s.analog[i] = 0;
    }
    if (gas_latch_) {
        uint8_t& gas = s.analog[gas_latch_ == 2 ? kPadRightTrigger : kPadA];
        const std::lock_guard lock(quick_mutex_);
        gas = latches_[port].held(gas > 60, racing_.load(std::memory_order_relaxed)) ? std::max<uint8_t>(gas, 255) : racing_.load(std::memory_order_relaxed) ? uint8_t(0) : gas;
    }
    return s;
}

void Input::set_touch(const PadState& s) {
    const std::lock_guard lock(touch_mutex_);
    touch_ = s;
}

void Input::hold_until_released() {
    for (auto& wait : wait_release_) wait.store(0xFFFFFFu, std::memory_order_relaxed);
    drop_quick();
}

PadState remap_pad(const PadState& raw, const PadMap& map, uint16_t held) {
    if (map == default_pad_map()) return raw;
    // Each control's push, 0 to 32767: buttons fully, triggers scaled, a
    // stick direction its half of the axis.
    auto push = [&](uint32_t c) -> int {
        static constexpr uint16_t kBits[] = {kPadStart, kPadBack, kPadUp, kPadDown, kPadLeft, kPadRight};
        static constexpr uint16_t kThumbBits[] = {kPadLeftThumb, kPadRightThumb};
        if (c <= kCtlRightTrigger) return raw.analog[c] * 32767 / 255;  // A to the right trigger: PadAnalog's order
        if (c <= kCtlRight) return (raw.buttons & kBits[c - kCtlStart]) ? 32767 : 0;
        if (c <= kCtlRightStickRight) {
            const uint32_t d = c - kCtlLeftStickUp;  // up, down, left, right; left stick then right
            const int v = raw.thumbs[(d / 4) * 2 + ((d % 4) < 2 ? 1 : 0)];
            const bool positive = d % 4 == 0 || d % 4 == 3;  // up and right
            return std::min(std::max(positive ? v : -v, 0), 32767);
        }
        if (c < kControlCount) return (raw.buttons & kThumbBits[c - kCtlLeftThumb]) ? 32767 : 0;
        if (c >= kExtraPaddle1 && c < kPadInputCount) return (raw.extras >> (c - kExtraPaddle1) & 1) ? 32767 : 0;
        return 0;
    };
    PadState s;
    s.connected = raw.connected;
    int pushed[kControlCount];
    for (uint32_t c = 0; c < kControlCount; ++c) pushed[c] = push(map[c]);
    // Pressed from a quarter of the way, let go below three sixteenths: a
    // stick or trigger resting at the line pressed and let go from frame to
    // frame, and skipped a menu's cursor along.
    constexpr int kPressed = 32767 / 4, kLetGo = 32767 * 3 / 16;
    for (uint32_t c = kCtlA; c <= kCtlRightTrigger; ++c)  // from a button or trigger as it is, else scaled
        s.analog[c] = map[c] <= kCtlRightTrigger ? raw.analog[map[c]] : uint8_t(pushed[c] * 255 / 32767);
    static constexpr std::pair<Control, uint16_t> kButtons[] = {
        {kCtlStart, kPadStart}, {kCtlBack, kPadBack}, {kCtlUp, kPadUp}, {kCtlDown, kPadDown}, {kCtlLeft, kPadLeft},
        {kCtlRight, kPadRight}, {kCtlLeftThumb, kPadLeftThumb}, {kCtlRightThumb, kPadRightThumb}};
    for (const auto& [c, bit] : kButtons)
        if (pushed[c] >= ((held & bit) ? kLetGo : kPressed)) s.buttons |= bit;
    s.thumbs[0] = int16_t(pushed[kCtlLeftStickRight] - pushed[kCtlLeftStickLeft]);
    s.thumbs[1] = int16_t(pushed[kCtlLeftStickUp] - pushed[kCtlLeftStickDown]);
    s.thumbs[2] = int16_t(pushed[kCtlRightStickRight] - pushed[kCtlRightStickLeft]);
    s.thumbs[3] = int16_t(pushed[kCtlRightStickUp] - pushed[kCtlRightStickDown]);
    return s;
}

int key_number(const std::string& name) {
    static_assert(kMouseKeyBase == SDL_SCANCODE_COUNT);
    for (size_t k = 0; k < kMouseKeys.size(); ++k)
        if (SDL_strcasecmp(kMouseKeys[k], name.c_str()) == 0) return kMouseKeyBase + int(k);
    return int(SDL_GetScancodeFromName(name.c_str()));
}

void Input::set_keys(const std::vector<std::string> (&names)[kControlCount]) {
    for (uint32_t c = 0; c < kControlCount; ++c) {
        keys_[c].clear();
        for (const std::string& n : names[c]) {
            const int s = key_number(n);
            if (s) {
                keys_[c].push_back(s);
                continue;
            }
            // Said once a name and control: the keys are set again with every
            // change in the settings menu (each step of a slider dragged), which
            // repeated this line in the log dozens of times.
            static std::set<std::pair<std::string, uint32_t>> said;
            if (said.emplace(n, c).second)
                qilin::log_out("qilin_run: no key is called \"%s\" (for %s): it does nothing\n", n.c_str(), control_label(Control(c)));
        }
    }
    if (second_keys_) share_keys();
}

void Input::try_rumble() {
    try_port_ = -1, try_until_ = SDL_GetTicks() + 400;
    for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
}

void Input::try_rumble(uint32_t port) {
    if (port >= kPorts) return;
    try_port_ = int(port), try_until_ = SDL_GetTicks() + 400;
    for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
}

void Input::stop_rumble() {
    try_until_ = 0;
    for (uint32_t n = 0; n < kPorts; ++n) {
        ports_[n].left = ports_[n].right = 0;
        apply_rumble(n, true);
    }
#ifdef _WIN32
    xinput().stop_rumble();
#endif
}

void Input::pause_rumble(bool paused) {
    const bool was = rumble_paused_ != 0;
    if (paused) ++rumble_paused_;
    else if (rumble_paused_) --rumble_paused_;
    if (was != (rumble_paused_ != 0))
        for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
}

void Input::keep_rumbling() {
    // Asked again well inside SDL's longest (0xFFFF ms): the same speeds
    // only move the end on, without a new command to the controller.
    const uint64_t now = SDL_GetTicks();
    if (try_until_ && now >= try_until_) {
        try_until_ = 0;
        for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
    }
    motor_.keep(now);
    for (uint32_t n = 0; n < kPorts; ++n)
        if (const Port& p = ports_[n]; p.pad && p.sent_at && now - p.sent_at >= 30000) apply_rumble(n, true);
}

void Input::set_rumble_strength(uint32_t percent) {
    const uint32_t strength = std::min(percent, 100u);
    if (rumble_strength_ == strength) return;
    rumble_strength_ = strength;
    for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
}
void Input::set_stick_deadzone(uint32_t percent) { stick_deadzone_ = std::min(percent, 50u); }
void Input::set_stick_sensitivity(uint32_t percent) { stick_sensitivity_ = std::clamp(percent, 50u, 200u); }

void stick_response(int16_t* x, int16_t* y, uint32_t percent) {
    const float fx = float(*x) / 32767.0f, fy = float(*y) / 32767.0f, length = std::sqrt(fx * fx + fy * fy);
    // (Past a full push, a square-gated stick's corner: as it is.)
    if (percent == 100 || length <= 0.0f || length >= 1.0f) return;
    const float scale = std::pow(length, 100.0f / float(std::clamp(percent, 50u, 200u))) / length;
    const auto axis = [&](float v) { return int16_t(std::lround(std::clamp(v * scale * 32767.0f, -32767.0f, 32767.0f))); };
    *x = axis(fx), *y = axis(fy);
}

int16_t SteadyTurn::turned(int16_t target, uint32_t full_ms, uint64_t now) {
    const float passed = float(std::min<uint64_t>(now - std::exchange(at_, now), 100));  // (not asked for a while: as little as that)
    const float step = 32767.0f * passed / float(std::max(full_ms, 1u));
    if (target == 0) value_ = value_ > 0 ? std::max(0.0f, value_ - 2 * step) : std::min(0.0f, value_ + 2 * step);
    else if ((value_ > 0) != (target > 0) && value_ != 0) value_ = 0;  // the other way: from the middle
    else value_ = target > 0 ? std::min(float(target), value_ + step) : std::max(float(target), value_ - step);
    return int16_t(value_);
}

int16_t tilt_steer(float side, float whole, uint32_t full_degrees) {
    if (!full_degrees || !(whole > 1.0f) || !std::isfinite(side)) return 0;
    const float degrees = std::asin(std::clamp(-side / whole, -1.0f, 1.0f)) * 57.29578f;
    const float beyond = std::max(std::fabs(degrees) - 2.0f, 0.0f);
    return int16_t(std::copysign(std::min(beyond / std::max(float(full_degrees) - 2.0f, 1.0f), 1.0f) * 32767.0f, degrees));
}

float phone_side(float top, bool right_up) { return right_up ? -top : top; }

// The lean now, evened out over some 50 ms (a hand's shake and the rumble).
int16_t Input::tilt(uint32_t port) const {
    if (!racing_.load(std::memory_order_relaxed)) return 0;
    float a[3] = {}, side = 0;
    if (SDL_Gamepad* const pad = ports_[port].pad) {
        if (!SDL_GamepadSensorEnabled(pad, SDL_SENSOR_ACCEL) || !SDL_GetGamepadSensorData(pad, SDL_SENSOR_ACCEL, a, 3)) return 0;
        side = a[0];
    } else {
        if (port || !lean_ || !SDL_GetSensorData(lean_, a, 3)) return 0;
        const SDL_DisplayOrientation held = SDL_GetCurrentDisplayOrientation(SDL_GetPrimaryDisplay());
        if (held != SDL_ORIENTATION_LANDSCAPE && held != SDL_ORIENTATION_LANDSCAPE_FLIPPED) return 0;
        side = phone_side(a[1], held == SDL_ORIENTATION_LANDSCAPE);
    }
    const float whole = std::hypot(a[0], a[1], a[2]);
    const std::lock_guard lock(quick_mutex_);
    Lean& lean = leans_[port];
    const uint64_t now = SDL_GetTicks();
    const float share = lean.whole > 0 && now - lean.at < 500 ? 1.0f - std::exp(-float(now - lean.at) / 50.0f) : 1.0f;
    lean = {lean.side + (side - lean.side) * share, lean.whole + (whole - lean.whole) * share, now};
    return tilt_steer(lean.side, lean.whole, tilt_degrees_);
}

void Input::sense_tilt(SDL_Gamepad* pad) const {
    const bool on = tilt_degrees_ != 0;
    if (pad && SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL) && SDL_GamepadSensorEnabled(pad, SDL_SENSOR_ACCEL) != on)
        SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_ACCEL, on);
}

void Input::set_tilt_steering(uint32_t degrees) {
    degrees = std::min(degrees, 80u);
    if (std::exchange(tilt_degrees_, degrees) == degrees) return;
    for (const Port& p : ports_) sense_tilt(p.pad);
#if defined(__ANDROID__) || defined(QILIN_IOS)
    if (degrees && !lean_ && SDL_InitSubSystem(SDL_INIT_SENSOR)) {
        int count = 0;
        SDL_SensorID* const ids = SDL_GetSensors(&count);
        for (int k = 0; ids && k < count && !lean_; ++k)
            if (SDL_GetSensorTypeForID(ids[k]) == SDL_SENSOR_ACCEL) lean_ = SDL_OpenSensor(ids[k]);
        SDL_free(ids);
        if (!lean_) SDL_QuitSubSystem(SDL_INIT_SENSOR);
    } else if (!degrees && lean_) {
        SDL_CloseSensor(std::exchange(lean_, nullptr));
        SDL_QuitSubSystem(SDL_INIT_SENSOR);
    }
#endif
}

// The second player's at one keyboard: what a laptop has as well, and the number pad.
constexpr std::pair<Control, const char*> kSecondKeys[] = {
    {kCtlUp, "Up"}, {kCtlDown, "Down"}, {kCtlLeft, "Left"}, {kCtlRight, "Right"}, {kCtlA, "Right Ctrl"}, {kCtlA, "Keypad 0"}, {kCtlB, "/"}, {kCtlB, "Keypad ."},
    {kCtlX, "Right Shift"}, {kCtlX, "Keypad 1"}, {kCtlY, "."}, {kCtlY, "Keypad 2"}, {kCtlStart, "Keypad Enter"}, {kCtlStart, "'"}};

void Input::share_keys() {
    for (auto& keys : second_) keys.clear();
    first_ = keys_;
    for (const auto& [control, name] : kSecondKeys) {
        const int key = key_number(name);
        second_[control].push_back(key);
        for (auto& keys : first_) std::erase(keys, key);
    }
}

void Input::set_second_keys(bool on) {
    if (std::exchange(second_keys_, on) != on) share_keys();
}

// In a race the D-pad's keys (the arrows) steer as the stick's do: a D-pad has
// no half way, so they kept throwing the car from side to side.
void Input::steer_gently(PadState* keys, SteadyTurn* turn) const {
    const uint32_t ms = keyboard_steering_;
    if (!ms) return;
    if (racing_.load(std::memory_order_relaxed)) {
        if (const int way = ((keys->buttons & kPadRight) ? 1 : 0) - ((keys->buttons & kPadLeft) ? 1 : 0); way && !keys->thumbs[0]) keys->thumbs[0] = int16_t(way * 32767);
        keys->buttons = uint16_t(keys->buttons & ~(kPadLeft | kPadRight));
    }
    const std::lock_guard lock(quick_mutex_);
    keys->thumbs[0] = turn->turned(keys->thumbs[0], ms, SDL_GetTicks());
}

void Input::set_keyboard_steering(uint32_t ms) { keyboard_steering_ = std::min(ms, 1000u); }
void Input::set_trigger_deadzone(uint32_t percent) { trigger_deadzone_ = std::min(percent, 50u); }

uint8_t trigger_dead_zone(uint8_t v, uint32_t percent) {
    const uint32_t still = std::min(percent, 50u) * 255 / 100;
    return v <= still ? uint8_t(0) : uint8_t((uint32_t(v) - still) * 255 / (255 - still));
}

bool Input::make_first(uint32_t port) {
    if (!port || port >= kPorts || !ports_[port].pad) return false;
    std::swap(ports_[0], ports_[port]);
    // What the game asks of each port's motors stays the port's.
    std::swap(ports_[0].left, ports_[port].left), std::swap(ports_[0].right, ports_[port].right);
    for (const uint32_t n : {0u, port}) {
        pad_held_[n].store(0, std::memory_order_relaxed);
        wait_release_[n].store(0xFFFFFFu, std::memory_order_relaxed);  // what is held now was pressed for the other port
        if (ports_[n].pad) SDL_SetGamepadPlayerIndex(ports_[n].pad, int(n));
        apply_rumble(n, true);
    }
    drop_quick();
    qilin::log_out("qilin_run: controllers 1 and %u have changed places\n", port + 1);
    return true;
}

bool Input::make_first_id(uint32_t id) {
    if (const int port = port_of(id); port >= 0) return make_first(uint32_t(port));
    if (std::ranges::find(unused_, id) == unused_.end()) return false;
    SDL_Gamepad* const pad = SDL_OpenGamepad(SDL_JoystickID(id));
    if (!pad) {
        qilin::log_out("qilin_run: can't open a controller: %s\n", SDL_GetError());
        return false;
    }
    Port& p = ports_[0];
    if (p.pad) {
        SDL_RumbleGamepad(p.pad, 0, 0, 0);
        SDL_SetGamepadPlayerIndex(p.pad, -1);
        SDL_CloseGamepad(p.pad);
        unused_.push_back(p.id);
    }
    std::erase(unused_, id);
    p.pad = pad, p.id = id, p.sent_left = p.sent_right = 0, p.sent_at = 0;
    pad_held_[0].store(0, std::memory_order_relaxed);
    wait_release_[0].store(0xFFFFFFu, std::memory_order_relaxed);
    SDL_SetGamepadPlayerIndex(pad, 0);
    apply_rumble(0, true);
    sense_tilt(pad);
    drop_quick();
    const char* const name = SDL_GetGamepadName(pad);
    qilin::log_out("qilin_run: controller 1 is now %s; the one before it waits\n", name ? name : "(unnamed)");
    return true;
}

void stick_dead_zone(int16_t* x, int16_t* y, uint32_t percent) {
    const float zone = float(std::min(percent, 50u)) / 100.0f;
    const float fx = float(*x) / 32767.0f, fy = float(*y) / 32767.0f, length = std::sqrt(fx * fx + fy * fy);
    if (length <= zone) {
        *x = *y = 0;
        return;
    }
    const float scale = (length - zone) / (1.0f - zone) / length;
    const auto axis = [&](float v) { return int16_t(std::lround(std::clamp(v * scale * 32767.0f, -32768.0f, 32767.0f))); };
    *x = axis(fx), *y = axis(fy);
}

void Input::set_phone_rumble(bool on) {
    if (std::exchange(phone_rumble_, on) != on) apply_rumble(0);
}

void Input::set_rumble(bool on) {
    if (rumble_on_ == on) return;
    rumble_on_ = on;
    for (uint32_t n = 0; n < kPorts; ++n) apply_rumble(n);
}

void Input::rumble(uint32_t port, uint16_t left, uint16_t right) {
    if (port >= kPorts) return;
    ports_[port].left = left;
    ports_[port].right = right;
    apply_rumble(port);
}

void Input::apply_rumble(uint32_t port, bool again) {
    Port& slot = ports_[port];
    const bool trying = try_until_ != 0 && (try_port_ < 0 || try_port_ == int(port));  // (its own speed, under the menu too)
    const bool rest = !rumble_on_ || !focused_ || (rumble_paused_ != 0 && !trying);
    const auto scale = [&](uint16_t speed) { return rest ? uint16_t(0) : uint16_t(uint32_t(speed) * rumble_strength_ / 100); };
    constexpr uint16_t kTried = 0xC000;  // a hard knock's, about
    const uint16_t left = scale(trying ? kTried : slot.left), right = scale(trying ? kTried : slot.right);
#ifdef _WIN32
    if (!any_sdl_pad()) {
        (void)again;  // (XInput's motors run until changed: nothing to ask again)
        (void)xinput().vibrate(port, left, right);
        return;
    }
#endif
    if (port == 0) motor_.set(phone_rumble_ && !slot.pad ? std::max(left, right) : uint16_t(0));
    if (!slot.pad || (!again && left == slot.sent_left && right == slot.sent_right)) return;
    // XInputSetState's motors run until the game sets them again (as the
    // XInput path above has them), so the rumble is held as long as SDL
    // allows (its longest, about 65 s), and asked for again before that
    // ends (keep_rumbling), rather than ending after 250 ms: a game that
    // starts the motors and stops them later felt only a tap.
    constexpr uint32_t kUntilChanged = 0xFFFF;
    if (SDL_RumbleGamepad(slot.pad, left, right, kUntilChanged)) {
        slot.sent_left = left;
        slot.sent_right = right;
        slot.sent_at = left || right ? std::max<uint64_t>(SDL_GetTicks(), 1) : 0;
    } else {  // a controller without motors: tried again when the game asks again
        slot.sent_left = slot.sent_right = 0;
        slot.sent_at = 0;
    }
}

bool hold_key(const std::string& name, bool down) {
    const SDL_Scancode code = SDL_GetScancodeFromName(name.c_str());
    if (code <= SDL_SCANCODE_UNKNOWN || code >= SDL_SCANCODE_COUNT) return false;
    g_held[size_t(code)] = down;
    return true;
}

}  // namespace qilin::platform
