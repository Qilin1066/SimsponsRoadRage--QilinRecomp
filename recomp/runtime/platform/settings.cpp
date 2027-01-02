#include "settings.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <ranges>
#include <sstream>

#include "file_store.hpp"
#include "path.hpp"
#include "log.hpp"

namespace qilin::platform {
namespace {

struct ControlInfo {
    const char* name;
    const char* label;
    std::vector<std::string> keys;  // the defaults
};
const ControlInfo& info(Control c) {
    static const ControlInfo kInfo[kControlCount] = {
        {"a", "A", {"Space", "K"}},
        {"b", "B", {"L"}},
        {"x", "X", {"J"}},
        {"y", "Y", {"I"}},
        {"black", "Black", {"E"}},
        {"white", "White", {"Q"}},
        {"left_trigger", "Left trigger", {"Left Shift"}},
        {"right_trigger", "Right trigger", {"Right Shift", "O"}},
        {"start", "Start", {"Return"}},
        {"back", "Back", {"Backspace", "Tab"}},
        {"dpad_up", "D-pad up", {"Up"}},
        {"dpad_down", "D-pad down", {"Down"}},
        {"dpad_left", "D-pad left", {"Left"}},
        {"dpad_right", "D-pad right", {"Right"}},
        {"left_stick_up", "Left stick up", {"W"}},
        {"left_stick_down", "Left stick down", {"S"}},
        {"left_stick_left", "Left stick left", {"A"}},
        {"left_stick_right", "Left stick right", {"D"}},
        {"right_stick_up", "Right stick up", {"Keypad 8"}},
        {"right_stick_down", "Right stick down", {"Keypad 5"}},
        {"right_stick_left", "Right stick left", {"Keypad 4"}},
        {"right_stick_right", "Right stick right", {"Keypad 6"}},
        {"left_stick_click", "Left stick click", {"F"}},
        {"right_stick_click", "Right stick click", {"H"}},
    };
    return kInfo[c];
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Separators inside quoted settings are data. Backslashes escape the next
// character only inside quotes, so bare values keep their existing syntax.
size_t separator(std::string_view s, char delimiter) {
    bool quoted = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (quoted && s[i] == '\\' && i + 1 < s.size()) ++i;
        else if (s[i] == '"') quoted = !quoted;
        else if (!quoted && s[i] == delimiter) return i;
    }
    return std::string_view::npos;
}

// A comment in the other INI convention after a section or a value: a ';'
// with a space or tab before it ("vsync = on ; no tearing"). Not for text
// (key names, the sound device): ';' is a key's name and may be in a device's.
std::string without_semicolon_comment(const std::string& s) {
    for (size_t at = s.find(';'); at != std::string::npos; at = s.find(';', at + 1))
        if (at && (s[at - 1] == ' ' || s[at - 1] == '\t')) return trim(s.substr(0, at));
    return s;
}

bool read_string(const std::string& text, std::string& result) {
    if (!text.starts_with('"')) {
        result = text;
        return true;
    }
    std::string decoded;
    for (size_t i = 1; i < text.size(); ++i) {
        char ch = text[i];
        if (ch == '"') {
            if (i + 1 != text.size()) return false;
            result = std::move(decoded);
            return true;
        }
        if (ch == '\\') {
            if (++i == text.size()) return false;
            ch = text[i];
            switch (ch) {
                case 'n': ch = '\n'; break;
                case 'r': ch = '\r'; break;
                case 't': ch = '\t'; break;
                case '"': case '\\': break;
                default: return false;
            }
        }
        decoded.push_back(ch);
    }
    return false;
}

std::string write_string(const std::string& text) {
    if (text.find_first_of("#,\"\r\n") == std::string::npos && trim(text) == text) return text;
    std::string encoded(1, '"');
    for (char ch : text) {
        switch (ch) {
            case '\n': encoded += "\\n"; break;
            case '\r': encoded += "\\r"; break;
            case '\t': encoded += "\\t"; break;
            case '"': case '\\': encoded.push_back('\\'); [[fallthrough]];
            default: encoded.push_back(ch); break;
        }
    }
    encoded.push_back('"');
    return encoded;
}

std::string lower(std::string s) {
    for (char& ch : s)
        if (ch >= 'A' && ch <= 'Z') ch = char(ch + ('a' - 'A'));
    return s;
}

bool same_key(std::string_view a, std::string_view b) {
    const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch + ('a' - 'A')) : ch; };
    return std::ranges::equal(a, b, [&](char x, char y) { return lower(x) == lower(y); });
}

}  // namespace

// The file's text as UTF-8 with one '\n' a line: a file saved as UTF-16
// (Windows Notepad's "Unicode" and "Unicode big endian", told by their
// byte-order mark) converted, a UTF-8 byte-order mark dropped, and lines
// ended by "\r\n" or a lone '\r' (an old Mac editor's) taken as lines.
// Without this a UTF-16 file read as one warning a line and every setting
// at its default, and a '\r'-only one as a single line.
std::string normalized_text(const std::string& text) {
    std::string utf8;
    const bool le = text.starts_with("\xff\xfe"), be = text.starts_with("\xfe\xff");
    if (le || be) {
        const auto unit = [&](size_t at) {
            const uint32_t first = uint8_t(text[at]), second = uint8_t(text[at + 1]);
            return be ? (first << 8 | second) : (second << 8 | first);
        };
        utf8.reserve(text.size());
        for (size_t i = 2; i + 1 < text.size(); i += 2) {
            uint32_t cp = unit(i);
            if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < text.size()) {
                const uint32_t low = unit(i + 2);
                if (low >= 0xDC00 && low < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00), i += 2;
            }
            if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;  // an unpaired surrogate
            if (cp < 0x80) {
                utf8.push_back(char(cp));
            } else if (cp < 0x800) {
                utf8.push_back(char(0xC0 | cp >> 6)), utf8.push_back(char(0x80 | (cp & 0x3F)));
            } else if (cp < 0x10000) {
                utf8.push_back(char(0xE0 | cp >> 12)), utf8.push_back(char(0x80 | (cp >> 6 & 0x3F)));
                utf8.push_back(char(0x80 | (cp & 0x3F)));
            } else {
                utf8.push_back(char(0xF0 | cp >> 18)), utf8.push_back(char(0x80 | (cp >> 12 & 0x3F)));
                utf8.push_back(char(0x80 | (cp >> 6 & 0x3F))), utf8.push_back(char(0x80 | (cp & 0x3F)));
            }
        }
    } else {
        utf8 = text.starts_with("\xef\xbb\xbf") ? text.substr(3) : text;
    }
    if (utf8.find('\r') == std::string::npos) return utf8;
    std::string lines;
    lines.reserve(utf8.size());
    for (size_t i = 0; i < utf8.size(); ++i) {
        if (utf8[i] != '\r') lines.push_back(utf8[i]);
        else if (i + 1 == utf8.size() || utf8[i + 1] != '\n') lines.push_back('\n');
    }
    return lines;
}

namespace {

// In any case ("On", "TRUE"): roadrage.ini is edited by hand too (the
// players' READMEs say so), and "fullscreen = True" was ignored with a warning.
bool read_bool(const std::string& v, bool* out) {
    for (const char* yes : {"on", "true", "yes", "1"})
        if (same_key(v, yes)) return *out = true, true;
    for (const char* no : {"off", "false", "no", "0"})
        if (same_key(v, no)) return *out = false, true;
    return false;
}
bool read_uint(std::string_view v, uint32_t lo, uint32_t hi, uint32_t* out) {
    if (v.starts_with('+')) v.remove_prefix(1);
    if (v.empty()) return false;
    uint32_t n = 0;
    const auto end = v.data() + v.size();
    const auto result = std::from_chars(v.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end || n < lo || n > hi) return false;
    *out = n;
    return true;
}
bool read_int(std::string_view v, int32_t lo, int32_t hi, int32_t* out) {
    if (v.starts_with('+')) v.remove_prefix(1);
    int32_t n = 0;
    const auto result = std::from_chars(v.data(), v.data() + v.size(), n);
    if (v.empty() || result.ec != std::errc{} || result.ptr != v.data() + v.size() || n < lo || n > hi) return false;
    *out = n;
    return true;
}
const char* on(bool b) { return b ? "on" : "off"; }
// colour_aid's values, in Settings::ColourAid's order.
constexpr std::string_view kColourAids[] = {"off", "protanopia", "deuteranopia", "tritanopia"};
// holiday_costume's values, in Settings::HolidayCostume's order.
constexpr std::string_view kHolidayCostumes[] = {"calendar", "halloween", "thanksgiving", "christmas", "new_year"};
// hidden_car's values, in Settings::HiddenCar's order.
constexpr std::string_view kHiddenCars[] = {"none", "limousine", "nuclear_bus", "red_brick"};

// cheats': their names with commas between, as read and written.
std::string cheats_text(uint32_t cheats) {
    std::string out;
    for (size_t k = 0; k < kCheatNames.size(); ++k)
        if (cheats >> k & 1) out.append(out.empty() ? "" : ", ").append(kCheatNames[k]);
    return out;
}
bool read_cheats(const std::string& text, uint32_t* out) {
    uint32_t cheats = 0;
    std::istringstream parts(text);
    for (std::string part; std::getline(parts, part, ',');) {
        part = trim(part);
        if (part.empty() || part == "none") continue;
        const auto at = std::ranges::find(kCheatNames, std::string_view(part));
        if (at == kCheatNames.end()) return false;
        cheats |= 1u << (at - kCheatNames.begin());
    }
    *out = cheats;
    return true;
}

// touch_controls' values, in Settings::Touch's order.
constexpr std::string_view kTouch[] = {"auto", "always", "off"};

// touch_moved's: the parts moved, by name, each with how far in and up.
constexpr std::string_view kTouchPartNames[kTouchParts] = {"face", "left_trigger", "right_trigger", "white", "black", "pad"};
std::string touch_moves_text(const TouchMoves& moves) {
    std::string out;
    for (size_t k = 0; k < kTouchParts; ++k) {
        if (moves[k] == TouchMove{}) continue;
        if (!out.empty()) out += ", ";
        out.append(kTouchPartNames[k]).append(" ").append(std::to_string(moves[k].in)).append(" ").append(std::to_string(moves[k].up));
    }
    return out;
}
bool read_touch_moves(const std::string& text, TouchMoves* out) {
    TouchMoves moves{};
    std::istringstream parts(text);
    for (std::string part; std::getline(parts, part, ',');) {
        std::istringstream words(part);
        std::string name, more;
        int in = 0, up = 0;
        if (!(words >> name)) continue;  // (nothing between two commas)
        const auto at = std::ranges::find(kTouchPartNames, std::string_view(name));
        if (at == std::end(kTouchPartNames) || !(words >> in >> up) || words >> more || in < -2000 || in > 2000 || up < -2000 || up > 2000) return false;
        moves[size_t(at - std::begin(kTouchPartNames))] = {int16_t(in), int16_t(up)};
    }
    *out = moves;
    return true;
}

bool known_section(std::string_view section) {
    return section == "display" || section == "controls" || section == "sound" || section == "console";
}
// "auto" (0:0), or W:H with both 1-10000.
bool read_aspect(const std::string& v, uint32_t* w, uint32_t* h) {
    if (v == "auto") return *w = 0, *h = 0, true;
    const size_t colon = v.find(':');
    uint32_t a = 0, b = 0;
    if (colon == std::string::npos || !read_uint(trim(v.substr(0, colon)), 1, 10000, &a) ||
        !read_uint(trim(v.substr(colon + 1)), 1, 10000, &b))
        return false;
    // 4:3 to 4:1, as the file's comment says: a narrower or wider shape was
    // read without a word, then drawn at 4:3 or 4:1 while the menu showed it.
    if (uint64_t(a) * 3 < uint64_t(b) * 4 || uint64_t(a) > uint64_t(b) * 4) return false;
    // What the menu's "21:9 ultrawide" wrote until it was 21:9 itself.
    if (a == 64 && b == 27) a = 21, b = 9;
    return *w = a, *h = b, true;
}

}  // namespace

const char* control_name(Control c) { return info(c).name; }
const char* control_label(Control c) { return info(c).label; }

static constexpr std::pair<const char*, const char*> kExtraInputs[] = {
    {"paddle1", "Paddle 1"}, {"paddle2", "Paddle 2"}, {"paddle3", "Paddle 3"},
    {"paddle4", "Paddle 4"}, {"touchpad", "Touchpad"}, {"misc", "Share button"},
};
static_assert(std::size(kExtraInputs) == kPadInputCount - kExtraPaddle1);
const char* pad_input_label(Control input) {
    if (input < kControlCount) return control_label(input);
    return input > kControlCount && uint32_t(input) < kPadInputCount ? kExtraInputs[uint32_t(input) - kExtraPaddle1].second : "None";
}
const char* pad_input_name(Control input) {
    if (input < kControlCount) return control_name(input);
    return input > kControlCount && uint32_t(input) < kPadInputCount ? kExtraInputs[uint32_t(input) - kExtraPaddle1].first : "none";
}
bool key_reserved(const std::string& name) {
    // F3 too: every press switches the frame times on or off (and saves the
    // settings), so a control on it did that each time it was pressed.
    return same_key(name, "Escape") || same_key(name, "F1") || same_key(name, "F3") || same_key(name, "F9") ||
           same_key(name, "F11");
}

void default_keys(Settings& s) {
    for (uint32_t c = 0; c < kControlCount; ++c) s.keys[c] = info(Control(c)).keys;
    s.pad = default_pad_map();
}

void default_controls(Settings& s) {
    const Settings d;
    default_keys(s);
    s.rumble = d.rumble;
    s.rumble_strength = d.rumble_strength;
    s.stick_deadzone = d.stick_deadzone;
    s.stick_sensitivity = d.stick_sensitivity;
    s.trigger_deadzone = d.trigger_deadzone;
    s.keyboard_steering = d.keyboard_steering;
    s.tilt_steering = d.tilt_steering;
    s.second_keys = d.second_keys;
    s.face_letters = d.face_letters;
    s.gas_latch = d.gas_latch;
    s.keyboard_player = d.keyboard_player;
    s.touch = d.touch;
    s.touch_size = d.touch_size;
    s.touch_opacity = d.touch_opacity;
    s.touch_left_handed = d.touch_left_handed;
    s.touch_moved = d.touch_moved;
    s.phone_rumble = d.phone_rumble;
    s.touch_feel = d.touch_feel;
}

void default_display(Settings& s) {
    const Settings d;
    // (Not full screen: that's the window's, switched by the window's thread.)
    set_original_display(s, false);  // (what the comparison set aside: the draw distance isn't this page's)
    s.scaling = d.scaling;
    s.smooth = d.smooth;
    s.fsr = d.fsr;
    s.sharpness = d.sharpness;
    s.smaa = d.smaa;
    s.fsr3 = d.fsr3;
    s.fsr3_fg = d.fsr3_fg;
    s.look = d.look;
    s.scanlines = d.scanlines;
    s.mask = d.mask;
    s.brightness = d.brightness;
    s.contrast = d.contrast;
    s.gamma = d.gamma;
    s.saturation = d.saturation;
    s.colour_aid = d.colour_aid;
    s.vsync = d.vsync;
    s.frame_rate = d.frame_rate;
    s.frame_rate_limit = d.frame_rate_limit;
    s.match_refresh = d.match_refresh;
    s.battery_sixty = d.battery_sixty;
    s.menu_size = d.menu_size;
    s.low_latency = d.low_latency;
    s.performance_overlay = d.performance_overlay;
    s.anisotropy = d.anisotropy;
    s.texture_packs = d.texture_packs;
    s.dump_textures = d.dump_textures;
    s.aspect_w = d.aspect_w;
    s.aspect_h = d.aspect_h;
    s.resolution = d.resolution;
    s.ease_resolution = d.ease_resolution;
    s.hud = d.hud;
    s.hud_placement = d.hud_placement;
    s.hud_inset_x = d.hud_inset_x;
    s.hud_inset_y = d.hud_inset_y;
}

void default_game(Settings& s) {
    const Settings d;
    s.draw_distance = d.draw_distance;
    s.holiday_costume = d.holiday_costume;
    s.cheats = d.cheats;
    s.hidden_car = d.hidden_car;
    s.opening_films = d.opening_films;
    s.field_of_view = d.field_of_view;
    s.hide_hud = d.hide_hud;
    s.auto_pause = d.auto_pause;
    s.pause_asleep = d.pause_asleep;
    s.volume = d.volume;
    s.muted = d.muted;
    s.mute_key = d.mute_key, s.mute_button = d.mute_button;
    s.night_mode = d.night_mode;
    s.mute_unfocused = d.mute_unfocused;
    s.mono = d.mono;
    s.balance = d.balance;
    s.sound_latency = d.sound_latency;
    s.channels = d.channels;
    s.sound_device = d.sound_device;
    s.language = d.language;
}

float aspect_ratio(const Settings& s, float screen) {
    return s.aspect_w && s.aspect_h ? float(s.aspect_w) / float(s.aspect_h) : screen;
}

void resolution_scale(const Settings& s, float aspect, uint32_t shown_lines, uint32_t* x, uint32_t* y) {
    const uint32_t down = s.resolution ? std::clamp(s.resolution, 1u, Settings::kMostResolution)
                                       : uint32_t(std::clamp<uint64_t>((uint64_t(shown_lines) + 240) / 480, 1, 4));
    // Across: as many as the picture is wider than 4:3, so its pixels stay
    // about square on screen (the game's 640 columns are stretched to it).
    *y = down;
    if (!std::isfinite(aspect) || aspect <= 0) aspect = 4.0f / 3.0f;
    const float across = std::clamp(float(down) * aspect * 0.75f, 1.0f, 8.0f);
    *x = uint32_t(std::lround(across));
}

// fsr3_mode's word for each (native for off: what antialiasing = fsr3 starts with).
static const char* fsr3_mode_name(Settings::Fsr3 f) {
    switch (f) {
        case Settings::Fsr3::Quality: return "quality";
        case Settings::Fsr3::Balanced: return "balanced";
        case Settings::Fsr3::Performance: return "performance";
        default: return "native";
    }
}

Settings default_settings() {
    Settings s;
    default_keys(s);
    return s;
}

void set_original_display(Settings& s, bool original) {
    if (original == bool(s.enhanced_display)) return;
    if (original) {
        s.enhanced_display = std::make_shared<Settings>(s);
        s.smooth = false;
        s.fsr = false;
        s.smaa = false;
        s.fsr3 = Settings::Fsr3::Off;
        s.fsr3_fg = false;
        s.look = Settings::Look::Plain;
        s.brightness = s.contrast = s.gamma = s.saturation = 100;  // (not colour_aid: a player who needs it needs it here too)
        s.frame_rate = Settings::FrameRate::Original;
        s.anisotropy = 1;
        s.texture_packs = false;
        s.aspect_w = 4;
        s.aspect_h = 3;
        s.resolution = 1;
        s.draw_distance = 1;
        s.field_of_view = 100;
        s.hide_hud = false;
        s.hud_placement = Settings::HudPlacement::Original;
        return;
    }
    const auto enhanced = std::move(s.enhanced_display);
    s.smooth = enhanced->smooth;
    s.fsr = enhanced->fsr;
    s.smaa = enhanced->smaa;
    s.fsr3 = enhanced->fsr3;
    s.fsr3_fg = enhanced->fsr3_fg;
    s.look = enhanced->look;
    s.brightness = enhanced->brightness;
    s.contrast = enhanced->contrast;
    s.gamma = enhanced->gamma;
    s.saturation = enhanced->saturation;
    s.frame_rate = enhanced->frame_rate;
    s.anisotropy = enhanced->anisotropy;
    s.texture_packs = enhanced->texture_packs;
    s.aspect_w = enhanced->aspect_w;
    s.aspect_h = enhanced->aspect_h;
    s.resolution = enhanced->resolution;
    s.draw_distance = enhanced->draw_distance;
    s.field_of_view = enhanced->field_of_view;
    s.hide_hud = enhanced->hide_hud;
    s.hud_placement = enhanced->hud_placement;
}

std::string settings_text(const Settings& s) {
    if (s.enhanced_display) {
        Settings saved = s;
        set_original_display(saved, false);
        return settings_text(saved);
    }
    std::ostringstream o;
    // The lines kept from the file read (Settings::unknown) at their section's end.
    const auto kept = [&](std::string_view section) {
        for (const auto& [where, line] : s.unknown)
            if (where == section) o << line << "\n";
    };
    o << "# The Simpsons: Road Rage QilinRecomp: settings. The settings menu (F1 or Esc in the\n"
         "# game, or Back and Start together on a controller) changes them and writes\n"
         "# them here; this file can be edited by hand too.\n\n";
    o << "[display]\n"
         "# Borderless, at the desktop's mode (F11 or Alt+Enter switch it).\n"
         "fullscreen = " << on(s.fullscreen) << "\n"
         "# integer: whole multiples of the picture (the sharpest); fit: the largest\n"
         "# that keeps its shape; stretch: the whole window.\n"
         "scaling = " << (s.scaling == Settings::Scaling::Integer ? "integer" : s.scaling == Settings::Scaling::Stretch ? "stretch" : "fit") << "\n"
         "# on: bilinear; off: sharp pixels (each of the game's pixels a solid block).\n"
         "smooth = " << on(s.smooth) << "\n"
         "# AMD FidelityFX Super Resolution 1 where the picture is shown larger than\n"
         "# the render resolution (not at whole multiples), and its sharpening, 0-100.\n"
         "fsr = " << on(s.fsr) << "\n"
         "sharpness = " << s.sharpness << "\n"
         "# Anti-aliasing: off, smaa (SMAA 1x: jagged edges smoothed, at the\n"
         "# render resolution, before any upscaling), or fsr3 (AMD FidelityFX Super\n"
         "# Resolution 3: the 3D scene smoothed over frames, and drawn smaller and\n"
         "# upscaled by fsr3_mode).\n"
         "antialiasing = " << (s.fsr3 != Settings::Fsr3::Off ? "fsr3" : s.smaa ? "smaa" : "off") << "\n"
         "# FSR 3: native (at the render resolution), or quality, balanced or\n"
         "# performance (drawn 1.5, 1.7 or 2 times smaller).\n"
         "fsr3_mode = " << fsr3_mode_name(s.fsr3) << "\n"
         "# With FSR 3, its frame generation: a frame made halfway between each two\n"
         "# of the game's and shown between them (best with vsync).\n"
         "fsr3_frame_generation = " << on(s.fsr3_fg) << "\n"
         "# plain, or crt: a television's raster lines and phosphor stripes.\n"
         "look = " << (s.look == Settings::Look::Crt ? "crt" : "plain") << "\n"
         "# CRT: how dark the gaps between lines are, and the stripes' strength, 0-100.\n"
         "scanlines = " << s.scanlines << "\n"
         "mask = " << s.mask << "\n"
         "# The picture's colours, in percent of the game's own: brightness and\n"
         "# contrast 50-150, gamma 50-200 (above 100 the dark parts are lighter),\n"
         "# saturation 0 (black and white) to 200.\n"
         "brightness = " << s.brightness << "\n"
         "contrast = " << s.contrast << "\n"
         "gamma = " << s.gamma << "\n"
         "saturation = " << s.saturation << "\n"
         "# Colours that a kind of colour blindness confuses, moved apart: off,\n"
         "# protanopia, deuteranopia or tritanopia.\n"
         "colour_aid = " << kColourAids[size_t(s.colour_aid)] << "\n"
         "# on: at the display's refresh, no tearing; off: the lowest latency.\n"
         "vsync = " << on(s.vsync) << "\n"
         "# Frames per second: original (the console's own), 60, display (the\n"
         "# screen's refresh rate), unlimited (capped at the refresh rate with vsync),\n"
         "# or limit: frame_rate_limit's number, 30-500.\n"
         "frame_rate = " << (s.frame_rate == Settings::FrameRate::Original ? "original"
                             : s.frame_rate == Settings::FrameRate::Sixty  ? "60"
                             : s.frame_rate == Settings::FrameRate::Display ? "display"
                             : s.frame_rate == Settings::FrameRate::Limit   ? "limit"
                                                                            : "unlimited") << "\n"
         "frame_rate_limit = " << s.frame_rate_limit << "\n"
         "# on: full screen at a multiple of 60 Hz where the desktop's rate isn't one\n"
         "# (a 144 Hz screen at 120), for the frame rates original and 60 with vsync.\n"
         "match_refresh = " << on(s.match_refresh) << "\n"
         "# A computer on its battery: on: 60 frames a second at most meanwhile, for a\n"
         "# charge that lasts longer.\n"
         "battery_sixty = " << on(s.battery_sixty) << "\n"
         "# on: with vsync, at most one frame waiting for the screen (the least lag).\n"
         "low_latency = " << on(s.low_latency) << "\n"
         "# on: the frame rate counter, top left (F3 switches it).\n"
         "performance_overlay = " << on(s.performance_overlay) << "\n"
         "# The settings menu's size, 75-200 percent (as far as the window has room).\n"
         "menu_size = " << s.menu_size << "\n"
         "# The settings menu's own language: system, english, german, french, spanish or italian.\n"
         "menu_language = " << (s.menu_language >= 1 && s.menu_language <= std::size(kMenuLanguages) ? kMenuLanguages[s.menu_language - 1] : "system") << "\n"
         "# Texture filtering: 1 (the console's), 2, 4, 8 or 16.\n"
         "anisotropy = " << s.anisotropy << "\n"
         "# texture_packs: PNG files named <width>x<height>_<hash>.png in\n"
         "# textures/load in the data folder (or in folders in it) are drawn in\n"
         "# their textures' place, at any size. dump_textures: every texture drawn\n"
         "# is saved there, so named, to textures/dump, once.\n"
         "texture_packs = " << on(s.texture_packs) << "\n"
         "dump_textures = " << on(s.dump_textures) << "\n"
         "# The picture's shape, width:height: auto (the screen's own), 4:3 (the\n"
         "# original), 16:10, 16:9, 21:9, 32:9, or any other from 4:3 to 4:1.\n"
         "# Wider than 4:3, the game's cameras see more at the sides.\n"
         "aspect = ";
    if (s.aspect_w && s.aspect_h) o << s.aspect_w << ":" << s.aspect_h;
    else o << "auto";
    o << "\n"
         "# The render resolution: auto (the window's size), or 1 (640x480, the\n"
         "# original) to 6 (2880 lines), its width following the picture's shape.\n"
         "resolution = ";
    if (s.resolution) o << s.resolution;
    else o << "auto";
    o << "\n"
         "# With auto: a step lower where the graphics card can't keep up with 60\n"
         "# frames a second (on or off).\n"
         "ease_resolution = " << (s.ease_resolution ? "on" : "off") << "\n"
         "# The HUD on pictures wider than 4:3, at its own shape: edges (each part at\n"
         "# the screen's edge it's nearest), middle (the 4:3 area, as on a 4:3 TV), or\n"
         "# stretched (as the game draws it).\n"
         "hud = " << (s.hud == Settings::Hud::Middle ? "middle" : s.hud == Settings::Hud::Stretched ? "stretched" : "edges") << "\n"
         "# The HUD's corners: original (where the game puts them) or custom (moved,\n"
         "# their size kept, to the insets below: 0-25 percent of the picture from\n"
         "# its edges, 0 against them).\n"
         "hud_placement = " << (s.hud_placement == Settings::HudPlacement::Custom ? "custom" : "original") << "\n"
         "hud_inset_x = " << s.hud_inset_x << "\n"
         "hud_inset_y = " << s.hud_inset_y << "\n"
         "# Simpsons world draw distance multiplier, 1-16 (1 is original).\n"
         "draw_distance = " << s.draw_distance << "\n"
         "# Road Rage: how wide the race's cameras see, 80-140 percent of the game's own.\n"
         "field_of_view = " << s.field_of_view << "\n"
         "# Road Rage: a race without its HUD, for screenshots and videos: on or off.\n"
         "hide_hud = " << (s.hide_hud ? "on" : "off") << "\n";
    o << "# The graphics card that draws, by its name as the settings menu lists it; empty:\n"
         "# the best one. From the next start.\n"
         "graphics_card = " << write_string(s.graphics_card) << "\n";
    kept("display");
    o << "\n[controls]\n"
         "# The controllers' rumble: on or off.\n"
         "rumble = " << on(s.rumble) << "\n"
         "# The rumble's strength: 0-100 percent of what the game asks for.\n"
         "rumble_strength = " << s.rumble_strength << "\n"
         "# How much of each stick's travel from the centre reads as the centre,\n"
         "# 0-50 percent (the rest stretched over the whole range); 0: the game's own only.\n"
         "stick_deadzone = " << s.stick_deadzone << "\n"
         "# How fast the sticks answer: 100 as they are, up to 200 sooner, down to 50\n"
         "# later (finer steering). Pushed fully they always read fully.\n"
         "stick_sensitivity = " << s.stick_sensitivity << "\n"
         "# How much of a trigger's travel reads as not pressed, 0-50 percent (the rest\n"
         "# stretched over the whole range): for one that no longer rests at nothing.\n"
         "trigger_deadzone = " << s.trigger_deadzone << "\n"
         "# Steering with keys: how many milliseconds the left stick's keys take to\n"
         "# push it all the way, 0 (at once) to 500.\n"
         "keyboard_steering = " << s.keyboard_steering << "\n"
         "# A controller with Nintendo's letters: its A, B, X and Y are the game's by what is\n"
         "# printed on them (on), or by where they are on the Xbox controller (off).\n"
         "face_letters = " << on(s.face_letters) << "\n"
         "# Two players at one keyboard: the arrows, right Ctrl, right Shift, full stop,\n"
         "# slash and the number pad are controller 2. on or off.\n"
         "second_keys = " << (s.second_keys ? "on" : "off") << "\n"
         "# Road Rage: steering by leaning the controller (one with motion sensors, or\n"
         "# the phone): how many degrees steer all the way, 15 to 60; 0: off.\n"
         "tilt_steering = " << s.tilt_steering << "\n"
         "# Road Rage: a gas pedal that one press holds and the next lets go: off, a or\n"
         "# right_trigger (whichever is the gas in the game's own control setup).\n"
         "gas_latch = " << (s.gas_latch == Settings::GasLatch::A ? "a" : s.gas_latch == Settings::GasLatch::RightTrigger ? "right_trigger" : "off") << "\n"
         "# The player the keyboard is: 1 (with controller 1), or 2, 3 or 4 for as long\n"
         "# as controller 1 is connected.\n"
         "keyboard_player = " << s.keyboard_player << "\n"
         "# on: the game pauses, with the settings menu up, when another window takes\n"
         "# the focus or controller 1 is unplugged.\n"
         "auto_pause = " << on(s.auto_pause) << "\n"
         "# on: the same once the computer is awake again after it slept.\n"
         "pause_asleep = " << on(s.pause_asleep) << "\n"
         "# The controller drawn on the screen, for fingers: auto (on a phone or tablet,\n"
         "# once it is touched with no controller connected), always, or off. Its size,\n"
         "# 50-150 percent, how solid it is, 10-100, and on: its sides swapped.\n"
         "touch_controls = " << kTouch[size_t(s.touch)] << "\n"
         "touch_size = " << s.touch_size << "\n"
         "touch_opacity = " << s.touch_opacity << "\n"
         "touch_left_handed = " << on(s.touch_left_handed) << "\n"
         "# Its buttons put elsewhere (the menu's \"Move the buttons\"): face, left_trigger,\n"
         "# right_trigger, white, black or pad, each with how far in and up; empty: none.\n"
         "touch_moved = " << touch_moves_text(s.touch_moved) << "\n"
         "# Android, on or off: the phone's own motor plays the rumble while no controller\n"
         "# is connected; and it ticks under each button pressed on the screen.\n"
         "phone_rumble = " << on(s.phone_rumble) << "\n"
         "touch_feel = " << on(s.touch_feel) << "\n"
         "# The keyboard's keys for each of the Xbox controller's controls (SDL's\n"
         "# names, several separated by commas; empty for none). A key on two\n"
         "# controls presses both.\n";
    for (uint32_t c = 0; c < kControlCount; ++c) {
        o << control_name(Control(c)) << " = ";
        for (size_t k = 0; k < s.keys[c].size(); ++k) o << (k ? ", " : "") << write_string(s.keys[c][k]);
        o << "\n";
    }
    o << "# The controllers' button (or stick direction, or trigger) for each control:\n"
         "# one of the names above (the controller's own, in the Xbox layout), or none, or a\n"
         "# button only some controllers have: paddle1 to paddle4, touchpad, misc (share).\n";
    for (uint32_t c = 0; c < kControlCount; ++c)
        o << "pad_" << control_name(Control(c)) << " = " << pad_input_name(s.pad[c]) << "\n";
    kept("controls");
    o << "\n[sound]\n"
         "# 0-100.\n"
         "volume = " << s.volume << "\n"
         "# on: no sound at all; the volume stays as it is.\n"
         "muted = " << on(s.muted) << "\n"
         "# What turns that on and off in play: a key, by its name (\"M\"), and a button only\n"
         "# some controllers have: misc1 (share), touchpad, paddle1 to paddle4, or leftstick or\n"
         "# rightstick (the sticks pressed in). Empty: none.\n"
         "mute_key = " << write_string(s.mute_key) << "\n"
         "mute_button = " << s.mute_button << "\n"
         "# on: quiet sounds louder and loud ones quieter, for the evening.\n"
         "night_mode = " << on(s.night_mode) << "\n"
         "# Silent while another window has the focus: on or off.\n"
         "mute_unfocused = " << on(s.mute_unfocused) << "\n"
         "# on: both sides play the same (for one ear, or a single speaker).\n"
         "mono = " << on(s.mono) << "\n"
         "# -100 (the left side alone) to 100 (the right side alone).\n"
         "balance = " << s.balance << "\n"
         "# How much sound is kept queued ahead of the device, 20-200 milliseconds:\n"
         "# less is closer to the picture, too little for the computer makes gaps.\n"
         "latency = " << s.sound_latency << "\n"
         "# 0: the device's own (5.1 where it has six speakers), 2: stereo, 6: 5.1.\n"
         "channels = " << s.channels << "\n"
         "# The playback device, by its name as the settings menu lists it; empty: the\n"
         "# system's default, followed when that changes.\n"
         "device = " << write_string(s.sound_device) << "\n";
    kept("sound");
    o << "\n[console]\n"
         "# The game's language: 1 English, 3 German, 4 French, 5 Spanish, 6 Italian (on this\n"
         "# disc only the loading screen's caption; menus and voices stay English). From the next start.\n"
         "language = " << s.language << "\n"
         "# Road Rage's holiday costume on the character select: calendar (each on its\n"
         "# own day, as on the console), or on any day halloween (Bart), thanksgiving\n"
         "# (Marge), christmas (Apu) or new_year (Krusty).\n"
         "holiday_costume = " << kHolidayCostumes[size_t(s.holiday_costume)] << "\n"
         "# Road Rage's own cheats, on without their button codes, commas between: night,\n"
         "# more_cameras, from_above, side_by_side (two players), no_map, slow_motion,\n"
         "# flat_people, special_moves, collision_boxes, time_trial. Empty: none.\n"
         "cheats = " << cheats_text(s.cheats) << "\n"
         "# Road Rage: the hidden car player 1 drives, whoever is picked: none, limousine,\n"
         "# nuclear_bus or red_brick.\n"
         "hidden_car = " << kHiddenCars[size_t(s.hidden_car)] << "\n"
         "# Road Rage: on: the films before the title screen; off: straight to it.\n"
         "opening_films = " << on(s.opening_films) << "\n";
    kept("console");
    // Sections this version doesn't have, in the order the file had them.
    std::vector<std::string_view> others;
    for (const auto& [where, line] : s.unknown)
        if (!known_section(where) && std::ranges::find(others, std::string_view(where)) == others.end()) others.push_back(where);
    for (const std::string_view section : others) {
        o << "\n[" << section << "]\n";
        kept(section);
    }
    return o.str();
}

std::vector<std::string> shared_keys(const Settings& s) {
    std::vector<std::string> notes;
    for (uint32_t c = 0; c < kControlCount; ++c) {
        for (const std::string& key : s.keys[c]) {
            // Said once, at the key's first control: the others it's also on.
            bool earlier = false;
            for (uint32_t e = 0; e < c && !earlier; ++e)
                earlier = std::ranges::any_of(s.keys[e], [&](const std::string& k) { return same_key(k, key); });
            if (earlier) continue;
            std::vector<const char*> controls = {control_label(Control(c))};
            for (uint32_t other = c + 1; other < kControlCount; ++other)
                if (std::ranges::any_of(s.keys[other], [&](const std::string& k) { return same_key(k, key); }))
                    controls.push_back(control_label(Control(other)));
            if (controls.size() < 2) continue;
            std::string note = key + " presses " + (controls.size() == 2 ? "both " : "all of ") + controls[0];
            for (size_t k = 1; k < controls.size(); ++k) note += std::string(k + 1 == controls.size() ? " and " : ", ") + controls[k];
            notes.push_back(std::move(note));
        }
    }
    return notes;
}

Settings parse_settings(const std::string& text, std::vector<std::string>& warnings) {
    Settings s = default_settings();
    std::istringstream in(normalized_text(text));  // UTF-16, a byte-order mark, CR line ends
    std::string line, section;
    bool fsr3_on = false;  // antialiasing = fsr3, in fsr3_mode
    Settings::Fsr3 fsr3_mode = Settings::Fsr3::Native;
    for (int n = 1; std::getline(in, line); ++n) {
        line = trim(line.substr(0, separator(line, '#')));
        // Empty, or a whole-line comment in the other INI convention (';'),
        // which a hand edit may use: neither is a setting.
        if (line.empty() || line.front() == ';') continue;
        if (line.front() == '[') {
            // ("[display] ; the picture" was "not a setting", and what
            // followed was read in the section before.)
            const size_t end = line.find(']');
            const std::string rest = end == std::string::npos ? std::string("?") : trim(line.substr(end + 1));
            if (rest.empty() || rest.front() == ';') {
                section = lower(trim(line.substr(1, end - 1)));
                continue;
            }
        }
        const size_t eq = line.find('=');
        auto warn = [&](const std::string& why) { warnings.push_back("line " + std::to_string(n) + ": " + why + " (ignored)"); };
        if (eq == std::string::npos) {
            warn("not a setting");
            s.dropped_lines = true;
            continue;
        }
        // Names and words are read whatever their case ("Scaling = Fit", as a
        // hand edit may have it); the keyboard keys and the sound device keep theirs.
        const std::string key = lower(trim(line.substr(0, eq))), written = trim(line.substr(eq + 1));
        const bool text_value = (section == "sound" && (key == "device" || key == "mute_key")) || (section == "display" && key == "graphics_card") ||
                                (section == "controls" && std::ranges::any_of(std::views::iota(0u, uint32_t(kControlCount)), [&](uint32_t c) {
                                     return key == control_name(Control(c));
                                 }));
        const std::string v = text_value ? written : without_semicolon_comment(written), lv = lower(v);
        bool ok = true, known = true;
        // What a refused value should have been, for the warning ("0-100", "on or off").
        std::string expect;
        const auto flag = [&](bool* out) {
            expect = "on or off";
            return read_bool(v, out);
        };
        const auto number = [&](uint32_t lo, uint32_t hi, uint32_t* out) {
            expect = std::to_string(lo) + "-" + std::to_string(hi);
            return read_uint(v, lo, hi, out);
        };
        if (section == "display") {
            if (key == "fullscreen") ok = flag(&s.fullscreen);
            else if (key == "scaling") {
                expect = "integer, fit or stretch";
                if (lv == "integer") s.scaling = Settings::Scaling::Integer;
                else if (lv == "fit") s.scaling = Settings::Scaling::Fit;
                else if (lv == "stretch") s.scaling = Settings::Scaling::Stretch;
                else ok = false;
            } else if (key == "smooth") ok = flag(&s.smooth);
            else if (key == "fsr") ok = flag(&s.fsr);
            else if (key == "sharpness") ok = number(0, 100, &s.sharpness);
            else if (key == "antialiasing") {
                expect = "off, smaa or fsr3";
                ok = lv == "smaa" || lv == "off" || lv == "fsr3";
                if (ok) s.smaa = lv == "smaa", fsr3_on = lv == "fsr3";
            } else if (key == "fsr3_frame_generation") {
                ok = flag(&s.fsr3_fg);
            } else if (key == "fsr3_mode") {
                expect = "native, quality, balanced or performance";
                ok = true;
                if (lv == "native") fsr3_mode = Settings::Fsr3::Native;
                else if (lv == "quality") fsr3_mode = Settings::Fsr3::Quality;
                else if (lv == "balanced") fsr3_mode = Settings::Fsr3::Balanced;
                else if (lv == "performance") fsr3_mode = Settings::Fsr3::Performance;
                else ok = false;
            }
            else if (key == "look") {
                expect = "plain or crt";
                if (lv == "plain") s.look = Settings::Look::Plain;
                else if (lv == "crt") s.look = Settings::Look::Crt;
                else ok = false;
            } else if (key == "scanlines") ok = number(0, 100, &s.scanlines);
            else if (key == "mask") ok = number(0, 100, &s.mask);
            else if (key == "brightness") ok = number(50, 150, &s.brightness);
            else if (key == "contrast") ok = number(50, 150, &s.contrast);
            else if (key == "gamma") ok = number(50, 200, &s.gamma);
            else if (key == "saturation") ok = number(0, 200, &s.saturation);
            else if (key == "colour_aid") {
                const auto at = std::ranges::find(kColourAids, std::string_view(lv));
                ok = at != std::end(kColourAids);
                if (ok) s.colour_aid = Settings::ColourAid(at - std::begin(kColourAids));
                expect = "off, protanopia, deuteranopia or tritanopia";
            }
            else if (key == "vsync") ok = flag(&s.vsync);
            else if (key == "frame_rate") {
                expect = "original, 60, display, unlimited or limit";
                if (lv == "original") s.frame_rate = Settings::FrameRate::Original;
                else if (lv == "60") s.frame_rate = Settings::FrameRate::Sixty;
                else if (lv == "display") s.frame_rate = Settings::FrameRate::Display;
                else if (lv == "unlimited") s.frame_rate = Settings::FrameRate::Unlimited;
                else if (lv == "limit") s.frame_rate = Settings::FrameRate::Limit;
                else ok = false;
            } else if (key == "frame_rate_limit") ok = number(Settings::kLeastFrameRate, Settings::kMostFrameRate, &s.frame_rate_limit);
            else if (key == "match_refresh") ok = flag(&s.match_refresh);
            else if (key == "battery_sixty") ok = flag(&s.battery_sixty);
            else if (key == "menu_size") ok = number(75, 200, &s.menu_size);
            else if (key == "menu_language") {
                const auto at = std::ranges::find(kMenuLanguages, std::string_view(lv), [](const char* name) { return std::string_view(name); });
                ok = lv == "system" || at != std::end(kMenuLanguages);
                if (ok) s.menu_language = lv == "system" ? 0 : uint32_t(at - std::begin(kMenuLanguages)) + 1;
            }
            else if (key == "low_latency") ok = flag(&s.low_latency);
            else if (key == "performance_overlay") ok = flag(&s.performance_overlay);
            else if (key == "graphics_card") {
                ok = read_string(v, s.graphics_card);
                expect = "a graphics card's name, any quotes closed";
            }
            else if (key == "anisotropy") {
                uint32_t asked = 0;
                ok = read_uint(v, 1, 16, &asked) && std::has_single_bit(asked);
                if (ok) s.anisotropy = asked;
                expect = "1, 2, 4, 8 or 16";
            }
            else if (key == "texture_packs") ok = flag(&s.texture_packs);
            else if (key == "dump_textures") ok = flag(&s.dump_textures);
            else if (key == "aspect") {
                expect = "auto or width:height from 4:3 to 4:1";
                ok = read_aspect(lv, &s.aspect_w, &s.aspect_h);
            }
            else if (key == "hud") {
                expect = "edges, middle or stretched";
                if (lv == "edges") s.hud = Settings::Hud::Edges;
                else if (lv == "middle") s.hud = Settings::Hud::Middle;
                else if (lv == "stretched") s.hud = Settings::Hud::Stretched;
                else ok = false;
            } else if (key == "hud_placement") {
                expect = "original or custom";
                if (lv == "original") s.hud_placement = Settings::HudPlacement::Original;
                else if (lv == "custom") s.hud_placement = Settings::HudPlacement::Custom;
                else ok = false;
            } else if (key == "hud_inset_x") ok = number(0, 25, &s.hud_inset_x);
            else if (key == "hud_inset_y") ok = number(0, 25, &s.hud_inset_y);
            else if (key == "draw_distance") ok = number(1, Settings::kMaxDrawDistance, &s.draw_distance);
            else if (key == "hide_hud") ok = flag(&s.hide_hud);
            else if (key == "field_of_view") ok = number(80, 140, &s.field_of_view);
            else if (key == "resolution") {
                ok = lv == "auto" ? (s.resolution = 0, true) : number(1, Settings::kMostResolution, &s.resolution);
                expect = "auto or 1-6";
            } else if (key == "ease_resolution") {
                ok = flag(&s.ease_resolution);
            } else ok = known = false;
        } else if (section == "controls") {
            if (key == "rumble") {
                ok = flag(&s.rumble);
            } else if (key == "rumble_strength") {
                ok = number(0, 100, &s.rumble_strength);
            } else if (key == "stick_deadzone") {
                ok = number(0, 50, &s.stick_deadzone);
            } else if (key == "stick_sensitivity") {
                ok = number(50, 200, &s.stick_sensitivity);
            } else if (key == "gas_latch") {
                ok = lv == "off" || lv == "a" || lv == "right_trigger";
                if (ok) s.gas_latch = lv == "a" ? Settings::GasLatch::A : lv == "off" ? Settings::GasLatch::Off : Settings::GasLatch::RightTrigger;
                expect = "off, a or right_trigger";
            } else if (key == "face_letters") {
                ok = flag(&s.face_letters);
            } else if (key == "second_keys") {
                ok = flag(&s.second_keys);
            } else if (key == "tilt_steering") {
                ok = number(0, 60, &s.tilt_steering);
            } else if (key == "keyboard_steering") {
                ok = number(0, 500, &s.keyboard_steering);
            } else if (key == "trigger_deadzone") {
                ok = number(0, 50, &s.trigger_deadzone);
            } else if (key == "keyboard_player") {
                ok = number(1, 4, &s.keyboard_player);
            } else if (key == "auto_pause") {
                ok = flag(&s.auto_pause);
            } else if (key == "pause_asleep") {
                ok = flag(&s.pause_asleep);
            } else if (key == "touch_controls") {
                const auto at = std::ranges::find(kTouch, std::string_view(lv));
                ok = at != std::end(kTouch);
                if (ok) s.touch = Settings::Touch(at - std::begin(kTouch));
                expect = "auto, always or off";
            } else if (key == "touch_size") {
                ok = number(50, 150, &s.touch_size);
            } else if (key == "touch_opacity") {
                ok = number(10, 100, &s.touch_opacity);
            } else if (key == "touch_left_handed") {
                ok = flag(&s.touch_left_handed);
            } else if (key == "touch_moved") {
                ok = read_touch_moves(lv, &s.touch_moved);
                expect = "the parts moved (face, left_trigger, right_trigger, white, black, pad), each with two numbers";
            } else if (key == "phone_rumble") {
                ok = flag(&s.phone_rumble);
            } else if (key == "touch_feel") {
                ok = flag(&s.touch_feel);
            } else if (key.starts_with("pad_")) {
                const auto control_named = [](std::string_view name) {
                    uint32_t c = 0;
                    while (c < kControlCount && name != control_name(Control(c))) ++c;
                    return c;
                };
                const uint32_t c = control_named(std::string_view(key).substr(4));
                uint32_t from = 0;  // (kControlCount's own name is none)
                while (from < kPadInputCount && lv != pad_input_name(Control(from))) ++from;
                known = c < kControlCount;
                expect = "a control's name (as in the key lines), paddle1-4, touchpad, misc or none";
                ok = known && from < kPadInputCount;
                if (ok) s.pad[c] = Control(from);
            } else {
                uint32_t c = 0;
                while (c < kControlCount && key != control_name(Control(c))) ++c;
                if (c == kControlCount) {
                    ok = known = false;
                } else {
                    expect = "key names separated by commas, any quotes closed";
                    std::vector<std::string> keys;
                    for (size_t start = 0; start < v.size();) {
                        const size_t size = separator(std::string_view(v).substr(start), ',');
                        std::string k;
                        if (!read_string(trim(v.substr(start, size)), k)) {
                            ok = false;
                            break;
                        }
                        // (Left out without a word, the key did nothing and the
                        // next save took it from the file.)
                        if (key_reserved(k)) {
                            warn("\"" + k + "\" is kept for the program (Escape, F1, F3, F9, F11), so it can't be " + control_label(Control(c)));
                            s.dropped_lines = true;
                        } else if (!k.empty() &&
                            std::ranges::none_of(keys, [&](const std::string& existing) { return same_key(k, existing); }))
                            keys.push_back(std::move(k));
                        if (size == std::string::npos) break;
                        start += size + 1;
                    }
                    if (ok) s.keys[c] = std::move(keys);
                }
            }
        } else if (section == "sound") {
            if (key == "volume") ok = number(0, 100, &s.volume);
            else if (key == "mute_unfocused") ok = flag(&s.mute_unfocused);
            else if (key == "mono") ok = flag(&s.mono);
            else if (key == "muted") ok = flag(&s.muted);
            else if (key == "mute_key") ok = read_string(v, s.mute_key), expect = "a key's name, any quotes closed";
            else if (key == "mute_button") s.mute_button = lv, ok = true;
            else if (key == "night_mode") ok = flag(&s.night_mode);
            else if (key == "balance") ok = read_int(v, -100, 100, &s.balance), expect = "-100 to 100";
            else if (key == "latency") ok = number(20, 200, &s.sound_latency);
            else if (key == "channels") {
                uint32_t asked = 0;
                ok = read_uint(v, 0, 6, &asked) && (asked == 0 || asked == 2 || asked == 6);
                if (ok) s.channels = asked;
                expect = "0, 2 or 6";
            } else if (key == "device") {
                ok = read_string(v, s.sound_device);
                expect = "a device's name, any quotes closed";
            }
            else ok = known = false;
        } else if (section == "console") {
            if (key == "language") {
                uint32_t asked = 0;
                ok = read_uint(v, 1, 6, &asked) && asked != 2;  // 2 Japanese: not on this disc
                if (ok) s.language = asked;
                expect = "1, 3, 4, 5 or 6";
            } else if (key == "holiday_costume") {
                const auto at = std::ranges::find(kHolidayCostumes, std::string_view(lv));
                ok = at != std::end(kHolidayCostumes);
                if (ok) s.holiday_costume = Settings::HolidayCostume(at - std::begin(kHolidayCostumes));
                expect = "calendar, halloween, thanksgiving, christmas or new_year";
            } else if (key == "cheats") {
                ok = read_cheats(lv, &s.cheats);
                expect = "names from the comment above it, commas between,";
            } else if (key == "hidden_car") {
                const auto at = std::ranges::find(kHiddenCars, std::string_view(lv));
                ok = at != std::end(kHiddenCars);
                if (ok) s.hidden_car = Settings::HiddenCar(at - std::begin(kHiddenCars));
                expect = "none, limousine, nuclear_bus or red_brick";
            } else if (key == "opening_films") ok = flag(&s.opening_films);
            else ok = known = false;
        } else {
            ok = known = false;
        }
        if (ok) continue;
        // A name this version doesn't know, in a section: kept to be written
        // back as it is (a newer version's setting lost nothing by a save
        // here). A value that can't be read is a known setting's: written
        // back with the setting's value in effect.
        if (!known && !section.empty()) s.unknown.emplace_back(section, line);
        else s.dropped_lines = true;
        // Said so a hand edit can be put right: a name no section has, or a
        // section no file has, or the values the setting takes.
        if (!known && section.empty()) warn("\"" + line + "\" is before any [section]");
        else if (!known && !known_section(section))
            warn("[" + section + "] isn't a section of this file, so \"" + line + "\" isn't read");
        else if (!known) warn("\"" + key + "\" isn't a setting in [" + section + "]");
        else warn("can't read \"" + line + "\"" + (expect.empty() ? std::string() : ": " + expect + " expected"));
    }
    s.fsr3 = fsr3_on ? fsr3_mode : Settings::Fsr3::Off;
    return s;
}

std::filesystem::path default_data_folder() {
    // Windows: the variable as UTF-16, so a user name outside the code page works.
    auto env = [](const char* n) -> std::filesystem::path {
#if defined(_WIN32)
        const std::wstring key(n, n + std::strlen(n));
        const wchar_t* v = _wgetenv(key.c_str());
#else
        const char* v = std::getenv(n);
#endif
        return v && *v ? std::filesystem::path(v) : std::filesystem::path();
    };
    if (const auto managed = env("QILIN_SAVE_DIR"); !managed.empty()) return managed;
#if defined(_WIN32)
    std::filesystem::path base = env("LOCALAPPDATA");
#elif defined(QILIN_IOS)
    // iPadOS and iOS: in the app's Documents (its HOME is its container),
    // which the Files app shows (On My iPad, the game), so players can see
    // and copy their saves, and backups take them.
    std::filesystem::path base = env("HOME");
    if (!base.empty()) base /= "Documents";
#elif defined(__APPLE__)
    std::filesystem::path base = env("HOME");
    if (!base.empty()) base /= "Library/Application Support";
#else
    std::filesystem::path base = env("XDG_DATA_HOME");
    if (base.empty() && !env("HOME").empty()) base = env("HOME") / ".local/share";
#endif
    if (base.empty()) base = ".";
    return base / "qilin" / "roadrage";
}

std::filesystem::path settings_file(const std::filesystem::path& folder) { return folder / "roadrage.ini"; }
uint32_t menu_language_in(const std::filesystem::path& folder) {
    std::string text;
    std::vector<std::string> warnings;
    return read_file(settings_file(folder), text) ? parse_settings(text, warnings).menu_language : 0;
}

namespace {
// The text of each settings file as last read or written here: what is
// found there instead at a save was written by someone else.
std::map<std::filesystem::path, std::string>& last_seen() {
    static std::map<std::filesystem::path, std::string> texts;
    return texts;
}
std::mutex g_seen_mutex;  // (the menu saves on the game's thread, a test may load on another)
void seen(const std::filesystem::path& path, const std::string& text) {
    const std::lock_guard lock(g_seen_mutex);
    last_seen()[path] = text;
}

// Zeros in it, or nothing but blanks: no hand edit makes the one and hardly
// any the other; a power cut before the bytes reached the disk makes both.
bool damaged_text(const std::string& text) {
    const std::string plain = normalized_text(text);
    return plain.find('\0') != std::string::npos || trim(plain).empty();
}

// A file's name for the log: its folder (the account's name in it) is said
// once at the start, and a log posted with a report shouldn't carry it twice.
std::string named(const std::filesystem::path& path) { return qilin::utf8_path(path.filename()); }
}  // namespace

bool frontend_settings(const std::string& text) {
    const std::string plain = normalized_text(text);
    return !damaged_text(text) && plain.find('#') == std::string::npos && plain.find("[controls]") == std::string::npos;
}

std::string joined_settings(const std::string& text, const std::string& over) {
    if (damaged_text(text)) return {};
    std::vector<std::string> warnings;
    return settings_text(parse_settings(normalized_text(text) + "\n" + normalized_text(over), warnings));  // (the later of two lines holds)
}

Settings load_settings(const std::filesystem::path& folder) {
    const std::filesystem::path path = settings_file(folder);
    std::string text;
    // (Waiting for a program that holds the file: one look, and a sync client busy with it at the start cost the
    // player every setting for the whole run, and the saving of any change.)
    if (!read_file_waiting(path, text)) {
        Settings defaults = default_settings();
        std::error_code ec;
        // Check the entry itself, including dangling links.
        const auto status = std::filesystem::symlink_status(path, ec);
        if (status.type() == std::filesystem::file_type::not_found) {
            std::filesystem::create_directories(folder, ec);
            if (text = settings_text(defaults); !ec && atomic_create(path, text)) {
                seen(path, text);
                defaults.first_start = true;
                return defaults;
            }
        }
        // Another process may have published its settings while this one started.
        if (!read_file_waiting(path, text)) {
            Settings unread = defaults;
            unread.unread = std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::not_found;
            qilin::log_out("qilin_run: can't read or initialize the settings in %s; using defaults%s\n", named(path).c_str(),
                        unread.unread ? " (the file is left as it is: changes made in this run aren't saved to it)" : "");
            return unread;
        }
    }
    seen(path, text);
    // Damaged (a power cut as it was written: zeros, or nothing), every
    // setting was at its default, the keys and buttons too: the file as it
    // was at the last good start instead, the damaged one kept aside.
    std::filesystem::path good = path;
    good += ".last";
    const bool damaged = damaged_text(text);
    if (std::string last; damaged && read_file(good, last) && !damaged_text(last)) {
        // (A second damaged file took the first one's place, with what could still be read in it.)
        const std::filesystem::path aside = keep_aside(path, ".damaged", text);
        qilin::log_out("qilin_run: %s was damaged%s; the settings of the last start are used\n", named(path).c_str(),
                    aside.empty() ? "" : (" (kept as " + named(aside) + ")").c_str());
        text = std::move(last);
        if (atomic_write(path, text)) seen(path, text);
    }
    std::vector<std::string> warnings;
    Settings s = parse_settings(text, warnings);
    for (const std::string& w : warnings) qilin::log_out("qilin_run: %s, %s\n", named(path).c_str(), w.c_str());
    for (const std::string& k : shared_keys(s)) qilin::log_out("qilin_run: %s: the keyboard's %s\n", named(path).c_str(), k.c_str());
    // The lines that couldn't be read go when the menu next writes the file:
    // the file as it was is kept beside it, so a hand edit isn't lost.
    if (s.dropped_lines) {
        if (const std::filesystem::path backup = keep_aside(path, ".bak", text); !backup.empty())
            qilin::log_out("qilin_run: the settings file as it was is kept in %s\n", named(backup).c_str());
    } else if (std::string last; !damaged && (!read_file(good, last) || last != text)) {
        atomic_write(good, text);  // (a good start's, for the next damaged one)
    }
    // A frontend that offers settings of its own (Recomp Launcher) wrote the
    // file before the game ever ran: a few lines, no comments, not all the
    // sections. The first start all the same: its players were never told how
    // to open the settings menu. Written in full, so the next one isn't.
    if (!damaged && !s.dropped_lines && frontend_settings(text)) {
        if (const std::string whole = settings_text(s); atomic_write(path, whole)) {
            seen(path, whole);
            s.first_start = true;
        }
    }
    return s;
}

std::vector<std::string> changed_settings(const Settings& s) {
    Settings shown = s;
    shown.sound_device.clear();
    shown.unknown.clear();
    const auto lines = [](const Settings& of) {
        std::vector<std::string> found;
        std::string section;
        std::istringstream in(settings_text(of));
        for (std::string line; std::getline(in, line);) {
            if (line.starts_with('[')) section = line;
            else if (!line.empty() && !line.starts_with('#')) found.push_back(section + line);
        }
        return found;
    };
    const std::vector<std::string> usual = lines(default_settings());
    std::vector<std::string> changed;
    for (const std::string& line : lines(shown))
        if (std::ranges::find(usual, line) == usual.end()) changed.push_back(line.substr(line.find(']') + 1));
    return changed;
}

bool save_settings(const std::filesystem::path& folder, const Settings& s) {
    // The defaults in place of a file that couldn't be read: written, they
    // replaced the player's settings (the menu saves as it closes, F3 and
    // F11 at once).
    if (s.unread) return false;
    const std::filesystem::path file = settings_file(folder);
    const std::string text = settings_text(s);
    if (std::string there; read_file_waiting(file, there)) {
        // Nothing changed: not written again each time the menu closes (a
        // synced folder sent it anew, and a read-only file was reported as
        // unsaved with nothing to save).
        if (there == text) {
            seen(file, text);
            return true;
        }
        // Changed by someone else since it was read: a player editing the
        // file with the game open lost the edit, without a word, at the next
        // F3 or visit to the menu. It is kept beside it.
        bool edited = false;
        {
            const std::lock_guard lock(g_seen_mutex);
            const auto at = last_seen().find(file);
            edited = at != last_seen().end() && at->second != there;
        }
        if (edited) {
            std::filesystem::path aside = file;
            aside += ".edited";
            if (atomic_write(aside, there))
                qilin::log_out("qilin_run: %s was changed while the game ran; that copy is kept as %s\n", named(file).c_str(), named(aside).c_str());
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) return false;
    // A settings file that is a link (to a copy kept in a synced or shared
    // folder) is written where it points: replacing the link itself with a
    // file cut the player's copy off without a word.
    std::filesystem::path path = file;
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(path, ec)) && !ec) {
        const std::filesystem::path target = std::filesystem::canonical(path, ec);
        if (!ec) path = target;
    }
    // Replaced whole through a checked, synced temporary (file_store.hpp): a
    // full disk or a crash leaves the settings that were there.
    if (!atomic_write(path, text)) return false;
    seen(file, text);
    return true;
}

}  // namespace qilin::platform
