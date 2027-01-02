// The game's window, through SDL3. It holds no Vulkan state: the renderer
// asks it for the instance extensions a surface needs, Vulkan's loader entry
// point (so the renderer and SDL load the same library) and the surface.
//
// SDL's events are pumped from the thread that created the window, which is
// the game's main thread: macOS takes events only on the process's first
// thread, and the runtime runs the game there.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "cursor_timer.hpp"
#include "window_place.hpp"

struct SDL_Window;
union SDL_Event;

namespace qilin::platform {

class Input;

class Window {
public:
    // A window for a picture of the given dimensions, scaled to fit the
    // main display, ready for a Vulkan surface. Returns null on failure.
    // `hidden`: never shown (nor focused), for checks run without a person:
    // it is drawn and presented to all the same. `place_file` (window.txt in
    // the data folder; empty: none): where the window was left, restored
    // as far as the screens there are now allow, and kept as it moves.
    // On Android the window is always the whole screen.
    static std::unique_ptr<Window> create(const std::string& title, uint32_t width, uint32_t height, bool fullscreen,
                                          std::string* error, bool hidden = false, const std::filesystem::path& place_file = {});
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    std::vector<const char*> vulkan_instance_extensions() const;  // what a surface needs, valid while the window lives
    void* vulkan_loader() const;                                   // PFN_vkGetInstanceProcAddr, as SDL loaded it
    uint64_t create_surface(void* instance, std::string* error) const;  // a VkSurfaceKHR, 0 on failure

    // The drawable area in pixels. Either output may be null.
    void pixel_size(uint32_t* width, uint32_t* height) const;
    bool minimized() const;
    // The game and its sound wait (its menu is open): the screen may go off (screen_rest.hpp). Any thread.
    void set_waiting(bool waiting) { waiting_ = waiting; }
    // The phone or tablet saves its battery (power_saving.hpp; looked at every five seconds). Any thread.
    bool saves_power() const { return saves_power_; }
    bool on_battery() const { return on_battery_; }  // a computer's (looked at as often; any thread)
    void hide();  // the end: gone from the screen at once, while saving goes on. The window's thread.
    // It is too hot to go on as it is (looked at as often). Any thread.
    bool hot() const { return hot_; }
    // The shape (width / height) of the desktop on the display the window is
    // on, or of the main display before there's a window; 0 if unknown.
    float screen_aspect() const;
    // The refresh rate of the screen the window is on, in Hz (0: not known).
    float refresh_rate() const;
    static float main_screen_aspect();

    // Dispatches this window's events and process-wide events to input
    // and then the hook. The hook can consume keys and buttons. Closing
    // this window or quitting the process always requests runtime shutdown.
    // On desktop, F11 and Alt+Enter toggle fullscreen.
    void pump(Input* input = nullptr, const std::function<bool(const SDL_Event&)>& hook = {});
    // The system said it is short of memory since the last call (Android, iPadOS; seen by pump).
    bool take_low_memory();
    // Steam's game mode (gamescope) shows every window over the whole screen, a smaller one enlarged and blurred, and only
    // pretends to change the screen's mode: there the settings' full screen is the desktop's alone, and left as it is.
    static bool in_game_mode() {
#if defined(__linux__) && !defined(__ANDROID__)
        const char* const desktop = std::getenv("XDG_CURRENT_DESKTOP");
        const char* const gamescope = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
        return (desktop && std::string_view(desktop) == "gamescope") || (gamescope && *gamescope);
#else
        return false;
#endif
    }
    bool fullscreen() const;
    void request_fullscreen(bool on);  // applied by pump() on the window's thread
    // The screens by name, the one the window is on in *current (-1: not
    // known); none where the window can't be moved (iPadOS, Android).
    std::vector<std::string> screens(int* current) const;
    // The largest picture the window can have on its screen with its borders, in the window's own units; false: not known.
    bool room(int* width, int* height) const;
    void request_size(int width, int height) { size_requested_ = uint64_t(uint32_t(height)) << 32 | uint32_t(width); }  // applied by pump()
    void request_screen(int index);  // by screens' order, applied by pump(); full screen stays full screen there
    // Full screen at a refresh that is a whole multiple of 60 Hz, where the
    // desktop's isn't and the screen has one at its size. Applied by pump().
    void request_even_refresh(bool on) { even_requested_ = on; }
    // A menu or shortcut switch was accepted since the last call. The
    // window may still be animating toward *on.
    bool take_fullscreen_switch(bool* on);
    // The settings menu is up: the mouse's cursor stays shown. Without it
    // pump() hides the cursor while the mouse is still (cursor_timer.hpp).
    void want_cursor(bool wanted) { cursor_wanted_ = wanted; }
    // F11, or Alt with either Enter: the keys that switch full screen.
    static bool fullscreen_keys(const SDL_Event& e);
    ::SDL_Window* sdl() const { return window_; }
    bool quit_requested() const { return quit_; }

#if defined(QILIN_IOS)
    // iPadOS allows no GPU work in the background: from SDL's "will enter
    // background" (the app no longer in front: Control Centre, a call, the
    // home screen) until "did enter foreground" this is true, and the game
    // parks (d3d.cpp). The system's callbacks reach SDL on the main thread
    // while the game draws on its own; "did enter background" waits (a
    // second at most) for the game to say it has parked, with set_parked,
    // calling `pause` between its looks: the drawing thread may need what
    // the main thread holds to get there (the guest's processor, d3d.cpp).
    // Until one is set nothing draws, and nothing is waited for.
    bool in_background() const;
    void set_parked(bool parked);
    void set_park_pause(void (*pause)());
#else
    // Android: called with true as the app goes to the background and false
    // as it comes back, on the thread that pumps. In between SDL holds that
    // thread inside pump (SDL_HINT_ANDROID_BLOCK_ON_PAUSE), and with it the
    // guest's processor, so the game stands still without parking. No
    // desktop sends these events.
    void set_away(void (*away)(bool));
#endif
    int switched_for_test() const { return switches_for_test_; }  // how often QILIN_SWITCH_WINDOW has

private:
    enum class FullscreenChange { None, Windowed, Fullscreen };
    Window() = default;
    void apply_fullscreen(bool on);  // window thread only
    bool move_to_screen(int index);  // the same
    void switch_for_test();
    int switches_for_test_ = 0;
    std::atomic<int> screen_requested_{-1};
    std::atomic<bool> even_requested_{false};
    bool take_full_mode();           // full screen's mode, chosen for the screen the window is on now
    uint32_t mode_screen_ = 0, moved_screen_ = 0;  // (SDL_DisplayID) the screen it was chosen for; the one the window was last seen on
    uint64_t moved_at_ = 0;
    bool even_refresh_ = false;      // as pump() last applied it
    ::SDL_Window* window_ = nullptr;
#if defined(__APPLE__) && !defined(QILIN_IOS)
    void* metal_view_ = nullptr;  // SDL's, made with the window
    bool vulkan_held_ = false;    // the Vulkan library, held past the view's making
#endif
    bool quit_ = false;
    std::atomic<bool> cursor_wanted_{false};
    CursorTimer cursor_;
    bool cursor_shown_ = true;
    bool hidden_ = false;         // made hidden (create's `hidden`): never focused
    bool focus_checked_ = false;  // pump's one look at whether it opened without the focus
    // The window's place (note_place), kept in place_file_.
    std::filesystem::path place_file_;
    WindowPlace place_, seen_;
    uint64_t seen_at_ = 0;
    uint32_t place_display_ = 0;  // (SDL_DisplayID) the screen a maximised or full-screen window's place was brought to
    bool place_kept_ = false;
    void note_place();
    std::atomic<bool> waiting_{false}, saves_power_{false}, hot_{false}, on_battery_{false};
    std::atomic<uint64_t> size_requested_{0};  // width, and height in the upper half
    void apply_size(int width, int height);    // the window's thread
    std::atomic<bool> fullscreen_{false};
    std::atomic<FullscreenChange> fullscreen_requested_{FullscreenChange::None};
    std::atomic<FullscreenChange> fullscreen_accepted_{FullscreenChange::None};
};

}  // namespace qilin::platform
