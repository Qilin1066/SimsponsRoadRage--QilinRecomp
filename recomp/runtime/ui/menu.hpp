// The settings menu (Dear ImGui over the game's window), as ApbArcade--QilinRecomp and
// PunchOutWii--QilinRecomp have theirs: F1 or Esc, or Back and Start together on a
// controller, open it, and the game pauses under it. Its pages are the
// settings file's sections (platform/settings.hpp); closing it saves them.
// A hint names the keys for the first seconds of a run.
#pragma once

#include "low_battery.hpp"
#include "menu_shortcut.hpp"
#include "menu_touch.hpp"
#include "menu_preview_input.hpp"

#include "frame_times.hpp"
#include <array>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <cstdint>
#include <filesystem>
#include <functional>

#include "earlier_saves.hpp"
#include "mods.hpp"
#include "input.hpp"
#include "settings.hpp"
#include "touch_controls.hpp"

// A phone or tablet: the menu without what only a computer has (a window, screens to choose, F keys).
// Defined by hand too, to draw that menu in a test (menu_layout_test.cpp).
#if (defined(QILIN_IOS) || defined(__ANDROID__)) && !defined(QILIN_MENU_HANDHELD)
#define QILIN_MENU_HANDHELD 1
#endif

union SDL_Event;
struct ImDrawList;
struct ImFont;

namespace qilin::gfx {
class Renderer;
struct Overlay;
}
namespace qilin::platform {
class Window;
class Input;
}  // namespace qilin::platform

namespace qilin::ui {

class Menu {
public:
    // `apply` puts settings into effect (the renderer's picture, the sound's
    // volume, the controls); it's called whenever one changes. `input`, if
    // given, is where a controller SDL doesn't list (Windows' XInput, read
    // directly) is seen, so it opens and works the menu too.
    Menu(platform::Window& window, gfx::Renderer& renderer, platform::Settings& settings, std::filesystem::path folder,
         std::function<void(const platform::Settings&)> apply,
         std::string game_title = "The Simpsons: Road Rage", bool fixed_game_aspect = false, bool custom_hud = false,
         platform::Input* input = nullptr);
    ~Menu();
    Menu(const Menu&) = delete;
    Menu& operator=(const Menu&) = delete;

    bool ok() const { return ok_; }  // the menu can draw (a window that takes a UI)
    bool open() const { return open_; }
    // Closes the menu, saving its settings, as leaving it does (for the window closing while it's open).
    void close_and_save() { close(); }
    // What was changed so far, the menu staying open: a phone may end an app that isn't in front without a word.
    void keep() {
        if (open_) save();
    }
    bool quit_requested() const { return quit_; }

    // An event from the window, first: true if the menu takes it (the game
    // doesn't see keys and buttons while the menu is up).
    bool handle(const SDL_Event& e);
    // With the menu open, before tick: whether the picture is worth drawing
    // again now (nothing going on in the menu: four times a second).
    bool wants_frame();
    // Builds what's drawn over the next frame shown (the menu, or the hint),
    // or nothing.
    void tick();
    // A frame reached the screen, this long after the last (the counter's);
    // `details` are lines the counter shows under its numbers.
    void frame_shown(double ms, std::vector<std::string> details);
    // Frames between these two aren't counted (the menu's pause).
    void restart_frame_times() { frame_times_.clear(); }
    // F9 was pressed since the last call: a capture of the next frames is wanted.
    bool take_capture() { return std::exchange(capture_frames_, false); }
    // Reload (texture packs) was pressed since the last call: the load folder is read again.
    bool take_reload_textures() { return std::exchange(reload_textures_, false); }
    // The computer slept in the middle of the game: this menu opens, if
    // the player has asked for that.
    void computer_slept();
    // A renderer was made in a lost one's place (gfx::Renderer::renew). Before
    // it, on the lost device still: what the menu has there is given up, and
    // it draws nothing. After it, once the window has shown a frame: made
    // again; false where it can't be yet. Then said to the player, the game
    // paused as after the computer's sleep.
    void let_go();
    bool take_up();
    bool let_go_of() const { return gone_; }
    void card_back(bool another);
    void card_changed();  // (nothing failed: the window went to a screen another card shows)
    // A line shown bottom left for a few seconds (where the hint goes).
    void banner(std::string text);
    // For the preview's pictures of the pages: the page to open at, how far
    // down it is scrolled (0 to 1), and the screen's scale to lay it out for
    // in place of the window's own (0: that).
    void preview_view(int page, float scroll, float screen_scale) { select_page_ = page, preview_scroll_ = scroll, screen_scale_ = screen_scale; }
    // A phone or tablet: the controls on the screen come up as it is touched (or the preview's --phone).
    void phone();

private:
    friend struct MenuLayoutTest;
    qilin::MenuShortcut menu_shortcut_;
    LowBattery low_battery_;
    qilin::MenuPreviewInput preview_input_;
    mutable std::mutex shortcut_mutex_;  // menu_shortcut_: the window's events, and the game's look at a controller
    bool shortcut(uint32_t id, bool start, bool down, bool allowed);
    unsigned game_buttons(uint32_t id, unsigned physical);  // platform::Input::ChordFilter
    void toggle();
    void close();
    void save();  // the settings to the file (on a thread of its own), or why not in the log
    void saves_section();
    std::vector<platform::EarlierSave> earlier_;  // as listed when the page was opened
    std::optional<platform::EarlierSave> restore_;
    bool earlier_listed_ = false;
    std::vector<platform::Mod> mods_;  // listed with them
    std::vector<std::string> packed_mods_;
    std::string folder_note_;  // why a folder_button did nothing
    bool letters_ = false;     // the controller's A, B, X and Y count by their letters, as tick last saw it
    void about_section();
    std::string report() const;  // what "Copy details for a report" copies
#if !defined(QILIN_MENU_HANDHELD)
    void folder_button(const char* label, const char* folder);  // one in the data folder, made if it isn't there
    void window_sizes();
#endif
    void unknown_pads();
    std::string pause_why_;  // why the menu opened by itself, on its top line
    std::string about_note_;
    bool told_unread_ = false;
    // A button that asks first, in a popup saying `what`: true when it's confirmed.
    bool confirmed_button(const char* label, const char* what, const char* yes);
    void draw_menu();
    void draw_hint();
    void draw_frame_times();
    void controls_page();
    void touch_settings();
    // menu_more.inc:
    static constexpr int kMuteCapture = 1000;  // capture_ while the mute's key is awaited (past every control)
    void mute(bool off);
    bool mute_pressed(const SDL_Event& e) const;
    void mute_settings();
    void quick_choices();
    // A controller as the controls page shows it: its sticks (x, y positive up, left then right), its triggers from 0 to 1.
    struct PadView {
        std::string name, pressed;
        std::array<int16_t, 4> sticks{};
        std::array<float, 2> triggers{};
        int battery = -1;  // percent, -1: unknown or on a cable
        bool charging = false, b = false;  // b: held
    };
    void controller_view();
    void stop_trying() {  // however the menu is closed: the controllers are its own again
        if (trying_pads_) end_trying_ = true;
        trying_pads_ = false, try_b_from_ = 0;
    }
    void more_pad_views(std::vector<PadView>* to) const;  // those SDL doesn't list
    void as_the_game_reads(int16_t* x, int16_t* y) const;  // a stick with the settings' dead zone (and sensitivity)
    bool direct_pads_there() const;
    bool arrange(const SDL_Event& e);  // the controls on the screen being moved: an event of it
    void draw_arranging();
    void touch_more();
    platform::TouchLayout touch_layout_now(bool moved) const;
    bool arranging_ = false;        // ... over the game, in place of the menu
    int arranged_ = -1;             // the part held (platform::TouchPart), or -1
    float arranged_x_ = 0, arranged_y_ = 0;  // from the finger to its middle
    uint64_t arranging_finger_ = 0;
    uint32_t touch_felt_ = 0;       // the buttons on the screen that have had their tick (touch_feel)
    bool trying_pads_ = false;      // the controls page shows the sticks: the menu leaves the controllers alone meanwhile
    bool end_trying_ = false;       // ... to be closed as the page is drawn next
    uint64_t try_b_from_ = 0;       // since when B is held in it (0: it isn't)
    uint64_t used_at_ = 0, drawn_at_ = 0;  // wants_frame: when the menu was last used, and drawn
    uint64_t pad_quiet_from_ = 0;   // when pad_quiet_ began (0: it's off)
    void display_page();
    void aspect_combo();
    void game_page();
    void changed();
    void save_screenshot();  // the last frame shown, as the window shows it but without the menu
    void bind_pad(platform::Control bound);  // capture_ takes the controller's `bound` (a control taken by it swaps)
    // Controllers read through Windows' XInput directly (Input::direct_pad):
    // Back and Start, a press while the picture is looked at, or the input
    // being set, from what changed since the last look; direct_nav gives
    // ImGui their buttons and sticks, as SDL's backend does SDL's.
    void direct_pads();
    void direct_nav();
    bool direct_held() const;  // a direct controller has a button held, or a stick or trigger pushed

    // Fingers: the controller drawn on the screen (touch_controls.hpp), and
    // the menu itself (menu_touch.hpp).
    bool finger(const SDL_Event& e);
    void place_touch();             // the layout for the window as it is now
    float touch_unit() const;       // a 160th of an inch, in the window's units
    void menu_finger_input();       // the menu's finger to ImGui, before its frame
    void menu_finger_scroll();      // and what it scrolls, in it
    void draw_touch(ImDrawList* to, const platform::TouchLayout& l, bool whole) const;
    // The page's lists and the tables' buttons, larger where a finger works the menu (finger_menu_).
    bool small_button(const char* label);
    bool list(const char* label, int* value, const char* const names[], int count);
    bool begin_list(const char* label, const char* shown);
    void end_list();
    void finger_rows(bool begin) const;
    // What was last drawn while nothing but the controls was: the same again isn't.
    struct TouchPicture {
        platform::TouchLayout layout;
        platform::TouchControls::Show show = platform::TouchControls::Show::None;
        platform::TouchControls::Stick left, right;
        uint32_t pressed = 0, opacity = 0;
        uint16_t pad = 0;
        bool operator==(const TouchPicture&) const = default;
    };
    platform::TouchControls touch_;
    ImFont* touch_font_ = nullptr;  // one that is sharp at any size (ImGui's own is made of pixels in a small window)
    TouchPicture touch_drawn_;
    qilin::MenuTouch menu_touch_;
    qilin::MenuTouch::Step menu_step_;
    unsigned scroll_window_ = 0;    // the ImGui window the finger scrolls (its id; 0: none yet)
#if defined(QILIN_MENU_HANDHELD)
    bool touch_device_ = true;
#else
    bool touch_device_ = false;
#endif
    bool touch_last_ = false;       // the player's last input was a finger's, not a controller's
    bool finger_menu_ = false;      // the menu was opened by one: laid out for fingers until it closes
    uint64_t touch_try_until_ = 0;  // the controls shown over the menu while their settings change

    platform::Input* input_ = nullptr;
    std::array<platform::PadState, 4> direct_{};  // each port's direct controller as last seen (all released: none)
    std::array<bool, 4> direct_there_{};

    bool start_drawing(const gfx::Overlay& o);  // ImGui's part on the renderer's device
    bool gone_ = false;                         // let_go: until take_up
    platform::Window& window_;
    gfx::Renderer& renderer_;
    platform::Settings& s_;
    std::filesystem::path folder_;
    std::function<void(const platform::Settings&)> apply_;
    std::string game_title_;
    bool fixed_game_aspect_ = false;  // aspect changes require a game restart; no Road Rage HUD controls
    bool custom_hud_ = false;
    bool e3_demo_ = false;            // Road Rage's E3 2001 demo: without what does nothing in it
    bool ok_ = false, sdl_backend_ = false, vulkan_backend_ = false;
    bool open_ = false, quit_ = false, close_asked_ = false, peek_ = false, drawing_ = false;
    // The window's full screen as last seen: what the player changes (F11,
    // Alt+Enter, macOS's green button) is kept, a --fullscreen start alone isn't.
    bool window_full_ = false;
    bool focus_next_ = false;  // focus the settings window at the next draw (each visit's first)
    bool textures_waiting_ = false;  // the last frame's overlay uploads ImGui's textures: the next waits for it
    uint64_t hint_until_ = 0;
    FrameTimes frame_times_;
    std::vector<std::string> frame_details_;
    int capture_ = -1;            // the control waiting for a key (or a controller's button), or -1
    bool capture_pad_ = false;    // capture_ waits for a controller's button, stick direction or trigger
    bool pad_quiet_ = false;      // the menu ignores the controllers until the button just bound is let go
    uint32_t axes_pushed_ = 0;    // bit 2a: axis a pushed past half way positive, 2a+1 negative
    uint64_t capture_until_ = 0;  // when waiting gives up
    std::string note_;
    uint32_t menu_size_ = 100;  // the size the menu is drawn at (Settings::menu_size)
    // What the last frame's menu was doing with the controller: a value being
    // changed or a list or popup up, so B and the shoulder buttons are its.
    bool nav_busy_ = false;
    int select_page_ = -1, page_ = 0;  // the page to turn to, and the one shown
    bool capture_frames_ = false;
    bool reload_textures_ = false;
    bool away_ = false, away_seen_ = false;  // the window without the focus, by its events and as tick last saw it
    bool pad_there_ = false;                 // controller 1 is connected, as tick last saw it
    bool screenshot_wanted_ = false;  // F12, or the display page's button
    std::string last_screenshot_;     // its file's name
    std::string screenshot_note_;     // what became of it, for the page
    float preview_scroll_ = -1, screen_scale_ = 0;  // preview_view's
    std::string banner_;
    uint64_t banner_until_ = 0;
};

}  // namespace qilin::ui
