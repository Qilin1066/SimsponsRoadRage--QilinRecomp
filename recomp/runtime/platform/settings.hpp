// The settings file: roadrage.ini in the data folder, as the sister
// projects keep theirs (ghoulies.ini in GBTGhoulies--QilinRecomp, whose file
// this is key for key; punchout.ini in PunchOutWii--QilinRecomp, apb.ini in
// ApbArcade--QilinRecomp): [display], [controls], [sound] and [console]
// sections, written with every key and comments the first time the game runs. The settings menu (F1 or Esc in the game)
// changes them and saves them back; the file can be edited by hand too. A
// line that can't be read is named in the log and left at its default.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace qilin::platform {
// A text file of the player's as UTF-8: Notepad's "Unicode" (UTF-16, either order) converted, a UTF-8 mark dropped, every line ended by \n.
std::string normalized_text(const std::string& text);

// The Xbox controller's controls the keyboard can press, in the menu's order.
enum Control : uint32_t {
    kCtlA, kCtlB, kCtlX, kCtlY, kCtlBlack, kCtlWhite, kCtlLeftTrigger, kCtlRightTrigger,
    kCtlStart, kCtlBack, kCtlUp, kCtlDown, kCtlLeft, kCtlRight,
    kCtlLeftStickUp, kCtlLeftStickDown, kCtlLeftStickLeft, kCtlLeftStickRight,
    kCtlRightStickUp, kCtlRightStickDown, kCtlRightStickLeft, kCtlRightStickRight,
    kCtlLeftThumb, kCtlRightThumb, kControlCount
};
const char* control_name(Control c);   // as the file names it: "left_stick_up"
const char* control_label(Control c);  // as the menu shows it: "Left stick up"
// [console] cheats' words, by the bits of Settings::cheats.
inline constexpr std::array<const char*, 10> kCheatNames = {"night", "more_cameras", "from_above", "side_by_side", "no_map",
                                                            "slow_motion", "flat_people", "special_moves", "collision_boxes", "time_trial"};
// A controller's own buttons that the Xbox's hasn't (paddles, a touchpad's
// click, the share or microphone button): no control has them by default, and
// each can be given to one.
inline constexpr Control kExtraPaddle1 = Control(kControlCount + 1), kExtraPaddle2 = Control(kControlCount + 2), kExtraPaddle3 = Control(kControlCount + 3),
                         kExtraPaddle4 = Control(kControlCount + 4), kExtraTouchpad = Control(kControlCount + 5), kExtraMisc = Control(kControlCount + 6);
inline constexpr uint32_t kPadInputCount = kControlCount + 7;
const char* pad_input_name(Control input);   // as the file names it: "black", "paddle1", "none"
const char* pad_input_label(Control input);  // as the menu does
// Which of a controller's own controls (in the Xbox layout, so the same
// names) presses each control: kControlCount for none. The default is each
// control's own; the settings menu and the file's pad_ lines change it.
using PadMap = std::array<Control, kControlCount>;
constexpr PadMap default_pad_map() {
    PadMap m{};
    for (uint32_t c = 0; c < kControlCount; ++c) m[c] = Control(c);
    return m;
}
// Keys kept for the program: Escape and F1 (the menu), F3 (the frame times), F9 (a
// capture), F11 (full screen).
bool key_reserved(const std::string& sdl_key_name);

// menu_language's names in the settings file (ui/menu_text.hpp's languages).
inline constexpr const char* kMenuLanguages[] = {"english", "german", "french", "spanish", "italian"};

// Where the player has put the parts of the controller drawn on the screen
// (touch_controls.hpp), from their usual places: further in from their side of
// the screen and further up, in its units at 100% (160 to an inch).
struct TouchMove {
    int16_t in = 0, up = 0;
    bool operator==(const TouchMove&) const = default;
};
enum class TouchPart : uint8_t { Face, LeftTrigger, RightTrigger, White, Black, Pad, Count };
inline constexpr std::size_t kTouchParts = std::size_t(TouchPart::Count);
using TouchMoves = std::array<TouchMove, kTouchParts>;

struct Settings {
    std::shared_ptr<const Settings> enhanced_display;  // set only during Original comparison
    bool first_start = false;          // this run created roadrage.ini, or filled in a frontend's few lines
    // [display]
    bool fullscreen = false;           // borderless, at the desktop's mode (F11 or Alt+Enter switch it)
    enum class Scaling : uint8_t { Integer, Fit, Stretch } scaling = Scaling::Fit;
    bool smooth = false;               // bilinear; off: sharp pixels
    bool fsr = false;                  // AMD FSR 1 where the picture is shown larger than it's drawn
    uint32_t sharpness = 80;           // FSR's sharpening, 0-100
    bool smaa = false;                 // SMAA 1x anti-aliasing
    // AMD FSR 3's temporal anti-aliasing and upscaling of the 3D scene (not
    // with smaa): drawn at the render resolution (Native) or smaller, by
    // 1.5 (Quality), 1.7 (Balanced) or 2 (Performance), and made whole.
    enum class Fsr3 { Off, Native, Quality, Balanced, Performance };
    Fsr3 fsr3 = Fsr3::Off;
    bool fsr3_fg = false;  // with FSR 3, its frame generation: a frame made between each two
    enum class Look : uint8_t { Plain, Crt } look = Look::Plain;
    uint32_t scanlines = 60;           // CRT: the gaps between raster lines, 0-100 (percent dark)
    uint32_t mask = 30;                // CRT: the phosphor stripes, 0-100
    // The picture's colours, in percent of the game's own (100: as they are).
    uint32_t brightness = 100, contrast = 100, gamma = 100;  // 50-150, 50-150, 50-200
    uint32_t saturation = 100;                               // 0 (black and white) to 200
    // Colours that a kind of colour blindness confuses, moved apart.
    enum class ColourAid : uint8_t { Off, Protanopia, Deuteranopia, Tritanopia } colour_aid = ColourAid::Off;
    bool vsync = true;                 // at the display's refresh, no tearing; off: the lowest latency
    // Frames per second: the console's own, 60, the display's refresh rate
    // (the game's time step from the clock, not the console's vblanks), or
    // as many as the computer draws (capped at the refresh rate with vsync),
    // or a number of the player's own (frame_rate_limit; with vsync, no more
    // than the display's).
    enum class FrameRate : uint8_t { Original, Sixty, Display, Unlimited, Limit } frame_rate = FrameRate::Display;
    // The rate while a phone saves its battery (power_saving.hpp): no more than 60 pictures a second.
    static constexpr FrameRate saving_rate(FrameRate chosen, uint32_t limit) {
        return chosen == FrameRate::Original || (chosen == FrameRate::Limit && limit <= 60) ? chosen : FrameRate::Sixty;
    }
    // The pictures a second a phone's screen is asked to follow (picture_rate.hpp), twice as many with one put between each
    // two (FSR 3's frame generation); 0: no wish.
    static constexpr int picture_rate(FrameRate rate, uint32_t limit, bool generated) {
        return (generated ? 2 : 1) * (rate == FrameRate::Original || rate == FrameRate::Sixty ? 60 : rate == FrameRate::Limit ? int(limit) : 0);
    }
    static constexpr uint32_t kLeastFrameRate = 30, kMostFrameRate = 500;
    uint32_t frame_rate_limit = 120;
    bool battery_sixty = false;        // a computer on its battery: 60 pictures a second at most
    bool match_refresh = false;        // full screen at a multiple of 60 Hz where the desktop's isn't, for the frame rates 60 and original
    // With vsync, one frame at most waiting for the display (fewer swapchain
    // images): the least lag, a little less slack for a GPU near its limit.
    bool low_latency = true;
    // The frame rate counter, top left (F3 switches it): frames a second, the
    // 1% and 0.1% lows, the worst frame and a graph of the last four seconds.
    bool performance_overlay = false;
    uint32_t menu_size = 100;          // the settings menu's text and all, 75-200 percent (as far as the window has room)
    uint32_t menu_language = 0;        // the settings menu's own words: 0 the system's language, else 1 + its place in kMenuLanguages
    // The graphics card that draws, by the name the settings menu lists it
    // under (gfx::Renderer::cards); empty: the best one. From the next start.
    std::string graphics_card;
    uint32_t anisotropy = 1;           // texture filtering: 1 (the console's), 2, 4, 8 or 16
    // Texture packs (host/texture_packs.hpp): PNG files in textures/load in the
    // data folder drawn in their textures' place; every texture drawn saved to
    // textures/dump, once.
    bool texture_packs = true;
    bool dump_textures = false;
    // The picture's shape, width:height: 4:3 the original, wider ones show more
    // at the sides (up to 4:1); 0:0 is "auto", the screen's own shape.
    uint32_t aspect_w = 0, aspect_h = 0;
    // The render resolution, in multiples of the game's 480 lines (1-6; its
    // width follows the picture's shape); 0 is "auto", the window's size, up to 4.
    static constexpr uint32_t kMostResolution = 6;
    uint32_t resolution = 0;
    bool ease_resolution = true;  // auto: lower while the graphics card can't keep up (ui/held_back.hpp, ResolutionEase)
    // The HUD where the picture is wider than 4:3 (the game stretches it with
    // its frame): at the screen's edges, in the middle 4:3, or stretched.
    enum class Hud : uint8_t { Edges, Middle, Stretched } hud = Hud::Edges;
    // The HUD's corners: where the game puts them, or moved (without changing
    // their size) to the insets below from the screen's edges (0: against them).
    enum class HudPlacement : uint8_t { Original, Custom } hud_placement = HudPlacement::Original;
    uint32_t hud_inset_x = 0, hud_inset_y = 0;  // percentages of the framebuffer, 0-25
    static constexpr int kMaxDrawDistance = 16;
    uint32_t draw_distance = 1;  // Simpsons world visibility multiplier
    // [controls]
    bool rumble = true;
    uint32_t rumble_strength = 100;    // the motors at this percentage of what the game asks for, 0-100
    // How much of each stick's travel from the centre reads as the centre,
    // 0-50 percent, the rest stretched over the whole range; 0: the game's own only.
    uint32_t stick_deadzone = 0;
    // How fast the sticks answer, 50-200 percent (100: as they are); a full
    // push stays a full push (input.hpp, stick_response).
    uint32_t stick_sensitivity = 100;
    // How far a trigger moves before the game hears of it, 0-50 percent, the
    // rest stretched over the whole range: for one that no longer rests at 0.
    uint32_t trigger_deadzone = 0;
    enum class GasLatch : uint8_t { Off, A, RightTrigger } gas_latch = GasLatch::Off;  // one press holds it
    uint32_t tilt_steering = 0;      // degrees a controller leans to steer all the way; 0: off
    bool face_letters = false;       // a Nintendo controller's A, B, X and Y by their letters (Input::set_face_letters)
    bool second_keys = false;        // two players at one keyboard (Input::set_second_keys)
    uint32_t keyboard_steering = 0;  // ms the left stick's keys take to push it fully
    // The player the keyboard is, 1-4: 1 with the controller there, or
    // another (while controller 1 is connected), so two can share one
    // controller and the keyboard.
    uint32_t keyboard_player = 1;
    std::vector<std::string> keys[kControlCount];  // SDL's key names ("Space", "W")
    PadMap pad = default_pad_map();                // the controllers' (pad_a = a ... in the file)
    // The game pauses by itself, under the settings menu, when the window
    // loses the focus or controller 1 is unplugged.
#if defined(__ANDROID__) || defined(QILIN_IOS)
    bool auto_pause = true;      // the settings menu opens while another app has the focus (split screen, the notifications, a call's screen)
#else
    bool auto_pause = false;
#endif
    // The same when the computer was asleep in the middle of a race.
    bool pause_asleep = true;
    // The controller drawn on the screen for fingers (touch_controls.hpp):
    // Auto, on a phone or tablet as it is touched with no controller
    // connected, and never elsewhere; Always, on any computer. Its size
    // (50-150 percent) and how solid it is (10-100), and its sides swapped.
    enum class Touch : uint8_t { Auto, Always, Off } touch = Touch::Auto;
    uint32_t touch_size = 100, touch_opacity = 60;
    bool touch_left_handed = false;
    TouchMoves touch_moved{};    // the buttons put elsewhere by the player
    bool phone_rumble = false;   // Android: the phone's own motor plays the rumble while no controller is connected
    bool touch_feel = false;     // Android: a short tick of it under each button pressed on the screen
    // [sound]
    uint32_t volume = 100;             // 0-100
    bool muted = false;                // no sound, the volume kept
    std::string mute_key, mute_button; // what turns it off and on in play: a key by SDL's name, a button by mute_button.hpp's; empty: none
    bool night_mode = false;           // quiet sounds louder and loud ones quieter (audio/night_mode.hpp)
    bool mute_unfocused = false;       // silent while another window has the focus
    bool mono = false;                 // both sides play the same: for one ear, or one speaker
    int32_t balance = 0;               // -100 (the left alone) to 100 (the right alone)
    uint32_t sound_latency = 60;       // the sound kept queued ahead of the device, 20-200 ms (more where the device needs it)
    uint32_t channels = 0;             // 0 the device's own (5.1 where it has six speakers), 2 stereo, 6 5.1
    std::string sound_device;          // the playback device by its name; empty: the system's default, followed when it changes
    // [console]: what the game reads as the Xbox's own settings
    uint32_t language = 1;             // XC_LANGUAGE: 1 English, 3 German, 4 French, 5 Spanish, 6 Italian
    // Road Rage's costume for a holiday, which the game offers on that day
    // only: by the calendar, or one of them every day (host/game_hooks.cpp).
    enum class HolidayCostume : uint8_t { Calendar, Halloween, Thanksgiving, Christmas, NewYear } holiday_costume = HolidayCostume::Calendar;
    // Road Rage's own cheats, on without their button codes: bit k is
    // kCheatNames[k] (host/road_rage_extras.hpp).
    uint32_t cheats = 0;
    // The hidden car player 1 drives, whoever is picked (the same file's order).
    enum class HiddenCar : uint8_t { None, Limousine, NuclearBus, RedBrick } hidden_car = HiddenCar::None;
    // Road Rage: the films before the title screen, as on the console, or straight to it.
    bool opening_films = true;
    // Road Rage: how wide the race's cameras see, in percent of the game's own.
    bool hide_hud = false;  // Road Rage: a race without its HUD
    uint32_t field_of_view = 100;
    // Lines this version doesn't know (a setting a newer version wrote, or a
    // section of its own), by their section's name: written back as they
    // were, in their section, so saving here doesn't drop them.
    std::vector<std::pair<std::string, std::string>> unknown;
    // The file is there but couldn't be read (a cloud copy not downloaded,
    // held by another program, no permission): these are the defaults, and
    // save_settings won't write them over the player's own.
    bool unread = false;
    // Lines the file had that a save leaves out (a value that can't be read,
    // "vsync = of"; a line that isn't a setting): load_settings keeps the
    // file as it was beside it, as roadrage.ini.bak, so a hand edit isn't lost.
    bool dropped_lines = false;
};

// How many times smaller FSR 3 draws the scene in each mode (1 off and native).
inline float fsr3_ratio(Settings::Fsr3 f) {
    return f == Settings::Fsr3::Quality ? 1.5f : f == Settings::Fsr3::Balanced ? 1.7f : f == Settings::Fsr3::Performance ? 2.0f : 1.0f;
}
// The shapes the menu offers, each what its name says. (21:9 was 64:27, a hair wider.)
struct PictureShape {
    uint32_t w, h;  // 0, 0: the screen's
    const char* name;
};
inline constexpr PictureShape kPictureShapes[] = {
    {0, 0, "Auto (the screen's shape)"}, {4, 3, "4:3 (the original)"}, {16, 10, "16:10"},
    {16, 9, "16:9 (the console's widescreen)"}, {21, 9, "21:9 ultrawide"}, {32, 9, "32:9 super ultrawide"},
};
// The shape asked for: width over height, or `screen` (the screen's own) for auto.
float aspect_ratio(const Settings& s, float screen);
// The render resolution's scale across and down, for a picture `aspect` wide
// shown `shown_lines` high (auto rounds to the nearest whole multiple of 480).
void resolution_scale(const Settings& s, float aspect, uint32_t shown_lines, uint32_t* x, uint32_t* y);

Settings default_settings();
void default_keys(Settings& s);  // the keyboard's keys and the controllers' buttons back to the defaults
// The menu's pages, each back to its defaults: the controls (with the
// rumble and the dead zone), the display (but not full screen, which is the
// window's to switch) and the game's own, the sound and the language.
void default_controls(Settings& s);
void default_display(Settings& s);
void default_game(Settings& s);

// roadrage.ini in `folder`: read it, or write the defaults there if it's missing.
Settings load_settings(const std::filesystem::path& folder);
// Its menu_language alone, for what is said before the settings are loaded (nothing is written).
uint32_t menu_language_in(const std::filesystem::path& folder);
// Whether a settings file is a frontend's (Recomp Launcher's), written before the game ever ran: a few lines, no more.
bool frontend_settings(const std::string& text);
// A settings file whole, with `over`'s lines in the place of its own; empty if it is damaged.
std::string joined_settings(const std::string& text, const std::string& over);
// Write it back (through a temporary file, so a failure leaves the old one);
// false if it can't be written.
bool save_settings(const std::filesystem::path& folder, const Settings& s);
// The settings that aren't at their defaults, "name = value" each, for a log
// or a report: without the names of the player's own devices.
std::vector<std::string> changed_settings(const Settings& s);
std::filesystem::path settings_file(const std::filesystem::path& folder);
// The game's data folder (the settings, saves, the pipeline cache): the
// platform's per-user data directory, under qilin/roadrage.
std::filesystem::path default_data_folder();

// The text, and reading it (problems into `warnings`, one per line).
void set_original_display(Settings& s, bool original);
std::string settings_text(const Settings& s);
Settings parse_settings(const std::string& text, std::vector<std::string>& warnings);
// A key given to more than one control (a hand edit: the menu moves a key
// it's given), which presses them all: one line for each, for the log and
// the menu ("Return presses both A and Start"). Empty when there's none.
std::vector<std::string> shared_keys(const Settings& s);

}  // namespace qilin::platform
