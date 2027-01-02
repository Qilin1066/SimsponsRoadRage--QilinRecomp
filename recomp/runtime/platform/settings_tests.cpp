// The settings file: what is written reads back the same, every key is
// there, and a line that can't be read is named and left at its default.
// No window, no game files.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <limits>
#include <string>
#include <vector>

#include <thread>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "file_store.hpp"
#include "moved_saves.hpp"
#include "path.hpp"
#include "quick_choice.hpp"
#include "settings.hpp"

using namespace qilin::platform;

namespace {

// The variable default_data_folder() starts from on this platform, set to
// a folder for the test and put back afterwards.
#if defined(_WIN32)
const wchar_t* const kDataVar = L"LOCALAPPDATA";
#elif defined(__APPLE__)
const char* const kDataVar = "HOME";  // + Library/Application Support
#else
const char* const kDataVar = "XDG_DATA_HOME";
#endif
struct DataVar {
    std::optional<std::filesystem::path::string_type> old;
    DataVar() {
#if defined(_WIN32)
        if (const wchar_t* v = _wgetenv(kDataVar)) old = v;
#else
        if (const char* v = std::getenv(kDataVar)) old = v;
#endif
    }
    static void set(const std::filesystem::path::value_type* v) {
#if defined(_WIN32)
        _wputenv_s(kDataVar, v ? v : L"");
#else
        if (v) setenv(kDataVar, v, 1);
        else unsetenv(kDataVar);
#endif
    }
    ~DataVar() { set(old ? old->c_str() : nullptr); }
};

int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

bool has(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

}  // namespace

int main() {
    {
        std::vector<std::string> warnings;
        Settings s = parse_settings("[ sound ]\nvolume = +20\nvolume = -4294967276\n[display]\naspect = 16 : 9\n", warnings);
        CHECK(s.volume == 20 && s.aspect_w == 16 && s.aspect_h == 9);
        CHECK(warnings.size() == 1 && warnings[0].ends_with("(ignored)"));
        std::string numeric = "[sound]\nvolume=25";
        numeric.push_back('\0');
        numeric += "trailing\n";
        warnings.clear();
        CHECK(parse_settings(numeric, warnings).volume == default_settings().volume && warnings.size() == 1);

        s.sound_device = "  USB #2 \"studio\" \\ path\nmodel\t";
        s.keys[kCtlA] = {",", "#", "Right Shift"};
        warnings.clear();
        Settings back = parse_settings(settings_text(s), warnings);
        CHECK(warnings.empty() && back.sound_device == s.sound_device && back.keys[kCtlA] == s.keys[kCtlA]);

        back = parse_settings("[controls]\na = f9, escape, F1, f11, Space, space, Z\nb = I\nb = \"incomplete\n", warnings);
        CHECK(back.keys[kCtlA] == std::vector<std::string>({"Space", "Z"}));
        CHECK(back.keys[kCtlB] == std::vector<std::string>({"I"}));
        CHECK(warnings.size() == 5);  // the four kept keys and the open quote

        // The controllers' buttons: each control its own by default (a file
        // from before they were saved reads so), any of them or none by hand,
        // and back to the defaults with the keys.
        CHECK(default_settings().pad == default_pad_map());
        warnings.clear();
        back = parse_settings("[controls]\na = Space\n", warnings);
        CHECK(warnings.empty() && back.pad == default_pad_map());
        s.pad[kCtlA] = kCtlRightTrigger;
        s.pad[kCtlRightTrigger] = kCtlA;
        s.pad[kCtlLeftThumb] = kControlCount;
        back = parse_settings(settings_text(s), warnings);
        CHECK(warnings.empty() && back.pad == s.pad);
        CHECK(has(settings_text(s), "pad_a = right_trigger") && has(settings_text(s), "pad_left_stick_click = none"));
        back = parse_settings("[controls]\npad_b = left_stick_up\npad_x = start\npad_y = nothing\npad_nothing = a\n", warnings);
        CHECK(back.pad[kCtlB] == kCtlLeftStickUp && back.pad[kCtlX] == kCtlStart && back.pad[kCtlY] == kCtlY && warnings.size() == 2);
        default_keys(back);
        CHECK(back.pad == default_pad_map());
        s.pad = default_pad_map();

        uint32_t x = 0, y = 0;
        s.resolution = 0;
        resolution_scale(s, std::numeric_limits<float>::quiet_NaN(), UINT32_MAX, &x, &y);
        CHECK(x == 4 && y == 4);
        resolution_scale(s, std::numeric_limits<float>::max(), 960, &x, &y);
        CHECK(x == 8 && y == 2);
    }

    // On and off as a hand-edited file may spell them: any case; anything
    // else is still named and left at its default.
    {
        std::vector<std::string> warnings;
        const Settings d = default_settings();
        Settings s = parse_settings("[display]\nfullscreen = True\nvsync = OFF\nsmooth = Yes\n[sound]\nmute_unfocused = nO\n", warnings);
        CHECK(warnings.empty() && s.fullscreen && !s.vsync && s.smooth && !s.mute_unfocused);
        s = parse_settings("[display]\nfullscreen = truee\nvsync = 2\n", warnings);
        CHECK(warnings.size() == 2 && s.fullscreen == d.fullscreen && s.vsync == d.vsync);
    }
    // Sections, names and words in any case too; key names keep theirs.
    {
        std::vector<std::string> warnings;
        const Settings s = parse_settings("[Display]\nScaling = Fit\nLook = CRT\nAntialiasing = FSR3\nFSR3_Mode = Quality\n"
                                          "Frame_Rate = Unlimited\nAspect = Auto\nResolution = AUTO\nHUD = Middle\n"
                                          "[CONTROLS]\nA = Space, K\nPad_B = Right_Trigger\n",
                                          warnings);
        CHECK(warnings.empty());
        CHECK(s.scaling == Settings::Scaling::Fit && s.look == Settings::Look::Crt && s.fsr3 == Settings::Fsr3::Quality);
        CHECK(s.frame_rate == Settings::FrameRate::Unlimited && s.aspect_w == 0 && s.resolution == 0 && s.hud == Settings::Hud::Middle);
        CHECK(s.keys[kCtlA] == std::vector<std::string>({"Space", "K"}) && s.pad[kCtlB] == kCtlRightTrigger);
    }


    // The defaults: written, read back, written again: the same text, no warnings.
    {
        const Settings d = default_settings();
        const std::string text = settings_text(d);
        std::vector<std::string> warnings;
        const Settings back = parse_settings(text, warnings);
        CHECK(warnings.empty());
        CHECK(settings_text(back) == text);
        for (const char* section : {"[display]", "[controls]", "[sound]", "[console]"}) CHECK(has(text, section));
        for (const char* key : {"fullscreen =", "scaling =", "smooth =", "fsr =", "sharpness =", "antialiasing =", "fsr3_mode =", "fsr3_frame_generation =", "performance_overlay =", "look =", "scanlines =", "mask =",
                                "vsync =", "frame_rate =", "low_latency =", "anisotropy =", "texture_packs =", "dump_textures =", "aspect =", "resolution =", "hud =", "rumble =",
                                "hud_placement =", "hud_inset_x =", "hud_inset_y =", "volume =", "channels =", "language =", "holiday_costume =",
                                "graphics_card =", "pause_asleep ="})
            CHECK(has(text, key));
        // Every control of the Xbox controller has a line, and the defaults give the keyboard the face buttons.
        for (uint32_t c = 0; c < kControlCount; ++c) CHECK(has(text, control_name(Control(c))));
        CHECK(!d.keys[kCtlA].empty() && !d.keys[kCtlStart].empty());
        CHECK(has(text, "Road Rage"));
        CHECK(settings_file("folder").filename() == "roadrage.ini");
    }
    // Everything changed from its default survives the round trip.
    {
        Settings s = default_settings();
        s.fullscreen = true;
        s.scaling = Settings::Scaling::Integer;
        s.smooth = true;
        s.fsr = true;
        s.sharpness = 35;
        s.smaa = true;
        s.look = Settings::Look::Crt;
        s.scanlines = 10;
        s.mask = 90;
        s.vsync = false;
        s.frame_rate = Settings::FrameRate::Unlimited;
        s.low_latency = false;
        s.performance_overlay = true;
        s.anisotropy = 16;
        s.texture_packs = false, s.dump_textures = true;
        s.aspect_w = 21, s.aspect_h = 9;
        s.resolution = 3;
        s.hud = Settings::Hud::Middle;
        s.hud_placement = Settings::HudPlacement::Custom;
        s.hud_inset_x = 5;
        s.hud_inset_y = 25;
        s.draw_distance = 16;
        s.rumble = false;
        s.keys[kCtlA] = {"Z", "Return"};
        s.keys[kCtlBlack].clear();
        s.volume = 5;
        s.channels = 6;
        s.sound_device = "USB interface";
        s.language = 4;
        s.holiday_costume = Settings::HolidayCostume::NewYear;
        s.cheats = 0b1000100001, s.hidden_car = Settings::HiddenCar::RedBrick, s.opening_films = false, s.field_of_view = 125, s.trigger_deadzone = 30, s.keyboard_steering = 180, s.hide_hud = true, s.tilt_steering = 35, s.ease_resolution = false, s.second_keys = true, s.gas_latch = Settings::GasLatch::RightTrigger;
        std::vector<std::string> warnings;
        const Settings b = parse_settings(std::string("\xEF\xBB\xBF") + settings_text(s), warnings);  // read past an editor's byte-order mark
        CHECK(warnings.empty());
        CHECK(b.fullscreen && b.scaling == Settings::Scaling::Integer && b.smooth && b.fsr && b.sharpness == 35 && b.smaa);
        CHECK(b.look == Settings::Look::Crt && b.scanlines == 10 && b.mask == 90 && !b.vsync);
        CHECK(b.fsr3 == Settings::Fsr3::Off);
        // FSR 3 is the anti-aliasing, in its mode (either key first), and SMAA's off with it.
        const Settings f = parse_settings("[display]\nfsr3_mode = balanced\nantialiasing = fsr3\n", warnings);
        CHECK(warnings.empty() && f.fsr3 == Settings::Fsr3::Balanced && !f.smaa);
        CHECK(parse_settings(settings_text(f), warnings).fsr3 == Settings::Fsr3::Balanced);
        CHECK(parse_settings("[display]\nantialiasing = fsr3\n", warnings).fsr3 == Settings::Fsr3::Native);
        CHECK(parse_settings("[display]\nfsr3_frame_generation = on\n", warnings).fsr3_fg);
        CHECK(parse_settings("[display]\nfsr3_mode = performance\n", warnings).fsr3 == Settings::Fsr3::Off);
        CHECK(warnings.empty());
        CHECK(b.frame_rate == Settings::FrameRate::Unlimited && !b.low_latency && b.performance_overlay && b.anisotropy == 16);
        CHECK(!b.texture_packs && b.dump_textures);
        CHECK(b.aspect_w == 21 && b.aspect_h == 9 && b.resolution == 3 && b.hud == Settings::Hud::Middle);
        CHECK(b.hud_placement == Settings::HudPlacement::Custom && b.hud_inset_x == 5 && b.hud_inset_y == 25);
        CHECK(b.draw_distance == 16);
        CHECK(!b.rumble && b.keys[kCtlA] == std::vector<std::string>({"Z", "Return"}) && b.keys[kCtlBlack].empty());
        CHECK(b.volume == 5 && b.channels == 6 && b.sound_device == "USB interface" && b.language == 4);
        CHECK(b.holiday_costume == Settings::HolidayCostume::NewYear);
        CHECK(b.cheats == s.cheats && b.hidden_car == s.hidden_car && !b.opening_films && b.field_of_view == 125 && b.trigger_deadzone == 30 && b.keyboard_steering == 180 && b.hide_hud && b.tilt_steering == 35 && !b.ease_resolution && b.second_keys && b.gas_latch == s.gas_latch);
        CHECK(settings_text(s).contains("cheats = night, slow_motion, time_trial\n"));
        {  // By hand, in any case; a name there is none of leaves them off.
            std::vector<std::string> notes;
            CHECK(parse_settings("[console]\ncheats = No_Map,special_moves ,\nhidden_car = Nuclear_Bus\n", notes).cheats == 0b10010000 && notes.empty());
            CHECK(parse_settings("[console]\ncheats = night, god_mode\n", notes).cheats == 0 && notes.size() == 1);
            CHECK(parse_settings("[display]\nfield_of_view = 79\n[controls]\ntrigger_deadzone = 51\n", notes).field_of_view == 100 && notes.size() == 3);
        }
        {  // The mute, the night mode and the buttons on the screen put elsewhere: off, and kept.
            const Settings usual = default_settings();
            CHECK(!usual.muted && usual.mute_key.empty() && usual.mute_button.empty() && !usual.night_mode && usual.touch_moved == TouchMoves{} && !usual.phone_rumble && !usual.touch_feel);
            Settings own = usual;
            own.muted = own.night_mode = own.phone_rumble = own.touch_feel = true, own.mute_key = ";", own.mute_button = "paddle1";
            own.touch_moved[size_t(TouchPart::Face)] = {-12, 40}, own.touch_moved[size_t(TouchPart::Pad)] = {0, -7};
            std::vector<std::string> said;
            const Settings read = parse_settings(settings_text(own), said);
            CHECK(said.empty() && read.muted && read.night_mode && read.phone_rumble && read.touch_feel && read.mute_key == ";" && read.mute_button == "paddle1");
            CHECK(read.touch_moved == own.touch_moved);
            for (const char* bad : {"face", "face 1", "face 1 2 3", "nose 1 2", "face 3000 0", "face a b"}) {
                said.clear();
                CHECK(parse_settings("[controls]\ntouch_moved = " + std::string(bad) + "\n", said).touch_moved == TouchMoves{} && said.size() == 1);
            }
        }
        {  // Several settings by one choice; what isn't theirs stays.
            Settings s1 = default_settings();
            s1.brightness = 80, s1.fsr3 = Settings::Fsr3::Quality, s1.fsr3_fg = true;
            for (const Quality q : {Quality::Light, Quality::Balanced, Quality::Best}) {
                choose_quality(s1, q);
                for (const Quality other : {Quality::Light, Quality::Balanced, Quality::Best}) CHECK(has_quality(s1, other) == (other == q));
            }
            CHECK(s1.brightness == 80 && s1.fsr3 == Settings::Fsr3::Off && !has_least_delay(s1));
            choose_least_delay(s1);
            CHECK(has_least_delay(s1) && has_quality(s1, Quality::Best) && s1.frame_rate == default_settings().frame_rate);
        }
        {
            Settings own = default_settings();
            own.brightness = 60, own.contrast = 70, own.gamma = 180, own.saturation = 0, own.colour_aid = Settings::ColourAid::Tritanopia;
            own.frame_rate = Settings::FrameRate::Limit, own.frame_rate_limit = 90, own.match_refresh = true, own.menu_size = 150, own.menu_language = 3;
            own.mono = true, own.balance = -40, own.sound_latency = 35;
            std::vector<std::string> notes;
            const Settings read = parse_settings(settings_text(own), notes);
            CHECK(notes.empty() && read.brightness == 60 && read.contrast == 70 && read.gamma == 180 && read.saturation == 0);
            CHECK(read.colour_aid == Settings::ColourAid::Tritanopia && read.frame_rate == Settings::FrameRate::Limit && read.frame_rate_limit == 90);
            CHECK(read.match_refresh && read.menu_size == 150 && read.menu_language == 3 && read.mono && read.balance == -40 && read.sound_latency == 35);
            // Compared with the console's picture: its colours, but the aid a player needs stays.
            set_original_display(own, true);
            CHECK(own.brightness == 100 && own.saturation == 100 && own.colour_aid == Settings::ColourAid::Tritanopia);
            set_original_display(own, false);
            CHECK(own.brightness == 60 && own.saturation == 0);
            default_display(own), default_game(own);
            CHECK(own.menu_language == 3);  // (the menu's language stays: with it gone, a player might not find the way back)
            own.menu_language = 0;
            CHECK(settings_text(own) == settings_text(default_settings()));
            parse_settings("[sound]\nbalance = 101\nlatency = 5\n[display]\nframe_rate_limit = 9\n", notes);
            CHECK(notes.size() == 3);
        }
        CHECK(parse_settings("[console]\nholiday_costume = Halloween\n", warnings).holiday_costume == Settings::HolidayCostume::Halloween);
        CHECK(warnings.empty());
        CHECK(parse_settings("[console]\nholiday_costume = easter\n", warnings).holiday_costume == Settings::HolidayCostume::Calendar);
        CHECK(warnings.size() == 1);
        CHECK(settings_text(b) == settings_text(s));
    }
    // Lines that can't be read: each named, each left at its default, the rest still read.
    {
        std::vector<std::string> warnings;
        const Settings d = default_settings();
        const Settings s = parse_settings("[display]\nvsync = maybe\nanisotropy = 99\nnonsense\nsharpness = 50\n"
                                          "[sound]\nvolume = 101\nchannels = 4\n[console]\nlanguage = 9\n[nowhere]\nkey = 1\n",
                                          warnings);
        CHECK(warnings.size() == 7);
        CHECK(s.vsync == d.vsync && s.anisotropy == d.anisotropy && s.volume == d.volume && s.channels == d.channels && s.language == d.language);
        CHECK(s.sharpness == 50);
        for (const std::string& w : warnings) CHECK(w.starts_with("line "));
    }
    // The picture's shape and the render resolution.
    {
        std::vector<std::string> warnings;
        const Settings s = parse_settings("[display]\nhud_placement = unknown\nhud_inset_x = 26\nhud_inset_y = -1\n", warnings);
        CHECK(warnings.size() == 3);
        CHECK(s.hud_placement == Settings::HudPlacement::Original && s.hud_inset_x == 0 && s.hud_inset_y == 0);
    }

    // The picture's shape and the render resolution.
    {
        Settings s = default_settings();
        {
            // Shapes outside 4:3 to 4:1 are named and left at the default.
            std::vector<std::string> aspect_warnings;
            const Settings narrow = parse_settings("[display]\naspect = 1:1\n", aspect_warnings);
            const Settings wide = parse_settings("[display]\naspect = 5:1\n", aspect_warnings);
            // Each shape the menu offers is the one its name says, and what "21:9 ultrawide" wrote before is that one now.
            for (const PictureShape& k : kPictureShapes) CHECK(!k.w || std::string_view(k.name).starts_with(std::to_string(k.w) + ":" + std::to_string(k.h)));
            const Settings ultrawide = parse_settings("[display]\naspect = 64:27\n", aspect_warnings);
            CHECK(ultrawide.aspect_w == 21 && ultrawide.aspect_h == 9);
            CHECK(aspect_warnings.size() == 2 && narrow.aspect_w == default_settings().aspect_w && wide.aspect_h == default_settings().aspect_h);
            const Settings edge = parse_settings("[display]\naspect = 4:1\n", aspect_warnings);
            const Settings original = parse_settings("[display]\naspect = 4:3\n", aspect_warnings);
            CHECK(aspect_warnings.size() == 2 && edge.aspect_w == 4 && edge.aspect_h == 1 && original.aspect_h == 3);
        }
        CHECK(aspect_ratio(s, 2.0f) == 2.0f);  // auto: the screen's own
        s.aspect_w = 4, s.aspect_h = 3;
        CHECK(aspect_ratio(s, 2.0f) > 1.33f && aspect_ratio(s, 2.0f) < 1.34f);
        uint32_t x = 0, y = 0;
        s.resolution = 2;
        resolution_scale(s, 4.0f / 3.0f, 1440, &x, &y);
        CHECK(x == 2 && y == 2);
        s.resolution = 0;  // auto: the nearest whole multiple of 480 lines to what is shown
        resolution_scale(s, 4.0f / 3.0f, 1440, &x, &y);
        CHECK(y == 3 && x >= 3);
        // A 4K screen's lines at most by itself; 5x and 6x for who asks.
        resolution_scale(s, 16.0f / 9.0f, 2160, &x, &y);
        CHECK(y == 4 && x == 5);
        std::vector<std::string> notes;
        resolution_scale(parse_settings("[display]\nresolution = 6\n", notes), 16.0f / 9.0f, 1080, &x, &y);
        CHECK(notes.empty() && y == 6 && x == 8);
        CHECK(parse_settings("[display]\nresolution = 7\n", notes).resolution == 0 && notes.size() == 1 && notes[0].contains("auto or 1-6"));
        notes.clear();
        CHECK(!parse_settings("[display]\nease_resolution = 3\n", notes).resolution && notes.size() == 1 && notes[0].contains("on or off"));
        // (As written and read again, and back to the defaults.)
        Settings kept = default_settings();
        CHECK(!kept.battery_sixty && !kept.face_letters);
        kept.battery_sixty = kept.face_letters = true, kept.resolution = 5;
        notes.clear();
        Settings again = parse_settings(settings_text(kept), notes);
        CHECK(notes.empty() && again.battery_sixty && again.face_letters && again.resolution == 5);
        default_display(again);
        CHECK(!again.battery_sixty && !again.resolution && again.face_letters);
        default_controls(again);
        CHECK(!again.face_letters);
    }
    // The keys the program keeps for itself can't be given to the game.
    CHECK(key_reserved("Escape") && key_reserved("F1") && key_reserved("F3") && key_reserved("F9") && key_reserved("F11") &&
          !key_reserved("Space"));
    {
        // F3 switches the frame times at every press: a control given it in
        // the file keeps only its other keys.
        std::vector<std::string> warnings;
        const Settings parsed = parse_settings("[controls]\na = F3, Space\n", warnings);
        CHECK(warnings.size() == 1 && parsed.keys[kCtlA] == std::vector<std::string>{"Space"});
    }

    // A file saved as UTF-16 (Notepad's "Unicode", either byte order, with
    // its byte-order mark) reads as the same text in UTF-8, characters
    // outside the basic plane too; and lines ended by a lone CR (an old Mac
    // editor's) are lines.
    {
        const std::u16string text = u"[sound]\r\nvolume = 33\r\ndevice = Kopfh\u00f6rer \U0001F3A7\r\n[display]\r\nvsync = off\r\n";
        for (const bool big : {false, true}) {
            std::string bytes = big ? "\xfe\xff" : "\xff\xfe";
            for (const char16_t unit : text) {
                const char high = char(unit >> 8), low = char(unit & 0xFF);
                bytes.push_back(big ? high : low);
                bytes.push_back(big ? low : high);
            }
            std::vector<std::string> warnings;
            const Settings s = parse_settings(bytes, warnings);
            CHECK(warnings.empty() && s.volume == 33 && !s.vsync);
            CHECK(s.sound_device == "Kopfh\xc3\xb6rer \xf0\x9f\x8e\xa7");
        }
        std::vector<std::string> warnings;
        const Settings mac = parse_settings("[sound]\rvolume = 44\r[display]\rvsync = off\r", warnings);
        CHECK(warnings.empty() && mac.volume == 44 && !mac.vsync);
    }
    // Comments in either INI convention, '#' after a value or ';' starting a
    // line, are skipped, not warned about.
    {
        std::vector<std::string> warnings;
        const Settings s = parse_settings("; written by hand\n[sound]\n; volume = 3\nvolume = 7 # quieter\n[controls]\na = ;, Z\n", warnings);
        CHECK(warnings.empty() && s.volume == 7 && s.keys[kCtlA] == std::vector<std::string>({";", "Z"}));
    }
    // And a ';' comment after a section or a value, but not in a key's or a
    // device's name; the lines after such a section are read in it.
    {
        std::vector<std::string> warnings;
        const Settings s = parse_settings("[display] ; the picture\nvsync = off ; tears\naspect = 16:9\t; wide\n[sound];\n"
                                          "[controls]\npad_a = b ; swapped\na = Z, ;\n[sound]\nvolume = 7 ;\ndevice = Desk ; left\n",
                                          warnings);
        CHECK(warnings.empty() && !s.vsync && s.aspect_w == 16 && s.volume == 7);
        CHECK(s.pad[kCtlA] == kCtlB && s.keys[kCtlA] == std::vector<std::string>({"Z", ";"}) && s.sound_device == "Desk ; left");
    }
    // Texture filtering has only the levels the file names.
    {
        std::vector<std::string> warnings;
        CHECK(parse_settings("[display]\nanisotropy = 3\n", warnings).anisotropy == 1);
        CHECK(warnings.size() == 1 && has(warnings[0], "1, 2, 4, 8 or 16 expected"));
        warnings.clear();
        for (const uint32_t level : {1u, 2u, 4u, 8u, 16u})
            CHECK(parse_settings("[display]\nanisotropy = " + std::to_string(level) + "\n", warnings).anisotropy == level);
        CHECK(warnings.empty());
    }
    // The Original comparison is the console's draw distance too, and gives
    // the player's back.
    {
        Settings s = default_settings();
        s.draw_distance = 8;
        set_original_display(s, true);
        CHECK(s.draw_distance == 1 && has(settings_text(s), "draw_distance = 8"));
        set_original_display(s, false);
        CHECK(s.draw_distance == 8);
    }
    // Each page back to its defaults, the other pages' settings left alone.
    {
        Settings changed = default_settings();
        changed.fullscreen = true;
        changed.scaling = Settings::Scaling::Integer, changed.smooth = changed.fsr = changed.fsr3_fg = true, changed.sharpness = 5;
        changed.fsr3 = Settings::Fsr3::Quality, changed.look = Settings::Look::Crt, changed.scanlines = changed.mask = 1;
        changed.vsync = changed.low_latency = changed.texture_packs = false, changed.performance_overlay = changed.dump_textures = true;
        changed.frame_rate = Settings::FrameRate::Unlimited, changed.anisotropy = 8, changed.aspect_w = 16, changed.aspect_h = 9;
        changed.resolution = 2, changed.hud = Settings::Hud::Middle, changed.hud_placement = Settings::HudPlacement::Custom;
        changed.hud_inset_x = changed.hud_inset_y = 3;
        changed.draw_distance = 4, changed.field_of_view = 120, changed.cheats = 3, changed.hidden_car = Settings::HiddenCar::NuclearBus, changed.opening_films = false;
        changed.trigger_deadzone = 9, changed.keyboard_steering = 50, changed.hide_hud = true, changed.tilt_steering = 20, changed.second_keys = true, changed.gas_latch = Settings::GasLatch::A, changed.holiday_costume = Settings::HolidayCostume::Christmas, changed.volume = 1;
        changed.mute_unfocused = true, changed.channels = 2, changed.sound_device = "Desk", changed.language = 3;
        changed.rumble = false, changed.rumble_strength = 5, changed.stick_deadzone = 20, changed.stick_sensitivity = 70, changed.keyboard_player = 2;
        changed.touch = Settings::Touch::Always, changed.touch_size = 70, changed.touch_opacity = 20, changed.touch_left_handed = true;
        changed.auto_pause = true, changed.keys[kCtlA] = {"Z"}, changed.pad[kCtlA] = kCtlB;
        changed.pause_asleep = false;
        // The ones that aren't at their defaults, for a report: no device's name.
        {
            Settings few = default_settings();
            CHECK(changed_settings(few).empty());
            few.volume = 40, few.sound_device = "Somebody's headset", few.graphics_card = "GPU; the \"second\"", few.pad[kCtlA] = kExtraPaddle2;
            const std::vector<std::string> lines = changed_settings(few);
            CHECK(lines.size() == 3 && std::ranges::find(lines, "volume = 40") != lines.end());
            CHECK(std::ranges::none_of(lines, [](const std::string& l) { return l.contains("headset"); }));
            std::vector<std::string> none;
            const Settings read = parse_settings(settings_text(few), none);
            CHECK(none.empty() && read.graphics_card == few.graphics_card && read.pad[kCtlA] == kExtraPaddle2 && read.pause_asleep);
            CHECK(!parse_settings("[controls]\npause_asleep = off\n", none).pause_asleep && none.empty());
        }
        Settings s = changed;
        default_display(s);
        CHECK(s.fullscreen && s.volume == 1 && s.draw_distance == 4 && !s.rumble && s.keys[kCtlA] == changed.keys[kCtlA]);
        default_game(s);
        CHECK(!s.rumble && s.pad[kCtlA] == kCtlB);
        default_controls(s);
        s.fullscreen = false;
        CHECK(settings_text(s) == settings_text(default_settings()));  // nothing any page has is missed
        s = changed;
        set_original_display(s, true);
        default_display(s);  // out of the comparison, which would bring the old settings back
        CHECK(!s.enhanced_display && s.anisotropy == 1 && s.aspect_w == 0 && s.draw_distance == 4);
    }
    // A warning says what was wrong, so a hand edit can be put right: the
    // values a setting takes, a name no section has, a section no file has,
    // a setting before any section.
    {
        std::vector<std::string> warnings;
        (void)parse_settings("volume = 3\n[sound]\nvolume = 150\nchannels = 4\n[display]\nvsink = on\nvsync = maybe\n[audio]\nvolume = 5\n",
                             warnings);
        CHECK(warnings.size() == 6);
        if (warnings.size() == 6) {
            CHECK(has(warnings[0], "line 1: ") && has(warnings[0], "before any [section]"));
            CHECK(has(warnings[1], "line 3: ") && has(warnings[1], "0-100 expected"));
            CHECK(has(warnings[2], "0, 2 or 6 expected"));
            CHECK(has(warnings[3], "\"vsink\" isn't a setting in [display]"));
            CHECK(has(warnings[4], "on or off expected"));
            CHECK(has(warnings[5], "[audio] isn't a section"));
        }
        for (const std::string& w : warnings) CHECK(w.ends_with("(ignored)"));
    }
    // Lines this version doesn't know (a newer version's setting, a section of
    // its own) are written back as they were, each in its section, so a save
    // here doesn't drop them; a known setting's value that can't be read
    // isn't (the setting's value in effect is written in its place).
    {
        std::vector<std::string> warnings;
        const Settings s = parse_settings("[display]\nvsync = off\nfuture_mode = Bright # a comment\n[controls]\nturbo = on\n"
                                          "pad_turbo = a\n[Network]\nPort = 1234\n[sound]\nvolume = loud\n",
                                          warnings);
        CHECK(warnings.size() == 5 && !s.vsync);
        const std::string text = settings_text(s);
        CHECK(has(text, "\nfuture_mode = Bright\n") && has(text, "\nturbo = on\n") && has(text, "\npad_turbo = a\n"));
        CHECK(has(text, "\n[network]\nPort = 1234\n") && !has(text, "\nvolume = loud\n"));
        CHECK(text.find("future_mode") < text.find("[controls]") && text.find("turbo = on") > text.find("[controls]"));
        CHECK(text.find("turbo = on") < text.find("[sound]") && text.find("pad_turbo = a") < text.find("[sound]"));
        // Read again and written again: the same text, nothing doubled.
        warnings.clear();
        const Settings again = parse_settings(text, warnings);
        CHECK(warnings.size() == 4 && settings_text(again) == text);
        // The defaults keep nothing extra.
        CHECK(default_settings().unknown.empty());
    }
    // A key on more than one control (a hand edit) is named, once, with the
    // controls it presses; the defaults have none.
    {
        Settings s = default_settings();
        CHECK(shared_keys(s).empty());
        s.keys[kCtlA] = {"Return", "Space"};
        s.keys[kCtlX] = {"return"};
        const std::vector<std::string> notes = shared_keys(s);
        CHECK(notes.size() == 1);
        if (notes.size() == 1) CHECK(notes[0] == "Return presses all of A, X and Start");
        s.keys[kCtlX] = {"J"};
        const std::vector<std::string> two = shared_keys(s);
        CHECK(two.size() == 1 && two[0] == "Return presses both A and Start");
    }
    // A settings file that is a link to a copy elsewhere (a synced folder):
    // saved through the link, which stays a link. (Where links can't be made
    // without rights, as on Windows outside developer mode, not checked.)
    {
        namespace fs = std::filesystem;
        const fs::path base = fs::temp_directory_path() / ("qilin-roadrage-settings-link-" + std::to_string(std::random_device{}()));
        std::error_code ec;
        fs::remove_all(base, ec);
        fs::create_directories(base / "synced", ec);
        fs::create_directories(base / "data", ec);
        const fs::path copy = base / "synced" / "roadrage.ini";
        Settings s = default_settings();
        CHECK(atomic_write(copy, settings_text(s)));
        fs::create_symlink(copy, settings_file(base / "data"), ec);
        if (!ec) {
            s.volume = 12;
            CHECK(save_settings(base / "data", s));
            CHECK(fs::is_symlink(fs::symlink_status(settings_file(base / "data"))));
            std::string text;
            CHECK(read_file(copy, text));
            std::vector<std::string> warnings;
            CHECK(parse_settings(text, warnings).volume == 12 && load_settings(base / "data").volume == 12);
        }
        fs::remove_all(base, ec);
    }

    // A settings file that's there but can't be read (here a folder in its
    // place; for a player, a cloud copy not downloaded): the defaults, which
    // are never saved over it, by the menu or anything else.
    {
        namespace fs = std::filesystem;
        const fs::path base = fs::temp_directory_path() / ("qilin-roadrage-settings-unread-" + std::to_string(std::random_device{}()));
        std::error_code ec;
        const fs::path fresh = base / "fresh";
        CHECK(menu_language_in(fresh) == 0 && !std::filesystem::exists(settings_file(fresh)));  // (asked before the file is there)
        const Settings first = load_settings(fresh);
        CHECK(first.first_start && first.volume == default_settings().volume && fs::is_regular_file(settings_file(fresh), ec));
        const Settings next = load_settings(fresh);
        CHECK(!next.first_start && !next.unread);
        // Made by a frontend before the game ever ran: its settings, and still the first start, once.
        const fs::path offered = base / "offered";
        fs::create_directories(offered, ec);
        for (const char* few : {"[display]\nfullscreen = on\n[sound]\nvolume = 40\n", "[display]\r\nfullscreen=on\r\n\r\n[sound]\r\nvolume=40\r\n"}) {
            CHECK(atomic_write(settings_file(offered), few));
            const Settings asked = load_settings(offered);
            CHECK(asked.first_start && asked.fullscreen && asked.volume == 40);
            const Settings after = load_settings(offered);
            CHECK(!after.first_start && after.fullscreen && after.volume == 40);
        }
        CHECK(atomic_write(settings_file(offered), "[display]\nmenu_language = french\n") && menu_language_in(offered) == 3);
        const fs::path blocked = base / "blocked";
        fs::create_directories(settings_file(blocked), ec);
        Settings unread = load_settings(blocked);
        CHECK(!unread.first_start && unread.unread && unread.volume == default_settings().volume);
        unread.volume = 9;
        CHECK(!save_settings(blocked, unread) && fs::is_directory(settings_file(blocked)));
        Settings kept = load_settings(fresh);
        kept.unread = true;  // (as if this one, readable now, hadn't been at the start)
        kept.volume = 9;
        CHECK(!save_settings(fresh, kept) && load_settings(fresh).volume == default_settings().volume);
#if defined(_WIN32)
        // Held by another program as the game starts (a sync client, a backup) and let go a moment later: waited for,
        // or the player's settings were left out, and no change saved, for the whole run.
        Settings mine = load_settings(fresh);
        mine.volume = 31;
        CHECK(save_settings(fresh, mine));
        const HANDLE held = CreateFileW(settings_file(fresh).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        std::string now;
        CHECK(!read_file(settings_file(fresh), now));
        std::thread other([held] {
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            CloseHandle(held);
        });
        const Settings waited = load_settings(fresh);
        other.join();
        CHECK(!waited.unread && waited.volume == 31);
#endif
        fs::remove_all(base, ec);
    }

    // A data folder outside the code page (on Windows, a Japanese or accented
    // user name in LOCALAPPDATA): the folder is the one named, the settings
    // are saved there and read back, and a log written there reads back.
    {
        namespace fs = std::filesystem;
        const fs::path base = (fs::temp_directory_path() / fs::path(u8"qilin-テスト-éè")).concat("-" + std::to_string(std::random_device{}()));
        std::error_code ec;
        fs::remove_all(base, ec);
        {
            const DataVar keep;
            DataVar::set(base.c_str());
            const fs::path folder = default_data_folder();
            CHECK(qilin::utf8_path(folder).starts_with(qilin::utf8_path(base)));
            CHECK(folder.filename() == "roadrage");
            Settings s = default_settings();
            s.volume = 5;
            s.sharpness = 35;
            s.hud_placement = Settings::HudPlacement::Custom;
            s.hud_inset_x = 7;
            s.hud_inset_y = 9;
            fs::create_directories(folder, ec);
        const auto entry = settings_file(folder);
        const auto first_contents = settings_text(s);
        Settings other = s;
        other.volume = 8;
        const auto second_contents = settings_text(other);
        bool first = false, second = false;
        std::thread first_writer([&] { first = atomic_create(entry, first_contents); });
        std::thread second_writer([&] { second = atomic_create(entry, second_contents); });
        first_writer.join();
        second_writer.join();
        CHECK(first != second);
        CHECK(load_settings(folder).volume == (first ? s.volume : other.volume));
        CHECK(!atomic_create(entry, "[sound]\nvolume = 99\n"));
        CHECK(fs::directory_iterator(folder) != fs::directory_iterator());
        // (One file and the last good start's copy, roadrage.ini.last: no temporary left.)
        CHECK(std::ranges::count_if(fs::directory_iterator(folder), fs::directory_iterator(), [](const fs::directory_entry& e) {
                  return e.path().filename() != "roadrage.ini.last";
              }) == 1);
        const auto missing_target = folder / "missing_target";
        const auto linked_folder = folder / "linked";
        fs::create_directories(linked_folder, ec);
        fs::create_symlink(missing_target, settings_file(linked_folder), ec);
        if (!ec) {
            CHECK(load_settings(linked_folder).volume == default_settings().volume);
            CHECK(fs::is_symlink(fs::symlink_status(settings_file(linked_folder))));
            CHECK(!fs::exists(missing_target));
        }
        CHECK(save_settings(folder, s));
            CHECK(fs::is_regular_file(settings_file(folder), ec));
            CHECK(!fs::exists(fs::path(settings_file(folder)).concat(".new"), ec));
            const Settings b = load_settings(folder);
            CHECK(b.volume == 5 && b.sharpness == 35);
            CHECK(b.hud_placement == Settings::HudPlacement::Custom && b.hud_inset_x == 7 && b.hud_inset_y == 9);
            if (std::FILE* f = qilin::open_file(folder / "run.log", "wb")) {
                CHECK(std::fputs("a log line\n", f) >= 0);
                std::fclose(f);
            } else {
                CHECK(!"the log opens");
            }
            std::string line;
            std::getline(std::ifstream(folder / "run.log", std::ios::binary), line);
            CHECK(line == "a log line");
        }
        CHECK(fs::exists(base, ec));
        fs::remove_all(base, ec);
    }

    // A settings file a power cut left as zeros (or empty): the last good
    // start's settings, the damaged file kept aside; a save with nothing
    // changed writes nothing; a file edited by hand while the game ran is
    // kept as .edited before the menu's save replaces it.
    {
        namespace fs = std::filesystem;
        const fs::path base = fs::temp_directory_path() / ("qilin-roadrage-settings-damaged-" + std::to_string(std::random_device{}()));
        std::error_code ec;
        fs::remove_all(base, ec);
        Settings s = load_settings(base);
        s.volume = 33;
        CHECK(save_settings(base, s));
        CHECK(load_settings(base).volume == 33);  // (the good start: kept as roadrage.ini.last)
        fs::path last = settings_file(base);
        last += ".last";
        CHECK(fs::is_regular_file(last, ec));
        CHECK(atomic_write(settings_file(base), std::string(4096, '\0')));
        const Settings restored = load_settings(base);
        CHECK(restored.volume == 33 && !restored.dropped_lines);
        fs::path damaged = settings_file(base);
        damaged += ".damaged";
        CHECK(fs::is_regular_file(damaged, ec));
        // A second one is kept beside the first, the same one once more not again.
        for (int twice = 0; twice < 2; ++twice) {
            CHECK(atomic_write(settings_file(base), std::string("[sound]\n\0", 9)) && load_settings(base).volume == 33);
            std::string first_kept, second_kept;
            CHECK(read_file(damaged, first_kept) && first_kept == std::string(4096, '\0'));
            CHECK(read_file(fs::path(damaged) += ".1", second_kept) && second_kept.size() == 9);
            CHECK(!fs::exists(fs::path(damaged) += ".2"));
        }
        // Unchanged: the file isn't written again (its time stays).
        const auto before = fs::last_write_time(settings_file(base), ec);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(save_settings(base, restored) && fs::last_write_time(settings_file(base), ec) == before);
        // Edited by hand meanwhile: kept beside it.
        CHECK(atomic_write(settings_file(base), "[sound]\nvolume = 7\n"));
        Settings mine = restored;
        mine.volume = 44;
        CHECK(save_settings(base, mine));
        fs::path edited = settings_file(base);
        edited += ".edited";
        std::string kept;
        CHECK(read_file(edited, kept) && kept == "[sound]\nvolume = 7\n");
        CHECK(load_settings(base).volume == 44);
        fs::remove_all(base, ec);
    }

    // Sound and controls: muting without the focus, the rumble's strength and
    // the sticks' dead zone, kept by the file; out of range named and left at the default.
    {
        Settings t = default_settings();
        CHECK(!t.mute_unfocused && t.rumble_strength == 100 && t.stick_deadzone == 0);
        t.mute_unfocused = true, t.rumble_strength = 35, t.stick_deadzone = 12;
        std::vector<std::string> notes;
        const Settings back = parse_settings(settings_text(t), notes);
        CHECK(notes.empty() && back.mute_unfocused && back.rumble_strength == 35 && back.stick_deadzone == 12);
        const Settings bad = parse_settings("[controls]\nrumble_strength = 101\nstick_deadzone = 51\n[sound]\nmute_unfocused = maybe\n", notes);
        CHECK(notes.size() == 3 && !bad.mute_unfocused && bad.rumble_strength == 100 && bad.stick_deadzone == 0);
        // The sticks' sensitivity and the keyboard's player.
        CHECK(t.stick_sensitivity == 100 && t.keyboard_player == 1 && !t.auto_pause);
        t.stick_sensitivity = 150, t.keyboard_player = 3, t.auto_pause = true;
        notes.clear();
        const Settings kept = parse_settings(settings_text(t), notes);
        CHECK(notes.empty() && kept.stick_sensitivity == 150 && kept.keyboard_player == 3 && kept.auto_pause);
        const Settings out = parse_settings("[controls]\nstick_sensitivity = 49\nkeyboard_player = 5\n", notes);
        CHECK(notes.size() == 2 && out.stick_sensitivity == 100 && out.keyboard_player == 1);
        // The controls on the screen: by themselves on phones alone unless asked for.
        CHECK(t.touch == Settings::Touch::Auto && t.touch_size == 100 && t.touch_opacity == 60 && !t.touch_left_handed);
        for (const Settings::Touch touch : {Settings::Touch::Always, Settings::Touch::Off, Settings::Touch::Auto}) {
            t.touch = touch, t.touch_size = 135, t.touch_opacity = 25, t.touch_left_handed = true;
            notes.clear();
            const Settings read = parse_settings(settings_text(t), notes);
            CHECK(notes.empty() && read.touch == touch && read.touch_size == 135 && read.touch_opacity == 25 && read.touch_left_handed);
        }
        const Settings odd = parse_settings("[controls]\ntouch_controls = Always\ntouch_size = 40\ntouch_opacity = 0\n", notes);
        CHECK(notes.size() == 2 && odd.touch == Settings::Touch::Always && odd.touch_size == 100 && odd.touch_opacity == 60);
        // A key the program keeps, given to a control by hand: said, not
        // left out in silence, and the file kept as it was (dropped_lines).
        notes.clear();
        const Settings reserved = parse_settings("[controls]\nstart = Return, escape\n", notes);
        CHECK(notes.size() == 1 && notes[0].find("escape") != std::string::npos && notes[0].find("Start") != std::string::npos);
        CHECK(reserved.dropped_lines && reserved.keys[kCtlStart] == std::vector<std::string>{"Return"});
    }
    // Saves kept in another game's folder, brought to the game's own: none is
    // lost, the newer of two is used, and it happens once.
    {
        namespace fs = std::filesystem;
        const fs::path base = fs::temp_directory_path() / ("qilin-roadrage-moved-" + std::to_string(std::random_device{}()));
        const fs::path from = base / "hit-and-run", to = base / "hit-and-run-usa", title = fs::path("partition1") / "UDATA" / "56550015";
        const auto now = fs::file_time_type::clock::now();
        const auto write = [](const fs::path& at, const std::string& text, fs::file_time_type when) {
            fs::create_directories(at.parent_path());
            std::ofstream(at, std::ios::binary) << text;
            fs::last_write_time(at, when);
        };
        const auto text = [](const fs::path& at) {
            std::string s;
            return read_file(at, s) ? s : std::string("(none)");
        };
        const auto hours = [&](int n) { return now - std::chrono::hours(n); };
        std::string said;
        CHECK(bring_saves(from, base / "first", &said) && saves_brought(base / "first"));  // nothing there: the other game's, made later, aren't this one's
        write(from / title / "TitleMeta.xbx", "title", hours(50));
        write(from / title / "A" / "save", "A shared", hours(9));
        write(from / "save-history" / title / "A" / "save" / "1.bin", "A before", hours(10));
        write(from / title / "B" / "save", "B shared, newer", hours(1));
        write(from / title / "B" / "meta", "B meta", hours(30));
        write(from / title / "C" / "save", "C shared, older", hours(20));
        write(from / "roadrage.ini", "[display]\nfullscreen = on\n", hours(3));
        write(from / "textures" / "load" / "x.png", "picture", hours(3));
        write(to / title / "B" / "save", "B own, older", hours(5));
        write(to / title / "C" / "save", "C own, newer", hours(2));
        write(to / title / "D" / "save", "D own", hours(2));
        // One that can't be copied: all as it was, and the game goes on with the other folder.
        write(to / "save-history" / "partition1", "a file in the way", now);
        CHECK(!bring_saves(from, to, &said) && !said.empty() && !saves_brought(to));
        CHECK(text(to / title / "A" / "save") == "(none)" && text(to / title / "B" / "save") == "B own, older");
        fs::remove(to / "save-history" / "partition1");
        CHECK(bring_saves(from, to, &said) && saves_brought(to));
        CHECK(text(to / title / "TitleMeta.xbx") == "title" && text(to / title / "A" / "save") == "A shared");
        CHECK(text(to / "save-history" / title / "A" / "save" / "1.bin") == "A before");
        CHECK(std::chrono::abs(fs::last_write_time(to / "save-history" / title / "A" / "save" / "1.bin") - hours(10)) < std::chrono::seconds(3));
        CHECK(text(to / title / "B" / "save") == "B shared, newer" && text(to / title / "B" / "meta") == "B meta");
        CHECK(text(to / "saves-before" / title / "B" / "save") == "B own, older");
        CHECK(text(to / title / "C" / "save") == "C own, newer" && text(to / title / "D" / "save") == "D own");
        CHECK(text(to / "roadrage.ini") == "[display]\nfullscreen = on\n" && text(to / "textures" / "load" / "x.png") == "picture");
        for (const char* save : {"A", "B", "C"}) CHECK(text(from / title / save / "save").find("shared") != std::string::npos);  // left there
        write(from / title / "E" / "save", "the other game's, later", now);
        write(from / title / "A" / "save", "the other game's, later", now);
        CHECK(bring_saves(from, to, &said) && text(to / title / "E" / "save") == "(none)" && text(to / title / "A" / "save") == "A shared");
        std::error_code ec;
        const fs::path done = to / "saves-brought.txt";
        // Played with an older version since, in the other folder: with the note gone the newer are brought again, once.
        fs::remove(done);
        write(from / title / "A" / "save", "A, played on", now + std::chrono::hours(1));
        CHECK(bring_saves(from, to, &said) && text(to / title / "A" / "save") == "A, played on" && text(to / "saves-before" / title / "A" / "save") == "A shared");
        CHECK(text(to / title / "C" / "save") == "C own, newer");
        const auto aside = [&] {
            int n = 0;
            for (const auto& e : fs::recursive_directory_iterator(to / "saves-before")) n += e.is_regular_file();
            return n;
        };
        // Cut off just before the note, and between the two renames of a save: finished at the next start, nothing put aside twice.
        const int before = aside();
        fs::remove(done);
        CHECK(bring_saves(from, to, &said) && aside() == before);
        fs::remove(done);
        fs::remove_all(to / title / "A");
        write(to / "saves-coming" / "save", "half", now);
        CHECK(bring_saves(from, to, &said) && text(to / title / "A" / "save") == "A, played on" && aside() == before && !fs::exists(to / "saves-coming"));
        // The note can't be written: not done, and the game goes on where it was. (At the next start the other game's
        // newer saves went over this one's own.)
        fs::remove(done);
        write(done / "in the way", "x", now);
        write(from / title / "D" / "save", "D shared, newer", now + std::chrono::hours(2));
        CHECK(!bring_saves(from, to, &said) && text(to / title / "D" / "save") == "D own");
        fs::remove_all(done);
        // The dates say nothing: a cloud's copy of an old state, dated the day it came, and a clock that was set back.
        const fs::path cloud = base / "cloud", old = fs::path("save-history") / title;
        write(from / old / "A" / "save" / "2.bin", "A of last month", hours(700));
        write(cloud / title / "A" / "save", "A of last month", now + std::chrono::hours(9));
        write(cloud / title / "B" / "save", "B later, by a clock set back", hours(90));
        write(cloud / title / "B" / "meta", "B meta", hours(90));
        write(cloud / old / "B" / "save" / "1.bin", "B shared, newer", hours(91));
        write(cloud / title / "C" / "save", "C shared, older", now + std::chrono::hours(9));
        write(from / old / "C" / "save" / "1.bin", "C before", hours(21));
        CHECK(bring_saves(from, cloud, &said));
        CHECK(text(cloud / title / "A" / "save") == "A, played on" && text(cloud / "saves-before" / title / "A" / "save") == "A of last month");
        CHECK(text(cloud / title / "B" / "save") == "B later, by a clock set back");
        CHECK(text(cloud / old / "C" / "save" / "1.bin") == "C before");  // the same save: its history comes along
        // A frontend's few settings, written before the first start, hold over the player's own of all the others.
        const fs::path asked = base / "asked";
        write(from / "roadrage.ini", "# mine\n[display]\nfullscreen = on\n[sound]\nvolume = 70\n", now);
        write(asked / "roadrage.ini", "[sound]\nvolume = 40\n", now);
        write(asked / "textures" / "load-coming" / "x.png", "half", now);
        CHECK(bring_saves(from, asked, &said) && text(asked / "textures" / "load" / "x.png") == "picture" && !fs::exists(asked / "textures" / "load-coming"));
        const Settings joined = load_settings(asked);
        CHECK(joined.fullscreen && joined.volume == 40 && !joined.first_start);
        // The two are one folder by a link of the player's: nothing is copied over itself.
        const fs::path linked = base / "linked";
        fs::create_directory_symlink(from, linked, ec);
        if (!ec) {
            CHECK(bring_saves(from, linked, &said) && saves_brought(linked) && text(from / title / "A" / "save") == "A, played on");
            CHECK(!fs::exists(from / "saves-before") && text(from / old / "A" / "save" / "2.bin") == "A of last month");
        }
        fs::remove_all(base, ec);
    }
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all settings tests passed\n");
    return 0;
}
