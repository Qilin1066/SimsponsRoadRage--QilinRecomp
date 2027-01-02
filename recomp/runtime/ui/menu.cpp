#include "menu.hpp"

#include <array>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cfloat>
#include <bit>
#include <cctype>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "audio_out.hpp"
#include "face_letters.hpp"
#include "found_files.hpp"
#include "file_worker.hpp"
#include "device_lost.hpp"
#include "gfx.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include "input.hpp"
#include "menu_keys.hpp"
#include "menu_language.hpp"
#include "menu_layout.hpp"
#include "menu_rest.hpp"
#include "menu_widgets.hpp"
#include "mute_button.hpp"
#include "pad_words.hpp"
#include "path.hpp"
#include "quick_choice.hpp"
#include "refused_text.hpp"
#include "report_details.hpp"
#include "screenshot_name.hpp"
#include "window.hpp"
#include "window_place.hpp"
#include "log.hpp"

#ifndef QILIN_VERSION
#define QILIN_VERSION "?"
#endif

namespace qilin::ui {

namespace ImGui = qilin::widgets;  // (each text shown is said in the menu's language)

namespace {

// A key as the player's keyboard layout names it: the settings keep SDL's
// scancode names (the key's place on a US keyboard), which on AZERTY or
// QWERTZ name another key than the one written on it (AZERTY's A key
// was shown as "Q"). In the menu's language ("Space" is "Leertaste").
std::string key_label(const std::string& scancode_name) {
    const auto said = [](const std::string& name) { return text::key_words(text::g_language.load(std::memory_order_relaxed), name); };
    const SDL_Scancode scancode = SDL_GetScancodeFromName(scancode_name.c_str());
    if (scancode == SDL_SCANCODE_UNKNOWN) return said(scancode_name);
    const char* name = SDL_GetKeyName(SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false));
    if (!name || !*name) return said(scancode_name);
    // A letter the menu's font doesn't have (a Russian or Greek layout's: all
    // of them were "?"): the key's place on a US keyboard instead.
    if (const auto& fonts = ImGui::GetIO().Fonts->Fonts; !fonts.empty()) {
        const char* p = name;
        while (const Uint32 c = SDL_StepUTF8(&p, nullptr))
            if (c > 0xFFFF || !fonts[0]->IsGlyphInFont(ImWchar(c))) return said(scancode_name);
    }
    return said(name);
}

// The next item on the last one's line if `width` more fits there, else on
// the next line (it ran off the right of a narrow window).
void beside(float width) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) ImGui::SameLine();
}
float button_width(const char* label) { return ImGui::width_of(label) + 2 * ImGui::GetStyle().FramePadding.x; }
// A radio button's or checkbox's: its square and its label.
float box_width(const char* label) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::width_of(label); }

// Greyed text, wrapped at the window's edge.
void dim(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
// The same about the item before, beside it where it fits.
void dim_beside(const char* text) {
    beside(ImGui::CalcTextSize(text).x);
    dim(text);
}
void warn(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.85f, 0.4f, 1));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

VkFormat g_format = VK_FORMAT_UNDEFINED;  // the window's, which ImGui's pipeline info points at while it lives

void check_vk(VkResult r) {
    if (r == VK_SUCCESS) return;
    qilin::log_error("qilin: Vulkan error %d in the settings menu\n", int(r));
    gfx::overlay_failed(int(r));
}

constexpr const char* kHint = "F1 or Esc (controller: Back + Start): settings";
#if defined(QILIN_MENU_HANDHELD)
constexpr const char* kCloseLabel = "Close";
constexpr const char* kDisplayDefaults = "Every setting on this page goes back to its default.";
#else
constexpr const char* kCloseLabel = "Close (Esc)";
constexpr const char* kDisplayDefaults = "Every setting on this page but full screen goes back to its default.";
#endif
constexpr const char* kTouchHint = "Touch the screen for the controls; the cog at the top opens the settings (controller: Back + Start)";

struct Language {
    uint32_t value;
    const char* name;
};
// The console's languages the game has a language for on this disc. The US
// build keeps English; the runtime gives the game the one asked for here
// (host/game_hooks.cpp). On this disc it changes the loading screen's caption
// (the disc has it in these five); the menus' text and the voices are English
// whatever the choice.
constexpr Language kLanguages[] = {{1, "English"}, {3, "Deutsch"}, {4, "Fran\xc3\xa7" "ais"}, {5, "Espa\xc3\xb1ol"}, {6, "Italiano"}};

// The controller's own control (in the Xbox layout) a button is, or -1.
int pad_control(int button) {
    using namespace platform;
    switch (button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return kCtlA;
        case SDL_GAMEPAD_BUTTON_EAST: return kCtlB;
        case SDL_GAMEPAD_BUTTON_WEST: return kCtlX;
        case SDL_GAMEPAD_BUTTON_NORTH: return kCtlY;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return kCtlBlack;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return kCtlWhite;
        case SDL_GAMEPAD_BUTTON_START: return kCtlStart;
        case SDL_GAMEPAD_BUTTON_BACK: return kCtlBack;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return kCtlUp;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return kCtlDown;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return kCtlLeft;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return kCtlRight;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return kCtlLeftThumb;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return kCtlRightThumb;
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return kExtraPaddle1;
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return kExtraPaddle2;
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return kExtraPaddle3;
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return kExtraPaddle4;
        case SDL_GAMEPAD_BUTTON_TOUCHPAD: return kExtraTouchpad;
        case SDL_GAMEPAD_BUTTON_MISC1: return kExtraMisc;
        default: return -1;
    }
}

// The same by letter, where SDL's gamepad `id` has Nintendo's and the player wants them so.
int pad_control(SDL_JoystickID id, int button, bool letters) {
    return pad_control(letters && platform::letters_swapped(SDL_GetGamepadFromID(id)) ? int(platform::by_letter(SDL_GamepadButton(button))) : button);
}

// The same for an axis pushed one way (SDL's sticks are positive right and down), or -1.
int pad_control(int axis, bool positive) {
    using namespace platform;
    switch (axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: return positive ? kCtlLeftStickRight : kCtlLeftStickLeft;
        case SDL_GAMEPAD_AXIS_LEFTY: return positive ? kCtlLeftStickDown : kCtlLeftStickUp;
        case SDL_GAMEPAD_AXIS_RIGHTX: return positive ? kCtlRightStickRight : kCtlRightStickLeft;
        case SDL_GAMEPAD_AXIS_RIGHTY: return positive ? kCtlRightStickDown : kCtlRightStickUp;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return positive ? int(kCtlLeftTrigger) : -1;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return positive ? int(kCtlRightTrigger) : -1;
        default: return -1;
    }
}

const char* pad_label(platform::Control c) {
    // (The first four letters: what the player's own controller has there.)
    const std::array kFaces{platform::kCtlA, platform::kCtlB, platform::kCtlX, platform::kCtlY};
    if (const auto* words = qilin::text::g_buttons.load(std::memory_order_relaxed))
        for (std::size_t i = 0; i < kFaces.size(); ++i)
            if (c == kFaces[i] && words->faces[i]) return words->faces[i];
    return platform::pad_input_label(c);
}

#if !defined(QILIN_MENU_HANDHELD)
// A folder as an address the system opens (in its file manager).
std::string folder_url(const std::filesystem::path& folder) {
    std::error_code ec;
    const std::filesystem::path whole = std::filesystem::absolute(folder, ec);
    const std::u8string path = (ec ? folder : whole).generic_u8string();
    std::string url = path.starts_with(u8'/') ? "file://" : "file:///";
    for (const char8_t ch : path) {
        const uint8_t c = uint8_t(ch);
        if (c < 128 && (std::isalnum(c) || std::string_view("/:._-~").contains(char(c)))) {
            url += char(c);
        } else {
            char hex[4];
            std::snprintf(hex, sizeof hex, "%%%02X", unsigned(c));
            url += hex;
        }
    }
    return url;
}
#endif

// Any open controller's button held, or stick or trigger pushed (beyond where ImGui's own navigation starts).
bool pad_held() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    bool held = false;
    for (int i = 0; ids && i < count && !held; ++i) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
        if (!pad) continue;
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && !held; ++b) held = SDL_GetGamepadButton(pad, SDL_GamepadButton(b));
        for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT && !held; ++a) {
            const int v = SDL_GetGamepadAxis(pad, SDL_GamepadAxis(a));
            held = (a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) ? v > 3000 : (v > 8000 || v < -8000);
        }
    }
    SDL_free(ids);
    return held;
}

// The screen's scale in the window's own units (macOS's points have it already).
// (`screen_scale`: the preview's, in place of the screen's own.)
float shown_scale(SDL_Window* window, float screen_scale) {
    const float shown = SDL_GetWindowDisplayScale(window), density = SDL_GetWindowPixelDensity(window);
    return screen_scale > 0 ? screen_scale : shown > 0 && density > 0 ? shown / density : 1.0f;
}

// The menu's look at a scale of ImGui's own. `fingers`: rows a finger can hit.
void set_menu_scale(float scale, bool fingers = false) {
    auto& current = ImGui::GetStyle();
    if (current.FontScaleMain == scale && (current.TouchExtraPadding.y > 0) == fingers) return;
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    if (fingers) {
        style.FramePadding = ImVec2(9, 10);
        style.ItemSpacing = ImVec2(9, 8);
        style.TouchExtraPadding = ImVec2(4, 4);
        style.GrabMinSize = 26;
        style.ScrollbarSize = 18;
    }
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    current = style;
}
void apply_menu_size(SDL_Window* window, uint32_t percent, float screen_scale = 0, bool fingers = false) {
    int width = 0, height = 0;
    if (!SDL_GetWindowSize(window, &width, &height) || width <= 0 || height <= 0) return;
    set_menu_scale(menu_scale(width, height, shown_scale(window, screen_scale), percent), fingers);
}

}  // namespace

Menu::Menu(platform::Window& window, gfx::Renderer& renderer, platform::Settings& settings, std::filesystem::path folder,
           std::function<void(const platform::Settings&)> apply, std::string game_title, bool fixed_game_aspect, bool custom_hud,
           platform::Input* input)
    : input_(input), window_(window), renderer_(renderer), s_(settings), folder_(std::move(folder)), apply_(std::move(apply)),
      game_title_(std::move(game_title)), fixed_game_aspect_(fixed_game_aspect), custom_hud_(custom_hud),
      e3_demo_(game_title_.ends_with("(E3 2001 demo)")) {
    qilin::text::choose_language(s_.menu_language);
    window_full_ = window_.fullscreen();
    menu_size_ = s_.menu_size;
    gfx::Overlay o;
    if (!renderer_.overlay(o)) return;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // no layout file: the settings are roadrage.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    apply_menu_size(window_.sdl(), s_.menu_size);
    if (touch_device_) phone();
    if (!ImGui_ImplSDL3_InitForVulkan(window_.sdl())) return;
    // Every controller works the menu, not only the first one SDL lists
    // (which can be a virtual pad, or a wheel's base).
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    sdl_backend_ = true;
    if (!start_drawing(o)) return;
    ok_ = true;
    if (input_) input_->set_chord_filter([this](uint32_t id, unsigned physical) { return game_buttons(id, physical); });
    if (std::exchange(s_.first_start, false)) hint_until_ = SDL_GetTicks() + 10000;
}

bool Menu::start_drawing(const gfx::Overlay& o) {
    g_format = VkFormat(o.format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = static_cast<VkInstance>(o.instance);
    info.PhysicalDevice = static_cast<VkPhysicalDevice>(o.physical_device);
    info.Device = static_cast<VkDevice>(o.device);
    info.QueueFamily = o.queue_family;
    info.Queue = static_cast<VkQueue>(o.queue);
    info.PipelineCache = static_cast<VkPipelineCache>(o.pipeline_cache);  // (the game's own, on disk: the menu's shaders are compiled once)
    info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    info.MinImageCount = std::max<uint32_t>(2, o.min_images);
    info.ImageCount = std::max(info.MinImageCount, o.images);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{};
    info.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_format;
    info.CheckVkResultFn = check_vk;
    vulkan_backend_ = ImGui_ImplVulkan_Init(&info);
    return vulkan_backend_;
}

// ImGui's textures are made again from its own copy of their texels: its
// backend marks them as wanted as it lets them go.
void Menu::let_go() {
    if (!ok_ || gone_) return;
    renderer_.set_overlay({});
    renderer_.finish_overlay();
    drawing_ = textures_waiting_ = false;
    if (vulkan_backend_) ImGui_ImplVulkan_Shutdown();
    vulkan_backend_ = false;
    gone_ = true;
}
bool Menu::take_up() {
    gfx::Overlay o;
    if (!gone_ || !renderer_.overlay(o) || !start_drawing(o)) return false;
    gone_ = false;
    return true;
}
void Menu::card_back(bool another) {
    const char* const said = another ? "The graphics card stopped or is gone: another one draws now, and the game goes on where it was."
                                     : "The graphics card stopped and was started again: the game goes on where it was. If it happens often, update its driver.";
#if !defined(QILIN_MENU_HANDHELD)
    if (ok_ && !open_ && s_.pause_asleep) {
        toggle();
        pause_why_ = said;
        return;
    }
#endif
    banner(said);
}
void Menu::card_changed() { banner("This screen is on another graphics card: that one draws the game now."); }

Menu::~Menu() {
    if (input_) input_->set_chord_filter({});
    renderer_.set_overlay({});
    if (vulkan_backend_) {
        gfx::Overlay o;
        if (renderer_.overlay(o)) vkDeviceWaitIdle(static_cast<VkDevice>(o.device));
        ImGui_ImplVulkan_Shutdown();
    }
    if (sdl_backend_) ImGui_ImplSDL3_Shutdown();
    if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
}

void Menu::changed() {
    if (apply_) apply_(s_);
}

// Back and Start together open the menu; the game sees neither of them then
// (MenuShortcut).
bool Menu::shortcut(uint32_t id, bool start, bool down, bool allowed) {
    const std::lock_guard lock(shortcut_mutex_);
    return menu_shortcut_.button(id, start, down, open_, allowed, SDL_GetTicks());
}

unsigned Menu::game_buttons(uint32_t id, unsigned physical) {
    // One read through Windows' XInput is looked at here once a frame
    // (direct_pads): a press not seen there yet waits for that.
    if (id >= platform::Input::kDirectId && id - platform::Input::kDirectId < direct_.size()) {
        const uint16_t seen = direct_[id - platform::Input::kDirectId].buttons;
        physical &= ((seen & platform::kPadBack) ? unsigned(MenuShortcut::kBack) : 0u) | ((seen & platform::kPadStart) ? unsigned(MenuShortcut::kStart) : 0u);
    }
    const std::lock_guard lock(shortcut_mutex_);
    return menu_shortcut_.game_buttons(id, physical, SDL_GetTicks());
}

bool Menu::handle(const SDL_Event& e) {
    if (!ok_) return false;
    if (open_ && stirs(e, trying_pads_)) used_at_ = SDL_GetTicks();
    if (open_ && arranging_ && arrange(e)) return true;
    if (e.type == SDL_EVENT_LOCALE_CHANGED && s_.menu_language == 0) qilin::text::choose_language(0);
#if defined(__ANDROID__)
    // The system's Back, which the window keeps from ending the game
    // (window.cpp), is Esc here: it opens and closes the menu, leaves a list
    // or a question, and gives up a binding.
    if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.key == SDLK_AC_BACK) {
        SDL_Event esc = e;
        esc.key.key = SDLK_ESCAPE, esc.key.scancode = SDL_SCANCODE_ESCAPE;
        return handle(esc);
    }
#endif
    switch (e.type) {
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: return finger(e);
        // (SDL gives a finger as the mouse too: it would press everything twice.)
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.which == SDL_TOUCH_MOUSEID) return open_;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.which == SDL_TOUCH_MOUSEID) return open_;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: touch_last_ = false; break;
        default: break;
    }
    const bool lost_focus = e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
                            e.type == SDL_EVENT_DID_ENTER_BACKGROUND;
    if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) away_ = true;
    else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) away_ = false;
    if (lost_focus) {
        {
            const std::lock_guard lock(shortcut_mutex_);
            menu_shortcut_.clear();
        }
        preview_input_.clear();
        touch_.release();
        menu_touch_.cancel();
        if (input_) input_->set_touch({});
    }
    const bool sync_backend = e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_WINDOW_MOUSE_ENTER ||
                              e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE || e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
                              e.type == SDL_EVENT_WINDOW_FOCUS_LOST;
    if (sync_backend) ImGui_ImplSDL3_ProcessEvent(&e);
    if (e.type == SDL_EVENT_WILL_ENTER_BACKGROUND || e.type == SDL_EVENT_DID_ENTER_BACKGROUND)
        ImGui::GetIO().AddFocusEvent(false);
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED || e.type == SDL_EVENT_GAMEPAD_REMAPPED) {
        const std::lock_guard lock(shortcut_mutex_);
        menu_shortcut_.remove(e.gdevice.which);
    }

    bool pad_shortcut = false;
    if ((e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
        (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e.gbutton.button == SDL_GAMEPAD_BUTTON_START)) {
        pad_shortcut = shortcut(e.gbutton.which, e.gbutton.button == SDL_GAMEPAD_BUTTON_START, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN,
                                !peek_ && !preview_input_.waiting() && capture_ < 0 && !trying_pads_);
    }
    if (capture_ >= 0 && lost_focus) {
        capture_ = -1;
        note_ = "Binding cancelled: the window lost focus.";
    }
    const auto preview_event = preview_input_.update(e, peek_);
    if (preview_event.reveal) {
        peek_ = false;
        auto& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
    if (preview_event.consume) return true;
    if (e.type == SDL_EVENT_JOYSTICK_BATTERY_UPDATED && input_) {
        const int port = input_->port_of(uint32_t(e.jbattery.which));
        if (port >= 0 && low_battery_.now(uint32_t(e.jbattery.which), e.jbattery.percent, e.jbattery.state == SDL_POWERSTATE_ON_BATTERY))
            banner("Controller " + std::to_string(port + 1) + "'s battery is low (" + std::to_string(e.jbattery.percent) + "%).");
    }
    if (mute_pressed(e)) {
        mute(!s_.muted);
        return true;
    }
    // A stick or trigger counts once as it passes half way, not for as long as it's held there.
    int axis_pushed = -1;
    if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis < 16) {
        const uint32_t bits = 3u << (2 * e.gaxis.axis), now = e.gaxis.value >= 16384 ? 1u << (2 * e.gaxis.axis)
                                                             : e.gaxis.value <= -16384 ? 2u << (2 * e.gaxis.axis) : 0u;
        if (now && !(axes_pushed_ & now)) axis_pushed = pad_control(e.gaxis.axis, e.gaxis.value > 0);
        axes_pushed_ = (axes_pushed_ & ~bits) | now;
    }
    // Setting a control's controller button: the next button pressed, or
    // stick or trigger pushed, on any controller (Escape gives up). Seen
    // here, before the menu's own use of the controllers.
    if (capture_ >= 0 && capture_pad_) {
        int from = -1;
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) from = pad_control(e.gbutton.which, e.gbutton.button, s_.face_letters);
        else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) from = axis_pushed;
        else if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) capture_ = -1, note_ = "Unchanged.";
        if (capture_ >= 0 && SDL_GetTicks() >= capture_until_) capture_ = -1, from = -1, note_ = "Nothing was pressed: unchanged.";
        if (from >= 0) bind_pad(platform::Control(from));
        switch (e.type) {
            // (The Space that began this let go: kept from ImGui, it held the
            // key down for good, and the next press of it did nothing.)
            case SDL_EVENT_KEY_UP: ImGui_ImplSDL3_ProcessEvent(&e); return true;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: return true;
            default: break;
        }
    }
    // A mouse button does as a key for a control (not for the mute, which a click would press as well).
    if (capture_ >= 0 && !capture_pad_ && capture_ != kMuteCapture && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && SDL_GetTicks() < capture_until_ &&
        e.button.button >= 1 && e.button.button <= platform::kMouseKeys.size()) {
        const std::string key = platform::kMouseKeys[e.button.button - 1];
        note_.clear();
        for (uint32_t c = 0; c < platform::kControlCount; ++c)
            if (std::erase_if(s_.keys[c], [&](const std::string& k) { return SDL_strcasecmp(k.c_str(), key.c_str()) == 0; }) && int(c) != capture_)
                note_ = key_label(key) + " moved here from " + platform::control_label(platform::Control(c)) + ".";
        s_.keys[capture_].push_back(key);
        capture_ = -1;
        changed();
        return true;
    }
    // Setting a control's key: the next key pressed (Escape gives up).
    if (capture_ >= 0 && e.type == SDL_EVENT_KEY_DOWN) {
        if (SDL_GetTicks() >= capture_until_) {
            capture_ = -1;
            note_ = "Nothing was pressed: unchanged.";
            return true;
        }
        if (!e.key.repeat) {
            const char* name = SDL_GetScancodeName(e.key.scancode);
            if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
                capture_ = -1, note_ = "Unchanged.";
            } else if (name && *name && !platform::key_reserved(name)) {
                const std::string key = name;
                note_.clear();
                // In any case, as the settings file is read ("a = space" by hand
                // was left on A, and Space then pressed both).
                const auto same = [&](const std::string& k) {
                    return std::ranges::equal(k, key, [](char x, char y) { return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y)); });
                };
                for (uint32_t c = 0; c < platform::kControlCount; ++c) {  // a key presses one control
                    auto& list = s_.keys[c];
                    if (std::erase_if(list, same) && int(c) != capture_)
                        note_ = key_label(key) + " moved here from " + platform::control_label(platform::Control(c)) + ".";
                }
                if (capture_ == kMuteCapture) {
                    s_.mute_key = key;
                } else {
                    if (same(s_.mute_key)) s_.mute_key.clear(), note_ = key_label(key) + " moved here from Mute.";
                    s_.keys[capture_].push_back(key);
                }
                capture_ = -1;
                changed();
            } else if (name && *name) {
                // The menu's and the runner's own keys: said, rather than the press doing nothing.
                note_ = key_label(name) + " is kept for the menu and the runner (F1, F3, F9, F11, Esc). Press another key, or Esc to cancel.";
            } else {
                // A key SDL has no name for can't be written to the file or read back.
                note_ = "That key can't be used (it has no name to keep it by). Press another key, or Esc to cancel.";
            }
        }
        return true;
    }
    switch (e.type) {
        case SDL_EVENT_KEY_DOWN: {
            // Give an active editor or popup the first chance to handle Escape.
            if (e.key.key == SDLK_ESCAPE && open_ &&
                (ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))) break;
            if (!e.key.repeat && (e.key.key == SDLK_F1 || e.key.key == SDLK_ESCAPE)) {
                toggle();
                return true;
            }
            if (!e.key.repeat && e.key.key == SDLK_F9) {  // a capture of the next frames, for a report
                capture_frames_ = true;
                return true;
            }
            // A screenshot, unless the player has given a control that key.
            if (!e.key.repeat && e.key.key == SDLK_F12 &&
                std::ranges::none_of(s_.keys, [](const auto& keys) {
                    return std::ranges::any_of(keys, [](const std::string& k) { return SDL_GetScancodeFromName(k.c_str()) == SDL_SCANCODE_F12; });
                })) {
                screenshot_wanted_ = true;
                return true;
            }
            if (!e.key.repeat && e.key.key == SDLK_F3) {  // the frame rate counter, kept in the settings
                s_.performance_overlay = !s_.performance_overlay;
                save();
                return true;
            }
            break;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
            // Back and Start together (alone they're the game's); with the
            // menu open, Start alone closes it too.
            if (pad_shortcut) {
                toggle();
                return true;
            }
            if (screenshot_button(e.gbutton.button, SDL_GetGamepadTypeForID(e.gbutton.which),
                                  mute_button(s_.mute_button) == mute_button(SDL_GAMEPAD_BUTTON_MISC1) || std::ranges::find(s_.pad, platform::kExtraMisc) != s_.pad.end())) {
                screenshot_wanted_ = true;
                return true;
            }
            break;
        }
        default: break;
    }
    // F11 and Alt+Enter switch full screen with the menu up too, as its
    // Full screen entry says (the window does it: window.cpp); they were
    // taken here with every other key and did nothing. Nor are they ImGui's:
    // its Enter also pressed the item the keyboard was on (Close, a list).
    if (platform::Window::fullscreen_keys(e)) return false;
    if (e.type == SDL_EVENT_KEY_DOWN && (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && (e.key.mod & SDL_KMOD_ALT)) return open_;  // held: its repeats
    // (A key held since before the menu or a question came up only repeats: ImGui would take that for a new press, and
    // answer. It makes its own repeats of the keys it has seen pressed.)
    const bool repeated = e.type == SDL_EVENT_KEY_DOWN && e.key.repeat;
    if (!repeated && !sync_backend && (open_ || e.type == SDL_EVENT_GAMEPAD_ADDED || e.type == SDL_EVENT_GAMEPAD_REMOVED))
        ImGui_ImplSDL3_ProcessEvent(&e);
    if (!open_) return false;
    switch (e.type) {  // the game doesn't see input while the menu is up
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: return true;
        default: return false;
    }
}

void Menu::toggle() {
    if (open_) {
        close();
        return;
    }
    open_ = true;
    used_at_ = SDL_GetTicks();
    finger_menu_ = touch_last_ || (touch_device_ && !(input_ && input_->has_controller(0)));
    touch_.release();
    if (input_) input_->set_touch({});
    nav_busy_ = true;  // (the press that opened it isn't also B or a shoulder button's)
    focus_next_ = true;  // (see draw: the window is focused at each visit's first frame)
    hint_until_ = 0;
    screenshot_note_.clear();
    ImGui::GetIO().ClearEventsQueue();
    ImGui::GetIO().ClearInputKeys();
    ImGui::GetIO().ClearInputMouse();
}

void Menu::save() {
    // A file that couldn't be read at the start is left as it is (the
    // defaults in its place would have replaced the player's settings): said
    // once, not as a failure each time.
    if (s_.unread) {
        if (!std::exchange(told_unread_, true))
            qilin::log_out("qilin_run: %s couldn't be read at the start, so this run's changes aren't saved to it\n",
                        qilin::utf8_path(platform::settings_file(folder_)).c_str()),
                banner("The settings file couldn't be read at the start: changes last until the game is closed.");
        return;
    }
    // Written and synced on a thread of its own: the game stood still for it
    // (F3 in play). What it says comes back in tick.
    platform::file_writes().post([folder = folder_, s = s_]() -> std::string {
        if (platform::save_settings(folder, s)) return {};
        const std::string file = qilin::utf8_path(platform::settings_file(folder));
        qilin::log_out("qilin_run: the settings can't be saved to %s\n", file.c_str());
        return "The settings couldn't be saved to " + file + ": is the disk full, or the file read-only?";
    }, platform::kSettingsFileSlot);
}

void Menu::close() {
    // (Saved from the window as it was, a one-off --fullscreen became
    // fullscreen = on for every start after.)
    if (const bool full = window_.fullscreen(); full != window_full_ && !platform::Window::in_game_mode()) window_full_ = full, s_.fullscreen = full;
    if (bool full = false; window_.take_fullscreen_switch(&full)) s_.fullscreen = full;
    save();
    if (open_) ImGui::SetWindowFocus(nullptr);
    open_ = peek_ = false;
    pause_why_.clear();
    about_note_.clear();
    earlier_listed_ = false;
    preview_input_.clear();
    menu_touch_.cancel();
    arranging_ = false;
    stop_trying();
    touch_try_until_ = 0;
    capture_ = -1;
    note_.clear();
}

void Menu::computer_slept() {
    if (!ok_ || open_ || touch_device_ || !s_.pause_asleep) return;  // (a phone's app in the background isn't asked about)
    toggle();
    pause_why_ = "Paused: the computer slept.";
}

float Menu::touch_unit() const { return shown_scale(window_.sdl(), screen_scale_); }

void Menu::phone() {
    touch_device_ = true;
    // (By itself ImGui takes its font of pixels on a phone whose units are three pixels each.)
    if (auto* const fonts = ImGui::GetIO().Fonts; fonts->Fonts.empty()) touch_font_ = fonts->AddFontDefaultVector();
}

void Menu::place_touch() {
    touch_.place(touch_layout_now(true));
}

bool Menu::finger(const SDL_Event& e) {
    // (A mouse as a finger, which SDL makes on phones; a laptop's touchpad.)
    if (e.tfinger.touchID == SDL_MOUSE_TOUCHID) return open_;
    if (const SDL_TouchDeviceType kind = SDL_GetTouchDeviceType(e.tfinger.touchID);
        kind == SDL_TOUCH_DEVICE_INDIRECT_ABSOLUTE || kind == SDL_TOUCH_DEVICE_INDIRECT_RELATIVE) return open_;
    int width = 0, height = 0;
    if (!SDL_GetWindowSize(window_.sdl(), &width, &height)) return open_;
    const uint64_t id = e.tfinger.fingerID, now = SDL_GetTicks();
    const float x = e.tfinger.x * float(width), y = e.tfinger.y * float(height);
    const bool down = e.type == SDL_EVENT_FINGER_DOWN;
    if (down) touch_last_ = true;
    if (open_) {
        if (e.tfinger.touchID == SDL_PEN_TOUCHID) return true;  // (a pen is the mouse here, as SDL gives it)
        if (peek_) {  // a touch comes back from looking at the picture, and presses nothing in the menu
            if (down) peek_ = false;
            return true;
        }
        if (down) menu_touch_.down(id, x, y, 10 * touch_unit(), now);
        else if (e.type == SDL_EVENT_FINGER_MOTION) menu_touch_.move(id, x, y);
        else if (e.type == SDL_EVENT_FINGER_UP) menu_touch_.up(id);
        else menu_touch_.cancel();
        return true;
    }
    if (!input_) return false;
    if (down) {
        place_touch();
        touch_.down(id, x, y, now);
    } else if (e.type == SDL_EVENT_FINGER_MOTION) {
        touch_.move(id, x, y);
    } else {
        touch_.up(id, e.type == SDL_EVENT_FINGER_UP, now);
    }
    const uint32_t felt = touch_.pressed();
    if (s_.touch_feel && (felt & ~touch_felt_)) input_->touch_tick();
    touch_felt_ = felt;
    if (touch_.take_settings()) toggle();
    else input_->set_touch(touch_.state());
    return true;
}

void Menu::menu_finger_input() {
    menu_step_ = menu_touch_.step(SDL_GetTicks());
    if (!menu_step_.pointer && !menu_step_.leave) return;
    // (After the backend's own frame, which gives the mouse's place: the finger's is the one that counts.)
    ImGuiIO& io = ImGui::GetIO();
    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
    if (menu_step_.leave) {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        return;
    }
    io.AddMousePosEvent(menu_step_.x, menu_step_.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, menu_step_.button);
}

void Menu::menu_finger_scroll() {
    if (!menu_step_.scrolls) {
        scroll_window_ = 0;
        return;
    }
    if (!scroll_window_) {
        // The window the finger began on, or the one around it that scrolls (a list is one of its own).
        ImGuiWindow* on = nullptr;
        ImGui::FindHoveredWindowEx(ImVec2(menu_step_.from_x, menu_step_.from_y), false, &on, nullptr);
        while (on && on->ScrollMax.y <= 0 && (on->Flags & ImGuiWindowFlags_ChildWindow)) on = on->ParentWindow;
        if (!on) return;
        scroll_window_ = on->ID;
    }
    if (ImGuiWindow* on = ImGui::FindWindowByID(scroll_window_); on && menu_step_.scroll != 0)
        ImGui::SetScrollY(on, std::clamp(on->Scroll.y - menu_step_.scroll, 0.0f, on->ScrollMax.y));
}

void Menu::bind_pad(platform::Control bound) {
    if (capture_ < 0) return;
    note_.clear();
    for (uint32_t c = 0; c < platform::kControlCount; ++c)  // a button presses one control: the two swap
        if (int(c) != capture_ && s_.pad[c] == bound) {
            s_.pad[c] = s_.pad[size_t(capture_)];
            note_ = std::string(platform::control_label(platform::Control(c))) + " now has " + pad_label(s_.pad[c]) + ".";
        }
    s_.pad[size_t(capture_)] = bound;
    capture_ = -1;
    pad_quiet_ = true;
    changed();
}

// A controller SDL doesn't list, read through Windows' XInput (seen in the
// field: Windows had it, SDL none for the whole run), plays the game through
// Input; the menu, which saw only SDL's events, couldn't be opened with Back
// and Start or worked with it. Here its state is looked at once a frame
// (each few milliseconds while the menu is up) for what SDL's events give.
void Menu::direct_pads() {
    if (!input_) return;
    using namespace platform;
    const bool focused = (SDL_GetWindowFlags(window_.sdl()) & SDL_WINDOW_INPUT_FOCUS) != 0;
    bool toggle_wanted = false;
    for (uint32_t port = 0; port < direct_.size(); ++port) {
        PadState now{};
        direct_there_[port] = input_->direct_pad(port, &now);
        if (!direct_there_[port] || !focused) now = PadState{};  // (without the focus, as let go)
        const PadState was = std::exchange(direct_[port], now);
        const uint32_t id = Input::kDirectId + port;
        if (!direct_there_[port]) {
            const std::lock_guard lock(shortcut_mutex_);
            menu_shortcut_.remove(id);
            continue;
        }
        const bool allowed = !peek_ && !preview_input_.waiting() && capture_ < 0 && !trying_pads_;
        for (const bool start : {false, true}) {  // Back first: both in one look are the pair
            const uint16_t bit = start ? kPadStart : kPadBack;
            const bool down = (now.buttons & bit) != 0;
            if (down != ((was.buttons & bit) != 0) && shortcut(id, start, down, allowed)) toggle_wanted = true;
        }
        const uint32_t pressed = platform::pressed_controls(now) & ~platform::pressed_controls(was);
        if (peek_ && pressed) {  // any button comes back from looking at the picture, and isn't also the menu's
            peek_ = false;
            pad_quiet_ = true;
            auto& io = ImGui::GetIO();
            io.ClearEventsQueue();
            io.ClearInputKeys();
            io.ClearInputMouse();
        } else if (capture_ >= 0 && capture_pad_ && pressed) {
            bind_pad(Control(std::countr_zero(pressed)));
        }
    }
    if (toggle_wanted) toggle();
}

bool Menu::direct_held() const {
    return std::ranges::any_of(direct_, [](const platform::PadState& s) {
        return s.buttons || std::ranges::any_of(s.analog, [](uint8_t v) { return v > 24; }) ||
               std::ranges::any_of(s.thumbs, [](int16_t v) { return v > 8000 || v < -8000; });
    });
}

// The direct controllers' buttons and sticks to ImGui (the strongest of
// them, as SDL's backend merges its controllers), after its own frame.
void Menu::direct_nav() {
    if (!input_ || std::ranges::none_of(direct_there_, [](bool b) { return b; })) return;
    using namespace platform;
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    const auto strongest = [&](auto value) {
        float v = 0.0f;
        for (uint32_t port = 0; port < direct_.size(); ++port)
            if (direct_there_[port]) v = std::max(v, std::clamp(value(direct_[port]), 0.0f, 1.0f));
        return v;
    };
    static constexpr std::pair<ImGuiKey, uint16_t> kButtons[] = {
        {ImGuiKey_GamepadStart, kPadStart},       {ImGuiKey_GamepadBack, kPadBack},       {ImGuiKey_GamepadDpadLeft, kPadLeft},
        {ImGuiKey_GamepadDpadRight, kPadRight},   {ImGuiKey_GamepadDpadUp, kPadUp},       {ImGuiKey_GamepadDpadDown, kPadDown},
        {ImGuiKey_GamepadL3, kPadLeftThumb},      {ImGuiKey_GamepadR3, kPadRightThumb}};
    for (const auto& [key, bit] : kButtons)
        io.AddKeyEvent(key, strongest([bit](const PadState& s) { return (s.buttons & bit) ? 1.0f : 0.0f; }) >= 0.5f);
    static constexpr std::pair<ImGuiKey, PadAnalog> kAnalogButtons[] = {
        {ImGuiKey_GamepadFaceDown, kPadA}, {ImGuiKey_GamepadFaceRight, kPadB}, {ImGuiKey_GamepadFaceLeft, kPadX},
        {ImGuiKey_GamepadFaceUp, kPadY},   {ImGuiKey_GamepadL1, kPadWhite},    {ImGuiKey_GamepadR1, kPadBlack}};
    for (const auto& [key, a] : kAnalogButtons)
        io.AddKeyEvent(key, strongest([a](const PadState& s) { return float(s.analog[a]) / 255.0f; }) >= 0.5f);
    // Triggers from rest, the sticks past SDL's suggested dead zone (8000), as the backend reads SDL's.
    for (const auto& [key, a] : {std::pair{ImGuiKey_GamepadL2, kPadLeftTrigger}, std::pair{ImGuiKey_GamepadR2, kPadRightTrigger}}) {
        const float v = strongest([a](const PadState& s) { return float(s.analog[a]) / 255.0f; });
        io.AddKeyAnalogEvent(key, v > 0.1f, v);
    }
    struct Stick {
        ImGuiKey key;
        int axis;
        float sign;
    };
    static constexpr Stick kSticks[] = {
        {ImGuiKey_GamepadLStickLeft, 0, -1.0f}, {ImGuiKey_GamepadLStickRight, 0, 1.0f}, {ImGuiKey_GamepadLStickUp, 1, 1.0f},
        {ImGuiKey_GamepadLStickDown, 1, -1.0f}, {ImGuiKey_GamepadRStickLeft, 2, -1.0f}, {ImGuiKey_GamepadRStickRight, 2, 1.0f},
        {ImGuiKey_GamepadRStickUp, 3, 1.0f},    {ImGuiKey_GamepadRStickDown, 3, -1.0f}};
    for (const Stick& stick : kSticks) {
        const float v = strongest([&stick](const PadState& s) { return (stick.sign * float(s.thumbs[stick.axis]) - 8000.0f) / (32767.0f - 8000.0f); });
        io.AddKeyAnalogEvent(stick.key, v > 0.1f, v);
    }
}

void Menu::tick() {
    // Remember a switch accepted by the window thread, including shortcuts
    // used outside the menu.
    if (bool full = false; window_.take_fullscreen_switch(&full) && full != s_.fullscreen) {
        s_.fullscreen = full;
        if (!open_) save();
    }
    if (!ok_ || gone_) return;
    for (std::string& said : platform::file_writes().take_notes()) banner(std::move(said));
    window_.want_cursor(open_ && !peek_);
    // The backend shows the cursor at each of its frames, the counter's and
    // the hint's too: only while the menu is up is that its to do.
    if (open_ && !peek_) ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    else ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    const uint64_t now = SDL_GetTicks();
    if (capture_ >= 0 && now >= capture_until_) capture_ = -1, note_ = "Nothing was pressed: unchanged.";
    direct_pads();
    if (input_ && open_) input_->keep_rumbling();  // (the rumble tried on the controls page ends; in play the game's Swap calls it)
    if (std::exchange(screenshot_wanted_, false)) save_screenshot();
    // The game paused by itself, under this menu, as the player has asked:
    // the race went on while they were at another window, or with a flat
    // battery (the game never sees controller 1 go: the keyboard is there).
    const bool there = input_ && input_->has_controller(0);
    const bool went = std::exchange(pad_there_, there) && !there, left = std::exchange(away_seen_, away_) != away_ && away_;
    // (Not for a controller that went while the player had the one on the screen.)
    const bool on_screen = touch_last_ && touch_.show() == platform::TouchControls::Show::All;
    if (s_.auto_pause && !open_ && ((went && !on_screen) || left)) toggle();
    // The controls on the screen: by themselves on a phone or tablet while no
    // controller is connected, elsewhere only where the settings ask for them.
    if (input_ && (touch_device_ || s_.touch == platform::Settings::Touch::Always)) {
        bool pad = false;
        for (uint32_t port = 0; port < platform::Input::kPorts && !pad; ++port) pad = input_->has_controller(port);
        place_touch();
        touch_.update(s_.touch, touch_device_, pad, now);
        if (!open_) input_->set_touch(touch_.state());
    } else if (touch_.show() != platform::TouchControls::Show::None) {
        touch_.update(s_.touch, touch_device_, false, now);
        if (input_) input_->set_touch({});
    }
    const bool touch = (!open_ || peek_) && touch_.show() != platform::TouchControls::Show::None;
    if (touch && touch_.show() == platform::TouchControls::Show::All) hint_until_ = 0;  // (it has done its work, and lay over the buttons)
    const bool hint = !open_ && (now < hint_until_ || now < banner_until_);
    const bool counter = !open_ && s_.performance_overlay;
    if (!open_ && !hint && !counter && !touch) {
        if (drawing_) renderer_.set_overlay({}), drawing_ = false;
        return;
    }
    // The controls alone, and nothing about them changed: what was drawn last
    // is drawn again, without a new frame of ImGui's.
    TouchPicture picture;
    if (touch && !open_ && !hint && !counter)
        picture = {touch_.layout(), touch_.show(), touch_.left(), touch_.right(), touch_.pressed(), s_.touch_opacity, touch_.pad()};
    if (drawing_ && !textures_waiting_ && picture.show != platform::TouchControls::Show::None && picture == touch_drawn_) return;
    touch_drawn_ = picture;
    drawing_ = true;
    // ImGui's textures, uploaded by the last frame's overlay at its present
    // (on the render thread), stay as they are until that's done.
    if (std::exchange(textures_waiting_, false)) renderer_.finish_overlay();
    if ((touch || touch_try_until_ || arranging_) && !touch_font_) {
        auto* const fonts = ImGui::GetIO().Fonts;
        if (fonts->Fonts.empty()) fonts->AddFontDefault();  // (the menu's stays the first)
        touch_font_ = fonts->AddFontDefaultVector();
    }
    qilin::text::name_buttons(s_.face_letters);
    letters_ = false;
    if (s_.face_letters) {
        int pads = 0;
        SDL_JoystickID* const ids = SDL_GetGamepads(&pads);
        for (int i = 0; ids && i < pads && !letters_; ++i) letters_ = platform::letters_swapped(SDL_GetGamepadFromID(ids[i]));
        SDL_free(ids);
    }
    ImGui::GetIO().ConfigNavSwapGamepadButtons = letters_;
    ImGui_ImplVulkan_NewFrame();
    apply_menu_size(window_.sdl(), menu_size_, screen_scale_, open_ && finger_menu_);
    ImGui_ImplSDL3_NewFrame();
    direct_nav();
    menu_finger_input();
    // While a controller's button is being set, and after until it's let go, the menu doesn't move with it
    // (ImGui would see the held button as pressed afresh once it's back).
    // (Three seconds at most: a stick or button that hangs kept every controller out of the menu.)
    if (!pad_quiet_) pad_quiet_from_ = now;
    if (pad_quiet_ && ((!pad_held() && !direct_held()) || now - pad_quiet_from_ >= 3000)) pad_quiet_ = false;
    const bool pad_quiet = pad_quiet_ || (capture_ >= 0 && capture_pad_);
    if (!((SDL_GetWindowFlags(window_.sdl()) & SDL_WINDOW_INPUT_FOCUS)) || peek_ || preview_input_.waiting() || pad_quiet)
        ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    if (std::exchange(trying_pads_, false)) ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_HasGamepad;  // (its page sets it again)
    ImGui::NewFrame();
    menu_finger_scroll();
#if defined(QILIN_MENU_HANDHELD)
    // iPadOS and Android: the menu, the hint and the frame times keep to
    // SDL's safe area (the window less the rounded corners, the camera's
    // cut-out and the strips the system's gestures start from), as Toy
    // Commander's menu does; every page places itself in WorkPos and
    // WorkSize.
    if (ImGuiViewport* vp = ImGui::GetMainViewport()) {
        SDL_Rect safe{};
        if (SDL_GetWindowSafeArea(window_.sdl(), &safe) && safe.w > 0 && safe.h > 0) {
            const float x0 = std::max(vp->WorkPos.x, vp->Pos.x + float(safe.x)), y0 = std::max(vp->WorkPos.y, vp->Pos.y + float(safe.y));
            const float x1 = std::min(vp->WorkPos.x + vp->WorkSize.x, vp->Pos.x + float(safe.x + safe.w));
            const float y1 = std::min(vp->WorkPos.y + vp->WorkSize.y, vp->Pos.y + float(safe.y + safe.h));
            if (x1 > x0 && y1 > y0) vp->WorkPos = ImVec2(x0, y0), vp->WorkSize = ImVec2(x1 - x0, y1 - y0);
        }
    }
#endif
    if (touch) draw_touch(ImGui::GetBackgroundDrawList(), touch_.layout(), touch_.show() == platform::TouchControls::Show::All);
    if (counter) draw_frame_times();
    if (hint) draw_hint();
    else if (open_ && !peek_ && arranging_) draw_arranging();
    else if (open_ && !peek_) draw_menu();
    ImGui::Render();
    // The frame's draw lists, copied: the overlay draws them at the present,
    // on the render thread (gfx::make_threaded), while this thread goes on to
    // the next frame. ImGui's textures are left out unless one has an upload
    // waiting; then the next frame waits for this one's present first.
    struct Snapshot {
        ImDrawData data;
        ~Snapshot() {
            for (ImDrawList* l : data.CmdLists) IM_DELETE(l);
        }
    };
    if (const ImDrawData* live = ImGui::GetDrawData()) {
        auto snap = std::make_shared<Snapshot>();
        snap->data = *live;
        snap->data.CmdLists.resize(0);
        for (ImDrawList* l : live->CmdLists) snap->data.CmdLists.push_back(l->CloneOutput());
        bool uploads = false;
        if (live->Textures)
            for (const ImTextureData* t : *live->Textures) uploads |= t->Status != ImTextureStatus_OK;
        if (!uploads) snap->data.Textures = nullptr;
        textures_waiting_ = uploads;
        renderer_.set_overlay([snap, &renderer = renderer_](void* cmd) {
            // The window's format changed (another screen, HDR switched on):
            // ImGui's pipeline made for it. The GPU is done with the old one,
            // as the swapchain was made again before this frame.
            if (const VkFormat now_shown = VkFormat(renderer.window_format()); now_shown != VK_FORMAT_UNDEFINED && now_shown != g_format) {
                g_format = now_shown;
                ImGui_ImplVulkan_PipelineInfo pipeline{};
                pipeline.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
                pipeline.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
                pipeline.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_format;
                ImGui_ImplVulkan_CreateMainPipeline(&pipeline);
            }
            ImGui_ImplVulkan_RenderDrawData(&snap->data, static_cast<VkCommandBuffer>(cmd));
        });
    }
    if (close_asked_) close_asked_ = false, close();
}

void Menu::save_screenshot() {
    uint32_t width = 0, height = 0;
    window_.pixel_size(&width, &height);
    const std::filesystem::path folder = folder_ / "screenshots";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    gfx::Image picture = renderer_.read_presented(width, height);
    for (size_t k = 3; k < picture.rgba.size(); k += 4) picture.rgba[k] = 255;  // as a window shows it: its bars are black, not see-through
    std::string file;
    if (SDL_Time now = 0; !ec && !picture.rgba.empty() && SDL_GetCurrentTime(&now)) {
        SDL_DateTime at{};
        if (SDL_TimeToDateTime(now, &at, true))
            file = screenshot_name(at.year, at.month, at.day, at.hour, at.minute, at.second, [&](const std::string& name) {
                std::error_code none;
                return name == last_screenshot_ || std::filesystem::exists(folder / name, none);  // (the last may still be being written)
            });
    }
    if (file.empty()) {
        qilin::log_out("qilin_run: the screenshot can't be saved to %s\n", qilin::utf8_path(folder).c_str());
        screenshot_note_ = "The screenshot couldn't be saved.";
    } else {
        last_screenshot_ = file;
        gfx::write_png_later(qilin::utf8_path(folder / file), std::move(picture));  // on a thread of its own: the game isn't held up
        screenshot_note_ = "Screenshot: screenshots/" + file + " in the data folder.";
    }
    banner(screenshot_note_);
}

void Menu::banner(std::string text) {
    banner_until_ = SDL_GetTicks() + std::max<uint64_t>(6000, text.size() * 60);  // (a long one: the time to read it)
    banner_ = std::move(text);
}

void Menu::frame_shown(double ms, std::vector<std::string> details) {
    frame_times_.add(ms);
    frame_details_ = std::move(details);
}

// F3: how fast and how evenly frames reach the screen, top left. The lows
// are the frame rates of the slowest 1% and 0.1% of frames over the last
// 20 s (as PunchOutWii--QilinRecomp's counter).
void Menu::draw_frame_times() {
    const FrameTimes::Summary s = frame_times_.summary();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 8.0f, vp->WorkPos.y + 8.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##frame times", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    if (s.frames == 0) {
        ImGui::TextUnformatted("frame times: waiting for frames");
    } else {
        ::ImGui::Text("%.1f fps  %.2f ms", s.fps, s.average_ms);
        ImGui::Text("1%% low %.1f  0.1%% low %.1f", s.low1_fps, s.low01_fps);
        ImGui::Text("worst %.1f ms", s.worst_ms);
        std::array<float, 240> samples;
        const auto recent = frame_times_.recent(samples);
        ImGui::PlotLines("##ft", recent.data(), int(recent.size()), 0, nullptr, 0.0f, 50.0f, ImVec2(15.0f * ImGui::GetFontSize(), 3.0f * ImGui::GetFontSize()));
    }
    for (const std::string& line : frame_details_) ImGui::TextUnformatted(line.c_str());
    ImGui::End();
}

void Menu::draw_hint() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 12, vp->WorkPos.y + vp->WorkSize.y - 12), ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##hint", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    // (A capture's or a file's path can be longer than the window is wide.)
    ImGui::PushTextWrapPos(std::max(ImGui::GetFontSize() * 8, vp->WorkSize.x - 48));
    ImGui::TextUnformatted(SDL_GetTicks() < banner_until_ ? banner_.c_str() : touch_device_ ? kTouchHint : kHint);
    ImGui::PopTextWrapPos();
    ImGui::End();
}

bool Menu::small_button(const char* label) { return finger_menu_ ? ImGui::Button(label) : ImGui::SmallButton(label); }

// White, on a darker edge so they show over a bright picture; what is held is lit.
void Menu::draw_touch(ImDrawList* to, const platform::TouchLayout& l, bool whole) const {
    using platform::TouchKey;
    const float u = l.unit, solid = float(s_.touch_opacity) / 100.0f;
    const uint32_t pressed = touch_.pressed();
    const auto ink = [&](float grey, float alpha) { return ImGui::GetColorU32(ImVec4(grey, grey, grey, alpha * solid)); };
    const auto held = [&](TouchKey k) { return ((pressed >> unsigned(k)) & 1u) != 0; };
    const auto label = [&](ImVec2 at, const char* text, float size, ImU32 colour) {
        ImFont* const font = touch_font_ ? touch_font_ : ImGui::GetFont();
        const ImVec2 box = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        const ImVec2 from(std::round(at.x - box.x / 2), std::round(at.y - box.y / 2));
        to->AddText(font, size, ImVec2(from.x + u, from.y + u), ink(0, 0.6f), text);
        to->AddText(font, size, from, colour, text);
    };
    // Round, or a bar with round ends.
    const auto plate = [&](const platform::TouchSpot& s, ImVec4 fill, bool lit) {
        const ImVec2 a(s.x - s.w, s.y - s.h), b(s.x + s.w, s.y + s.h);
        const float round = std::min(s.w, s.h);
        fill.w *= solid;
        to->AddRectFilled(a, b, ImGui::GetColorU32(fill), round);
        to->AddRect(a, b, ink(0, 0.55f), round, 4.0f * u);
        to->AddRect(a, b, ink(1, lit ? 1.0f : 0.85f), round, 2.0f * u);
    };
    {  // the settings' cog
        const auto& s = l.at(TouchKey::Settings);
        const bool lit = held(TouchKey::Settings);
        plate(s, lit ? ImVec4(1, 1, 1, 0.5f) : ImVec4(0, 0, 0, 0.35f), lit);
        for (int k = 0; k < 8; ++k) {
            const float angle = float(k) * 0.7853982f, c = std::cos(angle), n = std::sin(angle);
            to->AddLine(ImVec2(s.x + c * 6 * u, s.y + n * 6 * u), ImVec2(s.x + c * 11 * u, s.y + n * 11 * u), ink(1, 1), 3.6f * u);
        }
        to->AddCircle(ImVec2(s.x, s.y), 6 * u, ink(1, 1), 0, 3.4f * u);
    }
    if (!whole) return;
    struct Key {
        TouchKey key;
        const char* name;
        ImVec4 colour;  // the Xbox controller's own
        float text;
    };
    static const Key kKeys[] = {
        {TouchKey::A, "A", ImVec4(0.35f, 0.85f, 0.35f, 1), 30},       {TouchKey::B, "B", ImVec4(1.0f, 0.38f, 0.33f, 1), 30},
        {TouchKey::X, "X", ImVec4(0.45f, 0.68f, 1.0f, 1), 28},        {TouchKey::Y, "Y", ImVec4(1.0f, 0.85f, 0.3f, 1), 28},
        {TouchKey::LeftTrigger, "LT", ImVec4(1, 1, 1, 1), 22},        {TouchKey::RightTrigger, "RT", ImVec4(1, 1, 1, 1), 22},
        {TouchKey::Back, "BACK", ImVec4(1, 1, 1, 1), 14},             {TouchKey::Start, "START", ImVec4(1, 1, 1, 1), 14}};
    for (const Key& k : kKeys) {
        const auto& s = l.at(k.key);
        const bool lit = held(k.key);
        plate(s, lit ? ImVec4(k.colour.x, k.colour.y, k.colour.z, 0.75f) : ImVec4(0, 0, 0, 0.35f), lit);
        ImVec4 text = k.colour;
        text.w = solid;
        label(ImVec2(s.x, s.y), k.name, k.text * u, lit ? ink(1, 1) : ImGui::GetColorU32(text));
    }
    // Black and White: their colours say which is which, as on the controller.
    plate(l.at(TouchKey::Black), held(TouchKey::Black) ? ImVec4(0.45f, 0.45f, 0.45f, 1) : ImVec4(0, 0, 0, 0.9f), held(TouchKey::Black));
    plate(l.at(TouchKey::White), held(TouchKey::White) ? ImVec4(0.55f, 0.55f, 0.55f, 1) : ImVec4(1, 1, 1, 0.8f), held(TouchKey::White));
    {  // the D-pad: a disc with four arrows
        const auto& s = l.at(TouchKey::Pad);
        plate(s, ImVec4(0, 0, 0, 0.35f), false);
        const uint16_t ways = touch_.pad();
        const auto arrow = [&](float dx, float dy, uint16_t bit) {
            const float r = s.w, x = s.x + dx * r * 0.6f, y = s.y + dy * r * 0.6f, h = r * 0.2f;
            const ImVec2 tip(x + dx * h, y + dy * h), one(x - dx * h - dy * h * 1.3f, y - dy * h + dx * h * 1.3f),
                two(x - dx * h + dy * h * 1.3f, y - dy * h - dx * h * 1.3f);
            if (ways & bit) to->AddCircleFilled(ImVec2(x, y), r * 0.36f, ink(1, 0.45f));
            to->AddTriangleFilled(tip, two, one, ink(1, 1));
        };
        arrow(0, -1, platform::kPadUp), arrow(0, 1, platform::kPadDown), arrow(-1, 0, platform::kPadLeft), arrow(1, 0, platform::kPadRight);
    }
    // The sticks: where the thumb has them, or faintly where it might land.
    const auto stick = [&](const platform::TouchSpot& home, const platform::TouchControls::Stick& now, float knob) {
        const ImVec2 middle(now.held ? now.x : home.x, now.held ? now.y : home.y), top(now.held ? now.at_x : home.x, now.held ? now.at_y : home.y);
        const float faint = now.held ? 1.0f : 0.55f;
        to->AddCircleFilled(middle, home.w, ink(0, 0.3f * faint));
        to->AddCircle(middle, home.w, ink(0, 0.55f * faint), 0, 4.0f * u);
        to->AddCircle(middle, home.w, ink(1, 0.85f * faint), 0, 2.0f * u);
        to->AddCircleFilled(top, knob, ink(1, (now.held ? 0.7f : 0.45f) * faint));
        to->AddCircle(top, knob, ink(0, 0.5f * faint), 0, 1.5f * u);
    };
    stick(l.stick, touch_.left(), 24 * u);
    stick(l.look, touch_.right(), 15 * u);
    if (!touch_.right().held) label(ImVec2(l.look.x, l.look.y - l.look.w - 9 * u), qilin::text::say("camera").c_str(), 13 * u, ink(1, 0.7f));
}

bool Menu::confirmed_button(const char* label, const char* what, const char* yes) {
    if (ImGui::Button(label)) ImGui::OpenPopup(label);
    bool confirmed = false;
    if (ImGui::BeginPopup(label)) {
        ImGui::SetNavCursorVisible(true);  // (Cancel is highlighted whatever opened it: a hidden highlight takes no key and no button)
        ImGui::PushTextWrapPos(ImGui::GetMainViewport()->WorkSize.x * 0.7f);
        ImGui::TextUnformatted(what);
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(yes)) confirmed = true, ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return confirmed;
}

void Menu::draw_menu() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowBgAlpha(0.88f);
    // close() clears ImGui's focus, and ImGui focuses a window by itself only when it is new or missed a frame:
    // with no frames between visits the window would open unfocused, and a controller or the keyboard can't move in it
    // (ToyCommander issue 11). So it is focused at the first frame of every visit.
    if (std::exchange(focus_next_, false)) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNavCursorVisible(true);  // (the first press of a controller's A or Enter counts: a hidden highlight takes none)
    }
    ImGui::Begin("Settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::Text("%s - settings (the game is paused)", game_title_.c_str());
    // Close and Quit, top right on every page, as in the other recomps.
    const ImGuiStyle& st = ImGui::GetStyle();
    const float buttons = ImGui::CalcTextSize(finger_menu_ ? "Close" : kCloseLabel).x + ImGui::CalcTextSize("Quit the game").x +
                          4 * st.FramePadding.x + st.ItemSpacing.x;
    const float available = ImGui::GetContentRegionAvail().x;
    const float offset = available - buttons;
    if (offset >= ImGui::GetItemRectMax().x - ImGui::GetCursorScreenPos().x + st.ItemSpacing.x)
        ImGui::SameLine(ImGui::GetCursorPosX() + offset);
    if (ImGui::Button(finger_menu_ ? "Close" : kCloseLabel)) close_asked_ = true;
    if (available >= buttons) ImGui::SameLine();
    // Asked first: it's beside Close, and a press meant for that lost the race under way.
    const bool quit = confirmed_button("Quit the game", "Quit? Anything since the game last saved is lost.", "Quit");
    // A controller alone: B closes the menu, as Start does, and the shoulder
    // buttons turn its pages, when they aren't a popup's, a list's or a value's.
    if (!nav_busy_ && capture_ < 0) {
        if (ImGui::IsKeyPressed(letters_ ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight, false)) close_asked_ = true;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) select_page_ = (page_ + 2) % 3;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) select_page_ = (page_ + 1) % 3;
    }
    if (!pause_why_.empty()) warn(pause_why_);
    ImGui::Separator();
    if (ImGui::BeginTabBar("pages")) {
        const std::pair<const char*, void (Menu::*)()> pages[] = {
            {"Controls", &Menu::controls_page}, {"Display", &Menu::display_page}, {"Game", &Menu::game_page}};
        const int wanted = std::exchange(select_page_, -1);
        for (int k = 0; k < 3; ++k)
            if (ImGui::BeginTabItem(pages[k].first, nullptr, k == wanted ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
                // (Turned with the mouse while a key was awaited, the next key
                // pressed went to a control out of sight.)
                if (std::exchange(page_, k) != k) capture_ = -1, note_.clear(), earlier_listed_ = false;
                // The page alone scrolls: Close, Quit and the tabs went off the top with it, and a finger or a mouse had to
                // come all the way back for them. (In a very small window the whole menu scrolls: they'd leave the page no room.)
                const ImVec2 room = ImGui::GetContentRegionAvail();
                const bool own = room.y >= 6 * ImGui::GetFrameHeightWithSpacing() && room.x >= 30 * ImGui::GetFontSize();
                if (own) ImGui::BeginChild("page", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
                ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
                (this->*pages[k].second)();
                ImGui::PopItemWidth();
                if (preview_scroll_ >= 0) ImGui::SetScrollY(preview_scroll_ * ImGui::GetScrollMaxY());
                if (own) ImGui::EndChild();
                ImGui::EndTabItem();
            }
        ImGui::EndTabBar();
    }
    nav_busy_ = ImGui::IsAnyItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || capture_ >= 0 || pad_quiet_;
    ImGui::End();
    if (quit) {
        close();
        quit_ = true;
    }
}

// The picture's shape: the game's cameras widen to it (see host/aspect.cpp).
void Menu::aspect_combo() {
    struct Shape {
        uint32_t w, h;
        const char* name;
    };
    static const Shape kShapes[] = {
        {0, 0, "Auto (the screen's shape)"}, {4, 3, "4:3 (the original)"}, {16, 10, "16:10"},
        {16, 9, "16:9 (the console's widescreen)"}, {64, 27, "21:9 ultrawide"}, {32, 9, "32:9 super ultrawide"},
    };
    std::string current = std::to_string(s_.aspect_w) + ":" + std::to_string(s_.aspect_h);
    for (const Shape& k : kShapes)
        if (k.w == s_.aspect_w && k.h == s_.aspect_h) current = k.name;
    if (begin_list("Aspect ratio", current.c_str())) {
        for (const Shape& k : kShapes)
            if (ImGui::Selectable(k.name, k.w == s_.aspect_w && k.h == s_.aspect_h)) s_.aspect_w = k.w, s_.aspect_h = k.h, changed();
        end_list();
    }
    dim_beside(fixed_game_aspect_ ? "(changes apply after restarting the game)" : "(wider: more at the sides)");

    // The render resolution, with the size it gives at the shape shown.
    const float aspect = renderer_.picture().aspect;
    auto size_of = [&](uint32_t lines) {
        platform::Settings t = s_;
        t.resolution = lines;
        uint32_t sx = 1, sy = 1;
        platform::resolution_scale(t, aspect, 480 * lines, &sx, &sy);
        return std::to_string(640 * sx) + "x" + std::to_string(480 * sy);
    };
    const std::string now = std::to_string(640 * renderer_.resolution_scale_x()) + "x" + std::to_string(480 * renderer_.resolution_scale_y());
    // (The size in use is auto's only while auto is chosen.)
    constexpr uint32_t kMost = platform::Settings::kMostResolution;
    std::vector<std::string> names = {s_.resolution ? std::string("Auto (the window's size)") : "Auto (the window's size: " + now + ")", "1x, " + size_of(1) + " (the original)"};
    for (uint32_t k = 2; k <= kMost; ++k) names.push_back(std::to_string(k) + "x, " + size_of(k));
    if (!fixed_game_aspect_) {
        static const char* const kHud[] = {"At the screen's edges", "In the middle 4:3 (as on a 4:3 TV)", "Stretched (as the game draws it)"};
        int hud = int(s_.hud);
        if (list("HUD (wider than 4:3)", &hud, kHud, 3)) s_.hud = platform::Settings::Hud(hud), changed();
    }
    if (begin_list("Render resolution", names[std::min(s_.resolution, kMost)].c_str())) {
        for (uint32_t k = 0; k <= kMost; ++k)
            if (ImGui::Selectable(names[k].c_str(), s_.resolution == k)) s_.resolution = k, changed();
        end_list();
    }
    if (!s_.resolution && ImGui::Checkbox("Lower it where the graphics card is too slow for 60 frames a second", &s_.ease_resolution)) changed();
    // (Auto names the size in use itself.)
    if (const gfx::Renderer::Refusals refused = renderer_.refusals(); s_.resolution && refused.scale_x) {
        uint32_t sx = 1, sy = 1;
        platform::resolution_scale(s_, aspect, 480 * s_.resolution, &sx, &sy);
        if (sx == refused.scale_x && sy == refused.scale_y)
            if (const std::string note = refused_resolution(sx, sy, renderer_.resolution_scale_x(), renderer_.resolution_scale_y(),
                                                            refused.scale == gfx::Renderer::Refusals::Why::Memory);
                !note.empty())
                warn(note);
    }
    // (Looked at from the menu, the paused picture stayed the same.)
    if (!fixed_game_aspect_) dim("The shape, the HUD and the resolution change when the game goes on.");
}

void Menu::display_page() {
    bool original = bool(s_.enhanced_display);
    if (ImGui::Checkbox("Compare with the original picture (the console's)", &original)) {
        set_original_display(s_, original);
        changed();
    }
    if (original) {
        ImGui::TextWrapped("Close the menu to look at the game as the console drew it. Untick this to have your own display settings back.");
        return;
    }
#if !defined(QILIN_MENU_HANDHELD)  // iPadOS and Android: the whole screen, always
    ImGui::SeparatorText("Window");
    const bool game_mode = platform::Window::in_game_mode();  // (the box is the desktop's there)
    bool full = game_mode ? s_.fullscreen : window_.fullscreen();
    if (ImGui::Checkbox("Full screen (F11 or Alt+Enter)", &full)) {
        if (game_mode) s_.fullscreen = full;
        else window_.request_fullscreen(full);
    }
    int on = -1;
    if (const std::vector<std::string> screens = window_.screens(&on); screens.size() > 1) {
        if (begin_list("Screen", on >= 0 ? screens[size_t(on)].c_str() : "?")) {
            for (int k = 0; k < int(screens.size()); ++k)
                if (::ImGui::Selectable(screens[size_t(k)].c_str(), k == on)) window_.request_screen(k);
            end_list();
        }
    }
    window_sizes();
#endif
    quick_choices();
    ImGui::SeparatorText("Picture");
    aspect_combo();
    int scaling = int(s_.scaling);
    bool any = false;
    any |= ImGui::RadioButton("Whole multiples (sharpest)", &scaling, int(platform::Settings::Scaling::Integer));
    beside(box_width("Fit (keeps its shape)"));
    any |= ImGui::RadioButton("Fit (keeps its shape)", &scaling, int(platform::Settings::Scaling::Fit));
    beside(box_width("Fill the window"));
    any |= ImGui::RadioButton("Fill the window", &scaling, int(platform::Settings::Scaling::Stretch));
    if (any) s_.scaling = platform::Settings::Scaling(scaling), changed();
    if (ImGui::Checkbox("Smooth (bilinear; off: sharp pixels)", &s_.smooth)) changed();
    bool fsr3 = false;
    const gfx::Renderer::Refusals refused = renderer_.refusals();
    const auto say_refused = [](const char* name, gfx::Renderer::Refusals::Why why) {
        if (why != gfx::Renderer::Refusals::Why::No) warn(refused_option(name, why == gfx::Renderer::Refusals::Why::Memory));
    };
    {
        // Anti-aliasing: one of SMAA and FSR 3 (in its mode), or neither.
        using Fsr3 = platform::Settings::Fsr3;
        static const char* const kAa[] = {"Off", "SMAA", "AMD FSR 3: native", "AMD FSR 3: quality (1.5x)", "AMD FSR 3: balanced (1.7x)",
                                          "AMD FSR 3: performance (2x)"};
        // (Hit & Run composes its frame in a texture: FSR 3 finds no scene in it, so it isn't offered there.)
        const bool has_scene = game_title_ != "The Simpsons: Hit & Run";
        int aa = has_scene && s_.fsr3 != Fsr3::Off ? 1 + int(s_.fsr3) : s_.smaa ? 1 : 0;
        if (list("Anti-aliasing", &aa, kAa, has_scene ? 6 : 2)) s_.smaa = aa == 1, s_.fsr3 = aa >= 2 ? Fsr3(aa - 1) : Fsr3::Off, changed();
        dim_beside(aa >= 3   ? "(the 3D scene smoothed over frames, drawn smaller and upscaled)"
                   : aa == 2 ? "(the 3D scene smoothed over frames)"
                             : "(smooths jagged edges; with a higher render resolution, smoother still)");
        fsr3 = aa >= 2;
        if (aa == 1) say_refused("SMAA", refused.smaa);
        if (fsr3) say_refused("FSR 3", refused.fsr3);
        if (fsr3) {
            if (ImGui::Checkbox("FSR 3 frame generation", &s_.fsr3_fg)) changed();
            dim_beside("(a frame made between each two; best with vsync)");
            if (s_.fsr3_fg && refused.fsr3 == gfx::Renderer::Refusals::Why::No) say_refused("FSR 3 frame generation", refused.fsr3_fg);
        }
    }
    if (ImGui::Checkbox("AMD FSR 1 upscaling", &s_.fsr)) changed();
    dim_beside(s_.scaling == platform::Settings::Scaling::Integer ? "(not at whole multiples)"
                                                                  : "(where the picture is shown larger than it's drawn)");
    if (s_.fsr) say_refused("FSR 1", refused.fsr);
    if (s_.fsr || fsr3) {  // FSR 1's and FSR 3's
        int sharp = int(s_.sharpness);
        if (ImGui::SliderInt("FSR sharpness", &sharp, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.sharpness = uint32_t(sharp), changed();
    }
    int look = int(s_.look);
    any = ImGui::RadioButton("Plain", &look, int(platform::Settings::Look::Plain));
    beside(box_width("CRT television"));
    any |= ImGui::RadioButton("CRT television", &look, int(platform::Settings::Look::Crt));
    if (any) s_.look = platform::Settings::Look(look), changed();
    if (s_.look == platform::Settings::Look::Crt) {
        int scan = int(s_.scanlines), mask = int(s_.mask);
        if (ImGui::SliderInt("Scanlines", &scan, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.scanlines = uint32_t(scan), changed();
        if (ImGui::SliderInt("Phosphor stripes", &mask, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.mask = uint32_t(mask), changed();
    }
    const auto percent = [&](const char* label, uint32_t& value, int least, int most) {
        int v = int(value);
        if (ImGui::SliderInt(label, &v, least, most, "%d%%", ImGuiSliderFlags_AlwaysClamp)) value = uint32_t(v), changed();
    };
    if (ImGui::TreeNode("Colours")) {
        percent("Brightness", s_.brightness, 50, 150);
        percent("Contrast", s_.contrast, 50, 150);
        percent("Gamma (higher: the dark parts lighter)", s_.gamma, 50, 200);
        percent("Saturation", s_.saturation, 0, 200);
        static const char* const kAids[] = {"Off", "Red-green (protanopia)", "Red-green (deuteranopia)", "Blue-yellow (tritanopia)"};
        int aid = int(s_.colour_aid);
        if (list("Colour blindness aid", &aid, kAids, 4)) s_.colour_aid = platform::Settings::ColourAid(uint8_t(aid)), changed();
        if (ImGui::Button("Colours as the game's")) s_.brightness = s_.contrast = s_.gamma = s_.saturation = 100, changed();
        ImGui::TreePop();
    }
    if (ImGui::Checkbox("Vsync (off: the lowest latency, may tear)", &s_.vsync)) changed();
    {
        static const char* const kRates[] = {"Original (the console's)", "60", "The display's refresh rate", "Unlimited", "A number of my own"};
        // (The E3 demo has no more than 60: d3d.cpp, apply_settings.)
        const int rates = e3_demo_ ? 2 : 5;
        int rate = std::min(int(s_.frame_rate), rates - 1);
        if (list("Frame rate", &rate, kRates, rates)) s_.frame_rate = platform::Settings::FrameRate(rate), changed();
#if !defined(QILIN_MENU_HANDHELD)
        if (rate >= 2 && ImGui::Checkbox("60 at most on the computer's battery", &s_.battery_sixty)) changed();
#endif
        if (window_.saves_power()) dim("(60 at most while this device saves its battery)");
        else if (window_.hot()) dim("(60 at most until this device has cooled down)");
        if (s_.frame_rate == platform::Settings::FrameRate::Limit && !e3_demo_) {
            int limit = int(s_.frame_rate_limit);
            if (ImGui::SliderInt("Frames a second", &limit, int(platform::Settings::kLeastFrameRate), int(platform::Settings::kMostFrameRate), "%d",
                                 ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic))
                s_.frame_rate_limit = uint32_t(limit), changed();
            if (s_.vsync) dim("(with vsync, no more than the display's refresh rate)");
        }
#if !defined(QILIN_MENU_HANDHELD)
        if (s_.vsync && rate <= int(platform::Settings::FrameRate::Sixty) &&
            ImGui::Checkbox("Full screen at a multiple of 60 Hz", &s_.match_refresh)) changed();
#endif
    }
    if (ImGui::Checkbox("Low latency (with vsync: at most one frame waiting)", &s_.low_latency)) changed();
#if defined(QILIN_MENU_HANDHELD)
    if (ImGui::Checkbox("Frame times", &s_.performance_overlay)) changed();
#else
    if (ImGui::Checkbox("Frame times (F3)", &s_.performance_overlay)) changed();
#endif
    {
        // (Taken when the slider is let go: the menu would move under the mouse.)
        int size = int(s_.menu_size);
        if (ImGui::SliderInt("Size of this menu", &size, 75, 200, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.menu_size = uint32_t(size), changed();
        if (!ImGui::IsItemActive()) menu_size_ = s_.menu_size;
    }
    if (ImGui::Button("Look at the picture")) peek_ = true;
    dim_beside(finger_menu_ ? "(touch the screen to come back)" : "(any key or button comes back)");
#if defined(QILIN_MENU_HANDHELD)
    if (ImGui::Button("Save a screenshot")) screenshot_wanted_ = true;
#else
    if (ImGui::Button("Save a screenshot (F12)")) screenshot_wanted_ = true;
#endif
#if !defined(QILIN_MENU_HANDHELD)
    beside(button_width("Open the screenshots folder"));
    folder_button("Open the screenshots folder", "screenshots");
    if (!folder_note_.empty()) warn(folder_note_);
    if (screenshot_note_.empty()) dim("(the picture without this menu; a controller's Share button saves one too)");
    else dim(screenshot_note_.c_str());
#else
    if (screenshot_note_.empty()) dim_beside("(the picture without this menu; a controller's Share button saves one too)");
    else dim(screenshot_note_.c_str());
#endif

    if (custom_hud_) {
        ImGui::SeparatorText("HUD");
        static const char* const kPlacement[] = {"Original", "Custom"};
        int placement = int(s_.hud_placement);
        if (list("HUD placement", &placement, kPlacement, 2))
            s_.hud_placement = platform::Settings::HudPlacement(placement), changed();
        if (s_.hud_placement == platform::Settings::HudPlacement::Custom) {
            int x = int(s_.hud_inset_x), y = int(s_.hud_inset_y);
            if (ImGui::SliderInt("Horizontal inset", &x, 0, 25, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.hud_inset_x = uint32_t(x), changed();
            if (ImGui::SliderInt("Vertical inset", &y, 0, 25, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.hud_inset_y = uint32_t(y), changed();
        }
        if (ImGui::Button("HUD back to the original")) {
            s_.hud_placement = platform::Settings::HudPlacement::Original;
            s_.hud_inset_x = s_.hud_inset_y = 0;
            changed();
        }
        dim("Corner HUD groups move together; central messages stay centred. Placement updates when play resumes.");
    }

    ImGui::SeparatorText("Enhancements");
    const uint32_t most = renderer_.max_anisotropy();
    if (most > 1) {
        // (A setting past this GPU's most is used at that.)
        const uint32_t chosen = std::min(s_.anisotropy, most);
        const std::string label = chosen <= 1 ? std::string("Off (the console's)") : std::to_string(chosen) + "x";
        if (begin_list("Anisotropic filtering", label.c_str())) {
            for (uint32_t level = 1; level <= most; level *= 2)
                if (ImGui::Selectable(level == 1 ? "Off (the console's)" : (std::to_string(level) + "x").c_str(), chosen == level))
                    s_.anisotropy = level, changed();
            end_list();
        }
        dim_beside("(the 3D world's textures)");
    } else {
        dim("Anisotropic filtering: this GPU doesn't have it.");
    }
    if (ImGui::Checkbox("Texture packs", &s_.texture_packs)) changed();
    beside(button_width("Reload"));
    if (ImGui::Button("Reload")) reload_textures_ = true;
    beside(box_width("Save the textures drawn"));
    if (ImGui::Checkbox("Save the textures drawn", &s_.dump_textures)) changed();
    dim("(textures/load and textures/dump in the data folder: <width>x<height>_<hash>.png)");
    if (const auto found = platform::found_files().textures(); s_.texture_packs && found.read) {
        if (found.used) ImGui::TextWrapped("Pictures found for textures: %s", std::to_string(found.used).c_str());
        if (!found.archives.empty()) warn(found.archives.front() + " is an archive, which isn't read: unpack it there, then press Reload.");
        else if (!found.used && found.misnamed) warn("The pictures in textures/load aren't named as the game's textures, so none is used.");
    }
#if !defined(QILIN_MENU_HANDHELD)
    folder_button("Open the textures folder", "textures/load");
#endif
    ImGui::SeparatorText("Graphics device");
    dim(("In use: " + renderer_.device_name() + ".").c_str());
    if (const std::vector<std::string>& cards = renderer_.cards(); cards.size() > 1 || !s_.graphics_card.empty()) {
        const bool there = s_.graphics_card.empty() || std::ranges::find(cards, s_.graphics_card) != cards.end();
        const std::string chosen = s_.graphics_card.empty() ? std::string("The best one") : s_.graphics_card + (there ? "" : " (can't be used now)");
        if (begin_list("Graphics card", chosen.c_str())) {
            if (ImGui::Selectable("The best one", s_.graphics_card.empty())) s_.graphics_card.clear(), changed();
            for (const std::string& name : cards)
                if (::ImGui::Selectable(name.c_str(), s_.graphics_card == name)) s_.graphics_card = name, changed();
            end_list();
        }
        if (const std::string& why = renderer_.card_refused(); !why.empty()) warn("The one chosen when the game started isn't in use: " + why + ".");
        dim("The graphics card changes at the game's next start.");
    }
    ImGui::Separator();
    if (confirmed_button("This page back to the defaults", kDisplayDefaults, "Reset")) {
        platform::default_display(s_);
        changed();
    }
}

void Menu::controls_page() {
    ImGui::SeparatorText("Controllers");
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n; ++i) {
        const char* name = SDL_GetGamepadNameForID(ids[i]);
        const int port = input_ ? input_->port_of(ids[i]) : -1;
        // Which of the game's controllers each is, for two players sharing.
        if (port >= 0) ImGui::BulletText("Controller %d: %s", port + 1, name ? name : "a controller");
        if (port > 0) {
            ImGui::PushID(port);
            beside(button_width("Make it controller 1"));
            if (small_button("Make it controller 1")) input_->make_first(uint32_t(port));
            ImGui::PopID();
        }
        if (port >= 0 && n > 1 && s_.rumble && s_.rumble_strength) {  // (which of them it is)
            ImGui::PushID(port);
            beside(button_width("Shake it"));
            if (small_button("Shake it")) input_->try_rumble(uint32_t(port));
            ImGui::PopID();
        }
        if (port < 0) {
            ImGui::BulletText("%s%s", name ? name : "A controller", input_ ? " (not used: the game takes four)" : "");
            if (input_) {
                ImGui::PushID(int(ids[i]));
                beside(button_width("Make it controller 1"));
                if (small_button("Make it controller 1")) input_->make_first_id(ids[i]);
                ImGui::PopID();
            }
        }
    }
    SDL_free(ids);
    // (One read through Windows' XInput, which SDL didn't list, was left out:
    // "None connected" with a controller in the hand.)
    for (uint32_t port = 0; port < direct_there_.size(); ++port)
        if (direct_there_[port]) ImGui::BulletText("Controller %u (read through Windows' XInput)", port + 1), ++n;
    unknown_pads();
    if (input_)
        for (const std::string& name : input_->refused_pads())
            warn(name + ": connected, but this account may not read it. Install the steam-devices package (or its udev rules), connect it again and start the game anew.");
    if (n == 0) dim(touch_device_ ? "None connected: touch the screen in the game to play with the controls drawn on it."
                                  : "None connected: the keyboard plays controller 1.");
    if (input_) touch_settings();
    {
        static const char* const kPlayers[] = {"Player 1, with controller 1", "Player 2", "Player 3", "Player 4"};
        int player = int(s_.keyboard_player) - 1;
        if (list("The keyboard is", &player, kPlayers, 4)) s_.keyboard_player = uint32_t(player) + 1, changed();
        if (player > 0) dim("(while controller 1 is connected; without one, the keyboard is player 1)");
        if (ImGui::Checkbox("Two players at the keyboard", &s_.second_keys)) changed();
        if (s_.second_keys) dim("Player 2: the arrows; A is right Ctrl, B the slash, X right Shift, Y the full stop (or the number pad's 0, full stop, 1 and 2), Start the number pad's Enter.");
    }
    if (ImGui::Checkbox("Rumble", &s_.rumble)) changed();
    if (s_.rumble) {
        int strength = int(s_.rumble_strength);
        if (ImGui::SliderInt("Rumble strength", &strength, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp))
            s_.rumble_strength = uint32_t(strength), changed();
        if (input_) {
            beside(button_width("Try it"));
            if (ImGui::Button("Try it")) input_->try_rumble();
        }
    }
    if (ImGui::Checkbox("Nintendo controllers: A, B, X and Y by their letters", &s_.face_letters)) changed();
    dim_beside("(off: by where they are on an Xbox controller)");
    int zone = int(s_.stick_deadzone);
    if (ImGui::SliderInt("Stick dead zone", &zone, 0, 50, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.stick_deadzone = uint32_t(zone), changed();
    dim_beside("(0: the game's own only)");
    int answer = int(s_.stick_sensitivity);
    if (ImGui::SliderInt("Stick sensitivity", &answer, 50, 200, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.stick_sensitivity = uint32_t(answer), changed();
    dim_beside("(lower: finer near the centre)");
    int still = int(s_.trigger_deadzone);
    if (ImGui::SliderInt("Trigger dead zone", &still, 0, 50, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.trigger_deadzone = uint32_t(still), changed();
    dim_beside("(for a trigger that no longer rests at nothing)");
    if (game_title_ == "The Simpsons: Road Rage" || e3_demo_) {
        // In Settings::GasLatch's order.
        static const char* const kGas[] = {"Off", "A", "Right trigger"};
        int gas = int(s_.gas_latch);
        if (list("Gas that stays down", &gas, kGas, 3)) s_.gas_latch = platform::Settings::GasLatch(gas), changed();
        dim_beside("(one press holds it, the next lets go; in a race)");
        bool lean = s_.tilt_steering != 0;
        if (ImGui::Checkbox("Steer by tilting", &lean)) s_.tilt_steering = lean ? 35 : 0, changed();
        dim_beside(touch_device_ ? "(this device, or a controller that senses it; in a race)" : "(a controller that senses it, such as a DualSense or a Switch Pro Controller; in a race)");
        if (lean) {
            int degrees = int(s_.tilt_steering);
            if (ImGui::SliderInt("Tilt for a full turn (degrees)", &degrees, 15, 60, "%d", ImGuiSliderFlags_AlwaysClamp)) s_.tilt_steering = uint32_t(degrees), changed();
        }
    }
#if !defined(QILIN_MENU_HANDHELD)
    int turn = int(s_.keyboard_steering);
    if (ImGui::SliderInt("Gentle steering with keys", &turn, 0, 500, "%d ms", ImGuiSliderFlags_AlwaysClamp)) s_.keyboard_steering = uint32_t(turn), changed();
    dim_beside("(how long a key takes to steer all the way)");
#endif
    controller_view();
    ImGui::SeparatorText("Keys and buttons");
    ImGui::TextWrapped("Controllers use the Xbox controller's layout (Black and White are the shoulder buttons). "
                       "Add gives a control another key; choose a key to remove it (Delete, Y or a right-click do at once). "
                       "Choose a controller button to change it, then press the new one (or push a stick or trigger); Delete, Y or a right-click set none.");
    if (!note_.empty()) warn(note_);
    // A key on two controls (a hand edit; the menu moves a key it's given)
    // presses both: said here, not only in the log.
    for (const std::string& shared : platform::shared_keys(s_)) {
        const std::string key = shared.substr(0, shared.find(" presses "));  // (as the settings file has it)
        warn(key_label(key) + shared.substr(key.size()) + " (choose it under one of them to remove it there).");
    }
    if (ImGui::BeginTable("keys", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthFixed, ImGui::GetContentRegionAvail().x * 0.25f);
        ImGui::TableSetupColumn("Keys");
        ImGui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthFixed, ImGui::GetContentRegionAvail().x * 0.3f);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // (nothing to choose there: the arrows go by it)
        ImGui::TableHeadersRow();
        ImGui::PopItemFlag();
        // Delete, a controller's Y or a right-click on a key or button takes
        // it away. (Y is also ImGui's press of an item: not that here.)
        const bool clear_pressed = !nav_busy_ && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(letters_ ? ImGuiKey_GamepadFaceLeft : ImGuiKey_GamepadFaceUp, false));
        const auto clears = [&] { return ImGui::IsItemClicked(ImGuiMouseButton_Right) || (clear_pressed && ImGui::IsItemFocused()); };
        for (uint32_t c = 0; c < platform::kControlCount; ++c) {
            ImGui::PushID(int(c));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(platform::control_label(platform::Control(c)));
            ImGui::TableSetColumnIndex(1);
            auto& list = s_.keys[c];
            for (size_t k = 0; k < list.size(); ++k) {
                ImGui::PushID(int(k));
                // Shown as the keyboard's layout names the key (AZERTY's "A"
                // for the key saved by its US position, "Q"); saved as before.
                const std::string label = key_label(list[k]) + "##key";
                if (k) beside(button_width(label.c_str()));
                // (Removed by a right-click alone, a key given by mistake
                // couldn't be taken away with a controller or by touch.)
                if (small_button(label.c_str()) && !clear_pressed) ImGui::OpenPopup("key");
                bool remove = clears();
                if (ImGui::BeginPopup("key")) {
                    finger_rows(true);
                    remove |= ImGui::Selectable("Remove this key");
                    ImGui::Selectable("Keep it");
                    finger_rows(false);
                    ImGui::EndPopup();
                }
                ImGui::PopID();
                if (remove) {
                    list.erase(list.begin() + long(k));
                    changed();
                    break;
                }
            }
            if (!list.empty()) beside(button_width("Add"));
            if (capture_ == int(c) && !capture_pad_) {
#if defined(QILIN_MENU_HANDHELD)
                warn("Press a key (Esc: cancel)");
#else
                warn("Press a key or a mouse button (Esc: cancel)");
#endif
            } else if (small_button("Add")) {
                capture_ = int(c);
                capture_pad_ = false;
                capture_until_ = SDL_GetTicks() + 5000;
                note_.clear();
            }
            ImGui::TableSetColumnIndex(2);
            if (capture_ == int(c) && capture_pad_) {
                warn("Press a button (Esc: cancel)");
                if (small_button("None")) {  // (with the mouse, or by touch)
                    capture_ = -1;
                    s_.pad[c] = platform::kControlCount;
                    changed();
                }
            } else {
                if (small_button((std::string(pad_label(s_.pad[c])) + "###pad").c_str()) && !clear_pressed) {
                    capture_ = int(c);
                    capture_pad_ = true;
                    capture_until_ = SDL_GetTicks() + 5000;
                    note_.clear();
                }
                if (capture_ != int(c) && clears() && s_.pad[c] != platform::kControlCount) {
                    s_.pad[c] = platform::kControlCount;
                    changed();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (confirmed_button("This page back to the defaults", "Every key and button, the keyboard's player, the controls on the screen, the rumble and the sticks go back to their defaults.", "Reset")) {
        platform::default_controls(s_);
        capture_ = -1, capture_pad_ = false;  // a binding under way would land on top of the defaults
        note_.clear();
        changed();
    }
#if defined(QILIN_MENU_HANDHELD)
    dim("Back (controller: Back + Start): this menu; in it, B closes and the shoulder buttons turn the pages.");
#else
    dim("F1 or Esc (controller: Back + Start): this menu; in it, B closes and the shoulder buttons turn the pages. "
        "F3: frame times. F9: capture frames for a report. F12: a screenshot. F11 or Alt+Enter: full screen.");
#endif
}

// A list whose rows a finger can hit.
bool Menu::begin_list(const char* label, const char* shown) {
    if (!::ImGui::BeginCombo(ImGui::named(label, ImGui::give_way(label)).c_str(), qilin::text::say(shown).c_str(),
                             finger_menu_ ? ImGuiComboFlags_HeightLargest : ImGuiComboFlags_None))
        return false;
    finger_rows(true);
    return true;
}
void Menu::end_list() {
    finger_rows(false);
    ImGui::EndCombo();
}
bool Menu::list(const char* label, int* value, const char* const names[], int count) {
    if (!finger_menu_) return ImGui::Combo(label, value, names, count);
    bool chosen = false;
    if (begin_list(label, *value >= 0 && *value < count ? names[*value] : "")) {
        for (int k = 0; k < count; ++k)
            if (ImGui::Selectable(names[k], k == *value) && k != *value) *value = k, chosen = true;
        end_list();
    }
    return chosen;
}
// (A row of a list takes up the space between rows: that is what is made larger.)
void Menu::finger_rows(bool begin) const {
    const ImGuiStyle& style = ImGui::GetStyle();
    if (!finger_menu_) return;
    if (begin) ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 2 * style.FramePadding.y + style.ItemSpacing.y));
    else ImGui::PopStyleVar();
}

void Menu::touch_settings() {
    using Touch = platform::Settings::Touch;
    static const char* const kShow[] = {"On phones and tablets, when touched", "Always", "Off"};
    int show = int(s_.touch);
    if (list("Controls on the screen", &show, kShow, 3)) s_.touch = Touch(show), changed();
    if (s_.touch == Touch::Off && touch_device_) dim("(touch the screen for the settings button alone)");
    if (s_.touch == Touch::Off || (!touch_device_ && s_.touch != Touch::Always)) return;
    dim(touch_device_ && s_.touch == Touch::Auto ? "(gone while a controller is connected; touch the screen then for the settings button alone)"
                                                 : "(for fingers: a controller drawn over the game)");
    bool any = false, trying = false;
    const auto slider = [&](const char* label, uint32_t* value, int least, int most) {
        int v = int(*value);
        if (ImGui::SliderInt(label, &v, least, most, "%d%%", ImGuiSliderFlags_AlwaysClamp)) *value = uint32_t(v), any = true;
        trying |= ImGui::IsItemActive();
    };
    slider("Their size", &s_.touch_size, 50, 150);
    slider("How solid they are", &s_.touch_opacity, 10, 100);
    if (ImGui::Checkbox("Left-handed (steer on the right)", &s_.touch_left_handed)) any = trying = true;
    if (any) changed();
    touch_more();
    // Shown over the menu while they change.
    const uint64_t now = SDL_GetTicks();
    if (trying) touch_try_until_ = now + 1200;
    if (now < touch_try_until_) draw_touch(ImGui::GetForegroundDrawList(), touch_.layout(), true);
}

void Menu::game_page() {
    if (game_title_ == "The Simpsons: Hit & Run" || game_title_ == "The Simpsons: Road Rage" || e3_demo_) {
        ImGui::SeparatorText("World detail");
        int distance = int(s_.draw_distance);
        const bool comparing = bool(s_.enhanced_display);  // the console's, until the comparison is over
        ImGui::BeginDisabled(comparing);
        if (ImGui::SliderInt("Draw distance", &distance, 1, platform::Settings::kMaxDrawDistance, "%dx", ImGuiSliderFlags_AlwaysClamp)) {
            s_.draw_distance = uint32_t(distance);
            changed();
        }
        if (game_title_ == "The Simpsons: Road Rage" || e3_demo_) {
            int view = int(s_.field_of_view);
            if (ImGui::SliderInt("Field of view", &view, 80, 140, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.field_of_view = uint32_t(view), changed();
            dim_beside("(in a race; 100%: the game's own)");
        }
        if (game_title_ != "The Simpsons: Hit & Run") {
            if (ImGui::Checkbox("Hide the HUD in a race", &s_.hide_hud)) changed();
            dim_beside("(for screenshots and videos)");
        }
        ImGui::EndDisabled();
        if (comparing) dim("(the console's, while the display page compares with the original picture)");
    }
    if (game_title_ == "The Simpsons: Road Rage") {
        // In Settings::HolidayCostume's order.
        static const char* kCostumes[] = {"By the calendar", "Halloween Bart", "Pilgrim Marge", "Christmas Apu", "New Year's Krusty"};
        int costume = int(s_.holiday_costume);
        if (list("Holiday costume", &costume, kCostumes, IM_ARRAYSIZE(kCostumes)))
            s_.holiday_costume = platform::Settings::HolidayCostume(costume), changed();
        dim("(from the next time you open the character select)");
        // In Settings::HiddenCar's order.
        static const char* kCars[] = {"The driver's own", "Mr Burns' limousine", "The nuclear bus", "The red brick car"};
        int car = int(s_.hidden_car);
        if (list("Player 1's car", &car, kCars, IM_ARRAYSIZE(kCars))) s_.hidden_car = platform::Settings::HiddenCar(car), changed();
        dim("(a hidden car takes the place of the driver you pick)");
        if (ImGui::Checkbox("Show the films before the title screen", &s_.opening_films)) changed();
        if (ImGui::CollapsingHeader("Cheats")) {
            dim("(the game's own, without their button codes; some begin with the next race)");
            dim("(with a cheat or a hidden car a mission you win doesn't count: the game's own rule)");
            static_assert(platform::kCheatNames.size() == 10);
            // In platform::kCheatNames' order.
            static const char* kCheats[] = {"Night",         "More cameras",   "Seen from above", "Two players side by side", "No map",
                                            "Slow motion", "Flat people", "Special moves",   "Collision boxes",          "Time trial, no passengers"};
            for (uint32_t k = 0; k < IM_ARRAYSIZE(kCheats); ++k)
                if (bool on = s_.cheats >> k & 1; ImGui::Checkbox(kCheats[k], &on)) s_.cheats ^= 1u << k, changed();
            if (s_.cheats >> 1 & 3) dim("(the cameras: on the game's pause page, left and right on its camera line; the one from above is there too)");
        }
    }
    if (e3_demo_) dim("Sunday Drive: as you choose the driver, hold both triggers and press Y.");
    ImGui::SeparatorText("Pause");
    if (ImGui::Checkbox(touch_device_ ? "Pause when another app is in front" : "Pause when I leave the window", &s_.auto_pause)) changed();
    dim_beside("(or controller 1 is unplugged: this menu opens)");
    if (!touch_device_ && ImGui::Checkbox("Pause when the computer sleeps", &s_.pause_asleep)) changed();
    ImGui::SeparatorText("Sound and language");
    int volume = int(s_.volume);
    if (ImGui::SliderInt("Volume", &volume, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s_.volume = uint32_t(volume), changed();
    mute_settings();
#if !defined(QILIN_MENU_HANDHELD)
    if (ImGui::Checkbox("Mute when another window has the focus", &s_.mute_unfocused)) changed();
#endif
    if (!note_.empty()) warn(note_);
    if (ImGui::Checkbox("Night mode (quiet sounds louder, loud ones quieter)", &s_.night_mode)) changed();
    if (ImGui::Checkbox("Mono (both sides the same)", &s_.mono)) changed();
    int balance = s_.balance;
    if (ImGui::SliderInt("Balance", &balance, -100, 100, balance < 0 ? "%d (left)" : balance > 0 ? "%d (right)" : "%d", ImGuiSliderFlags_AlwaysClamp))
        s_.balance = balance, changed();
    int latency = int(s_.sound_latency);
    if (ImGui::SliderInt("Sound latency", &latency, 20, 200, "%d ms", ImGuiSliderFlags_AlwaysClamp)) s_.sound_latency = uint32_t(latency), changed();
#if defined(QILIN_MENU_HANDHELD)
    dim("(less is closer to the picture; too little for the device makes gaps)");
#else
    dim("(less is closer to the picture; too little for the computer makes gaps)");
#endif
    static const char* kChannels[] = {"The device's own (up to 5.1)", "Stereo", "5.1"};
    int channels = s_.channels == 2 ? 1 : s_.channels == 6 ? 2 : 0;
    if (list("Sound output", &channels, kChannels, 3)) s_.channels = channels == 1 ? 2 : channels == 2 ? 6 : 0, changed();
    // The playback device: the system's default (followed when it changes:
    // a controller with a headset socket, a streaming app or a monitor can
    // take the default over while the game runs), or one by name.
    if (begin_list("Sound device", s_.sound_device.empty() ? "The system's default" : s_.sound_device.c_str())) {
        static std::vector<std::string> devices;
        if (ImGui::IsWindowAppearing()) devices = platform::AudioOut::playback_devices();
        if (ImGui::Selectable("The system's default", s_.sound_device.empty())) s_.sound_device.clear(), changed();
        for (const std::string& name : devices)
            if (::ImGui::Selectable(name.c_str(), s_.sound_device == name)) s_.sound_device = name, changed();
        end_list();
    }
    const char* current = "English";
    for (const Language& l : kLanguages)
        if (l.value == s_.language) current = l.name;
    if (!e3_demo_ && begin_list("The game's language (from the next start)", current)) {
        for (const Language& l : kLanguages)
            if (::ImGui::Selectable(l.name, l.value == s_.language)) s_.language = l.value;
        end_list();
    }
    // The menu's own words, each language by its own name: who can't read the menu finds theirs.
    const auto& languages = qilin::text::kLanguages;
    const uint32_t mine = s_.menu_language <= languages.size() ? s_.menu_language : 0;
    if (begin_list("The menu's language", mine ? languages[mine - 1].name : "As the system")) {
        uint32_t wanted = mine;
        if (ImGui::Selectable("As the system", mine == 0)) wanted = 0;
        for (uint32_t k = 0; k < languages.size(); ++k)
            if (::ImGui::Selectable(languages[k].name, mine == k + 1)) wanted = k + 1;
        end_list();
        if (wanted != mine) qilin::text::choose_language(s_.menu_language = wanted), changed();
    }

    if (confirmed_button("This page back to the defaults", "Every setting on this page goes back to its default.", "Reset")) {
        platform::set_original_display(s_, false);
        platform::default_game(s_);
        changed();
    }

    saves_section();
    about_section();
}

// An earlier state of a save, put back at the next start (platform/earlier_saves.hpp).
void Menu::saves_section() {
    if (!earlier_listed_) earlier_ = platform::earlier_saves(folder_), restore_ = platform::restore_asked(folder_), mods_ = platform::mods_in(platform::mods_folder(folder_)), packed_mods_ = platform::archives_in(platform::mods_folder(folder_)), earlier_listed_ = true;
    ImGui::SeparatorText("Mods");
    for (platform::Mod& mod : mods_) {
        if (bool on = mod.on; ::ImGui::Checkbox(mod.name.c_str(), &on) && platform::switch_mod(mod, on)) mod.on = on;
        if (mod.on && platform::found_files().mod_does_nothing(mod.name)) warn("The disc has none of this mod's files: it changes nothing. Its folders must be named as the disc's.");
    }
    for (const std::string& name : packed_mods_) warn(name + " is an archive, which isn't read: unpack it into a folder of its own.");
    dim("(the folders in the data folder's mods; from the next start)");
#if !defined(QILIN_MENU_HANDHELD)
    folder_button("Open the mods folder", "mods");
    if (!folder_note_.empty()) warn(folder_note_);
#endif
    if (earlier_.empty() && !restore_) return;
    ImGui::SeparatorText("Saves");
    const auto label = [&](const platform::EarlierSave& at) { return (at.name.empty() ? at.folder : at.name) + ", as it was until " + at.when; };
    std::string shown = "The saves as they are";
    if (restore_) {
        const auto at = std::ranges::find(earlier_, *restore_);
        shown = label(at != earlier_.end() ? *at : *restore_);
    }
    if (begin_list("At the next start", shown.c_str())) {
        if (ImGui::Selectable("The saves as they are", !restore_)) platform::cancel_restore(folder_), restore_.reset(), about_note_.clear();
        for (size_t k = 0; k < earlier_.size(); ++k) {
            ImGui::PushID(int(k));
            if (ImGui::Selectable(label(earlier_[k]).c_str(), restore_ && *restore_ == earlier_[k])) {
                about_note_.clear();
                if (platform::ask_restore(folder_, earlier_[k])) restore_ = earlier_[k];
                else about_note_ = "This can't be kept for the next start: the data folder can't be written to.";
            }
            ImGui::PopID();
        }
        end_list();
    }
    if (restore_) ImGui::TextWrapped("Quit and start the game again. The save as it is now is kept too, and can be put back the same way.");
}

void Menu::about_section() {
    ImGui::SeparatorText("About");
#if defined(QILIN_MENU_HANDHELD)
    ImGui::TextWrapped("%s QilinRecomp %s: a static recompilation, the game's own code compiled for this device.",
                       game_title_.c_str(), QILIN_VERSION);
#else
    ImGui::TextWrapped("%s QilinRecomp %s: a static recompilation, the game's own code compiled for this computer.",
                       game_title_.c_str(), QILIN_VERSION);
#endif
    ImGui::TextWrapped("Graphics: Vulkan. Window, sound and input: SDL3 (zlib). Menu: Dear ImGui (MIT).");
    ImGui::TextWrapped("Settings file: %s", qilin::utf8_path(platform::settings_file(folder_)).c_str());
#if !defined(QILIN_MENU_HANDHELD)
    if (ImGui::Button("Open the data folder") && !SDL_OpenURL(folder_url(folder_).c_str())) about_note_ = "The system couldn't open the folder.";
    beside(button_width("Copy details for a report"));
#endif
    if (ImGui::Button("Copy details for a report")) {
        about_note_ = SDL_SetClipboardText(report().c_str()) ? "Copied: paste it into your report." : "The system refused the copy.";
    }
    if (!about_note_.empty()) warn(about_note_);
}

// The program, the computer and the settings that aren't the defaults. No
// names of folders or of the player's own devices.
std::string Menu::report() const {
    std::string text = game_title_ + " QilinRecomp " + QILIN_VERSION + "\nSystem: " + system_name() + "\n" +
                       computer_line(SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM()) + "\nGraphics: " + renderer_.device_name() + "\n";
    uint32_t w = 0, h = 0;
    window_.pixel_size(&w, &h);
    text += "Window: " + std::to_string(w) + "x" + std::to_string(h) + (window_.fullscreen() ? ", full screen, " : ", ") +
            std::to_string(int(window_.refresh_rate() + 0.5f)) + " Hz\nDrawn at: " + std::to_string(640 * renderer_.resolution_scale_x()) + "x" +
            std::to_string(480 * renderer_.resolution_scale_y()) + "\n";
    int count = 0;
    SDL_JoystickID* const ids = input_ ? SDL_GetGamepads(&count) : nullptr;
    for (int i = 0; ids && i < count; ++i)
        if (const int port = input_->port_of(ids[i]); port >= 0)
            text += controller_line(uint32_t(port), SDL_GetGamepadTypeForID(ids[i]), SDL_GetGamepadVendorForID(ids[i]), SDL_GetGamepadProductForID(ids[i])) + "\n";
    SDL_free(ids);
    for (uint32_t port = 0; port < direct_there_.size(); ++port)
        if (direct_there_[port]) text += "Controller " + std::to_string(port + 1) + ": through Windows' XInput\n";
    text += "Settings not at their defaults:\n";
    for (const std::string& line : platform::changed_settings(s_)) text += "  " + line + "\n";
    if (const auto on = std::ranges::count_if(mods_, [](const platform::Mod& m) { return m.on; })) text += "  mods = " + std::to_string(on) + "\n";
    return text;
}

// Joysticks SDL has no layout for, each with a button that gives it the usual one.
void Menu::unknown_pads() {
    if (!input_) return;
    for (const platform::Input::UnknownPad& pad : input_->unknown_pads()) {
        ImGui::PushID(int(pad.id));
        ImGui::BulletText("%s (its buttons aren't known)", pad.name.empty() ? "A controller" : pad.name.c_str());
        beside(button_width("Use it"));
        if (small_button("Use it"))
            note_ = input_->use_unknown(pad.id, folder_ / "gamecontrollerdb.txt") ? "It plays now. Put its buttons right below where they aren't where they belong." : "This controller can't be used.";
        ImGui::PopID();
    }
}

#if !defined(QILIN_MENU_HANDHELD)
void Menu::folder_button(const char* label, const char* folder) {
    if (!ImGui::Button(label)) return;
    std::error_code ec;
    const std::filesystem::path path = folder_ / folder;
    std::filesystem::create_directories(path, ec);
    folder_note_ = SDL_OpenURL(folder_url(path).c_str()) ? "" : "The system couldn't open the folder.";
}

// The window with the picture at a whole multiple of the game's lines: every one of them as high as the next.
void Menu::window_sizes() {
    if (window_.fullscreen() || platform::Window::in_game_mode()) return;
    int room_w = 0, room_h = 0, w = 0, h = 0;
    if (!window_.room(&room_w, &room_h)) return;
    uint32_t pixels_w = 0, pixels_h = 0;
    window_.pixel_size(&pixels_w, &pixels_h);
    if (SDL_Window* const window = window_.sdl(); window && !SDL_GetWindowSize(window, &w, &h)) return;
    const float density = h > 0 && pixels_h ? float(pixels_h) / float(h) : 1.0f;
    const float aspect = s_.aspect_w && s_.aspect_h ? float(s_.aspect_w) / float(s_.aspect_h) : window_.screen_aspect();
    const auto sizes = platform::whole_sizes(aspect, density, room_w, room_h);
    if (sizes.empty()) return;
    const auto size_text = [&](int lines, int width) { return std::to_string(int(float(width) * density + 0.5f)) + "x" + std::to_string(lines); };
    std::string shown = std::to_string(pixels_w) + "x" + std::to_string(pixels_h);
    if (begin_list("Window size", shown.c_str())) {
        for (size_t k = 0; k < sizes.size(); ++k) {
            const std::string name = std::to_string(k + 1) + "x, " + size_text(480 * int(k + 1), sizes[k].first);
            if (ImGui::Selectable(name.c_str(), name.ends_with(" " + shown))) window_.request_size(sizes[k].first, sizes[k].second);
        }
        end_list();
    }
}
#endif

void Menu::more_pad_views(std::vector<PadView>* to) const {
    using namespace platform;
    for (uint32_t port = 0; port < direct_.size(); ++port) {
        if (!direct_there_[port]) continue;
        const PadState& s = direct_[port];
        PadView v;
        v.name = "Controller " + std::to_string(port + 1);
        std::ranges::copy(s.thumbs, v.sticks.begin());
        v.triggers = {float(s.analog[kPadLeftTrigger]) / 255.0f, float(s.analog[kPadRightTrigger]) / 255.0f};
        const uint32_t pressed = pressed_controls(s);
        v.b = ((pressed >> kCtlB) & 1u) != 0;
        for (uint32_t c = 0; c < kControlCount; ++c)
            if (((pressed >> c) & 1u) && (c < kCtlLeftStickUp || c > kCtlRightStickRight)) v.pressed += (v.pressed.empty() ? "" : ", ") + qilin::text::say(pad_label(Control(c)));
        to->push_back(std::move(v));
    }
}
bool Menu::direct_pads_there() const { return std::ranges::any_of(direct_there_, [](bool there) { return there; }); }
void Menu::as_the_game_reads(int16_t* x, int16_t* y) const {
    platform::stick_dead_zone(x, y, s_.stick_deadzone);
    platform::stick_response(x, y, s_.stick_sensitivity);
}

#include "menu_more.inc"

}  // namespace qilin::ui
