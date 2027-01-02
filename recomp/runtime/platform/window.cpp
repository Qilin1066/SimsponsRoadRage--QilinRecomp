#include "window.hpp"

#include "file_store.hpp"
#include "file_worker.hpp"
#include "input.hpp"
#include "log.hpp"
#include "power_saving.hpp"
#include "screen_rest.hpp"
#include "window_place.hpp"

#include <algorithm>
#include <cstring>
#include <atomic>
#include <limits>
#include <string>
#include <utility>
#include <SDL3/SDL.h>

#include <cstdio>
#define SDL_MAIN_HANDLED  // the runtime's own main() starts everything; SDL is told it's ready
#include <SDL3/SDL_main.h>
#if !defined(QILIN_IOS)
#include <SDL3/SDL_vulkan.h>
#if defined(__APPLE__)
#include <SDL3/SDL_metal.h>
#include <vulkan/vulkan_core.h>
#define VK_USE_PLATFORM_METAL_EXT 1
#include <vulkan/vulkan_metal.h>
#endif
#else
// iPadOS and iOS: a Metal window, its Vulkan surface made here from the
// layer of SDL's Metal view, with MoltenVK (linked in) as the Vulkan library.
// SDL's own Vulkan loading is never used: it would look for a library to
// load, and find volk's names first. This file includes Vulkan's types only
// (VK_NO_PROTOTYPES), not volk.h, whose pointers share MoltenVK's names.
#include <SDL3/SDL_metal.h>
#include <vulkan/vulkan_core.h>
#define VK_USE_PLATFORM_METAL_EXT 1
#include <vulkan/vulkan_metal.h>

#include <chrono>

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name);  // MoltenVK's
#endif

#include <cstdlib>

namespace qilin::platform {
namespace {

#if !defined(QILIN_IOS)
bool valid_window_size(uint32_t width, uint32_t height) {
    constexpr auto limit = uint32_t(std::numeric_limits<int>::max());
    return width > 0 && width <= limit && height > 0 && height <= limit;
}

// Scale to three quarters of the usable area each way, keeping the game's
// aspect ratio: a window, not nearly the whole screen (at 90% a 21:9 picture
// on a 3440x1440 screen opened at 2985x1289). F11 or the settings give full screen.
void fit_window_size(int& width, int& height, const SDL_Rect& usable) {
    if (usable.w <= 0 || usable.h <= 0) return;
    const double fit = std::min(double(usable.w) * 0.75 / width, double(usable.h) * 0.75 / height);
    width = std::max(1, int(width * fit));
    height = std::max(1, int(height * fit));
}

#if !defined(__ANDROID__)
// The usable part of every screen, the main one first.
std::vector<PlaceRect> usable_areas(std::vector<SDL_DisplayID>* which = nullptr) {
    std::vector<PlaceRect> areas;
    int n = 0;
    const SDL_DisplayID main = SDL_GetPrimaryDisplay();
    SDL_DisplayID* ids = SDL_GetDisplays(&n);
    if (!ids) return areas;
    std::stable_partition(ids, ids + n, [&](SDL_DisplayID id) { return id == main; });
    for (int i = 0; i < n; ++i)
        if (SDL_Rect r{}; SDL_GetDisplayUsableBounds(ids[i], &r) && r.w > 0 && r.h > 0) {
            areas.push_back({r.x, r.y, r.w, r.h});
            if (which) which->push_back(ids[i]);
        }
    SDL_free(ids);
    return areas;
}
#endif
#endif

bool for_window(const SDL_Event& event, SDL_WindowID window) {
    if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) return event.window.windowID == window;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: return event.key.windowID == window;
    case SDL_EVENT_TEXT_INPUT: return event.text.windowID == window;
    case SDL_EVENT_TEXT_EDITING: return event.edit.windowID == window;
    case SDL_EVENT_MOUSE_MOTION: return event.motion.windowID == window;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: return event.button.windowID == window;
    case SDL_EVENT_MOUSE_WHEEL: return event.wheel.windowID == window;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: return event.tfinger.windowID == window || !event.tfinger.windowID;
    default: return true;
    }
}

// A finger's press, which SDL also gives as the mouse's.
bool from_touch(const SDL_Event& e) {
    return (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID) ||
           ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.which == SDL_TOUCH_MOUSEID);
}

// The app went to the background since pump last looked. Only watchers are
// told; what a finger or key held must be let go all the same.
std::atomic<bool> g_left{false};
std::atomic<bool> g_low_memory{false};  // (take_low_memory: SDL gives this one to watchers alone, too)

bool g_sdl_video = false;

// SDL keeps display modes and the like until SDL_Quit, so it runs at exit
// however the process ends (the runtime stops with std::exit).
bool start_video(std::string* error) {
    if (g_sdl_video) return true;
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_APP_NAME, "The Simpsons: Road Rage");
#if defined(__ANDROID__)
    // A television's remote as a keyboard: its arrows and its middle button
    // (Enter) work the menus. As a controller, SDL's default, it took port 1,
    // and the player's own controller played as the second.
    SDL_SetHint(SDL_HINT_TV_REMOTE_AS_JOYSTICK, "0");
    // The system's Back opens the settings menu (menu.cpp): it ended the game's activity, the whole game.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    // Without it SDL lets a window that can be resized turn with the phone,
    // whatever the app's manifest says: held upright, the game was a strip
    // across the middle.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        if (error) *error = std::string("can't start SDL's video: ") + SDL_GetError();
        return false;
    }
    g_sdl_video = true;
    std::atexit([] { SDL_Quit(); });
    return true;
}

#if !defined(QILIN_IOS)
std::atomic<void (*)(bool)> g_away{nullptr};

// The app's coming and going, which SDL gives to watchers alone (they are
// never queued), from inside SDL_PollEvent.
bool SDLCALL on_away_event(void*, SDL_Event* e) {
    if (e->type == SDL_EVENT_LOW_MEMORY) g_low_memory.store(true);
    if (e->type != SDL_EVENT_DID_ENTER_BACKGROUND && e->type != SDL_EVENT_DID_ENTER_FOREGROUND) return true;
    const bool away = e->type == SDL_EVENT_DID_ENTER_BACKGROUND;
    if (away) g_left.store(true);
    qilin::log_out("qilin_run: the app is %s\n", away ? "in the background: the game is paused" : "in front again: the game goes on");
    std::fflush(stdout);
    if (const auto action = g_away.load()) action(away);
    return true;
}
#else
SDL_MetalView g_metal_view = nullptr;
std::atomic<bool> g_background{false}, g_parked{false};
std::atomic<void (*)()> g_park_pause{nullptr};

// Called by SDL as the system's callbacks arrive (on the main thread, from
// UIKit's app delegate), before the events are queued.
bool SDLCALL on_app_event(void*, SDL_Event* e) {
    switch (e->type) {
    case SDL_EVENT_LOW_MEMORY: g_low_memory.store(true); break;
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        g_left.store(true);
        if (!g_background.exchange(true)) {
            qilin::log_out("qilin_run: the app is in the background: the game is paused\n");
            std::fflush(stdout);
        }
        break;
    case SDL_EVENT_DID_ENTER_BACKGROUND: {
        // The game parks at its next frame (d3d.cpp); no GPU work after this
        // returns. A second at most: a game busy without drawing (loading)
        // parks at its next frame all the same.
        g_background.store(true);
        void (*const pause)() = g_park_pause.load();
        if (!pause) break;  // nothing draws yet
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!g_parked.load() && std::chrono::steady_clock::now() < until) pause();
        break;
    }
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        if (g_background.exchange(false)) {
            qilin::log_out("qilin_run: the app is in front again: the game goes on\n");
            std::fflush(stdout);
        }
        break;
    default: break;
    }
    return true;
}
#endif

}  // namespace

std::unique_ptr<Window> Window::create(const std::string& title, uint32_t width, uint32_t height, bool fullscreen,
                                       std::string* error, bool hidden, const std::filesystem::path& place_file) {
#if !defined(QILIN_IOS)
    if (!valid_window_size(width, height)) {
        if (error) *error = "invalid window dimensions";
        return nullptr;
    }
#endif
    if (!start_video(error)) return nullptr;
#if defined(QILIN_IOS)
    // The whole screen, always (the status bar hidden with it), at the
    // screen's own pixels; its surface from a Metal layer (create_surface).
    // The view is made here, on the main thread, as UIKit wants: the
    // renderer is made on the game's thread.
    (void)width, (void)height, (void)fullscreen, (void)hidden, (void)place_file;
    std::unique_ptr<Window> w(new Window);
    w->window_ = SDL_CreateWindow(title.c_str(), 0, 0, SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FULLSCREEN);
    if (!w->window_) {
        if (error) *error = std::string("can't open a window: ") + SDL_GetError();
        return nullptr;
    }
    g_metal_view = SDL_Metal_CreateView(w->window_);
    if (!g_metal_view) {
        if (error) *error = std::string("can't make a Metal view for the window: ") + SDL_GetError();
        return nullptr;
    }
    SDL_AddEventWatch(on_app_event, nullptr);
    return w;
#else
    // QILIN_HIDDEN_WINDOW=1 (the tests): the game itself, its window never shown.
    if (const char* const e = std::getenv("QILIN_HIDDEN_WINDOW"); e && *e == '1') hidden = true;
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN;  // borderless, at the desktop's mode
    if (hidden) flags = (flags & ~SDL_WINDOW_FULLSCREEN) | SDL_WINDOW_HIDDEN;
    int w0 = int(width), h0 = int(height);
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) fit_window_size(w0, h0, usable);
    std::unique_ptr<Window> w(new Window);
    int x0 = int(SDL_WINDOWPOS_UNDEFINED), y0 = x0;
#if defined(__ANDROID__)
    // The whole screen, always: without SDL's full screen (the setting is
    // off by default) Android's navigation bar lay over the game's picture.
    (void)place_file;
    if (!hidden) flags |= SDL_WINDOW_FULLSCREEN;
#else
    // Where the player left it (window_place.hpp), as far as the screens
    // there are now allow: it opened at the default size in the middle of
    // the main screen every time.
    if (!hidden && !place_file.empty()) {
        w->place_file_ = place_file;
        std::string text;
        std::error_code ec;
        const auto areas = usable_areas();
        if (std::filesystem::exists(place_file, ec) && read_file(place_file, text))
            if (const auto saved = parse_place(text); saved && !areas.empty()) {
                const PlaceRect r = fit_place(saved->rect, areas);
                x0 = r.x, y0 = r.y, w0 = r.w, h0 = r.h;
                if (saved->maximized && !fullscreen) flags |= SDL_WINDOW_MAXIMIZED;
                w->place_ = {r, saved->maximized};
                w->place_kept_ = true;
            }
        if (!w->place_kept_ && !areas.empty()) w->place_.rect = centred({0, 0, w0, h0}, areas[0]);  // where it opens by itself, about
    }
#endif
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title.c_str());
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, x0);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, y0);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, w0);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, h0);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, Sint64(flags));
    w->window_ = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    if (!w->window_) {
        if (error) *error = std::string("can't open a window: ") + SDL_GetError();
        return nullptr;
    }
#if defined(__APPLE__) && !defined(QILIN_IOS)
    // The Metal view the pictures are shown in is made here, on the first
    // thread: AppKit takes a window's views from no other, and the renderer
    // is made on the game's. Made there (SDL_Vulkan_CreateSurface makes one
    // itself), it never reached the screen: the window stayed black. SDL lets
    // go of the Vulkan library as it makes the view, so it is held once more.
    if (SDL_Vulkan_LoadLibrary(nullptr)) {
        w->vulkan_held_ = true;
        w->metal_view_ = SDL_Metal_CreateView(w->window_);
    }
    if (!w->metal_view_) {
        if (error) *error = std::string("can't make a Metal view for the window: ") + SDL_GetError();
        return nullptr;
    }
#endif
    SDL_SetWindowMinimumSize(w->window_, 160, 120);
    w->fullscreen_ = (SDL_GetWindowFlags(w->window_) & SDL_WINDOW_FULLSCREEN) != 0;
    w->hidden_ = hidden;
    SDL_AddEventWatch(on_away_event, nullptr);
    return w;
#endif
}

#if !defined(QILIN_IOS)
Window::~Window() {
    SDL_RemoveEventWatch(on_away_event, nullptr);
#if defined(__APPLE__) && !defined(QILIN_IOS)
    if (metal_view_) SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metal_view_));
#endif
    if (window_) SDL_DestroyWindow(window_);
#if defined(__APPLE__) && !defined(QILIN_IOS)
    if (vulkan_held_) SDL_Vulkan_UnloadLibrary();
#endif
}

void Window::set_away(void (*away)(bool)) { g_away.store(away); }

std::vector<const char*> Window::vulkan_instance_extensions() const {
    Uint32 n = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&n);
    return names ? std::vector<const char*>(names, names + n) : std::vector<const char*>{};
}

void* Window::vulkan_loader() const { return reinterpret_cast<void*>(SDL_Vulkan_GetVkGetInstanceProcAddr()); }

uint64_t Window::create_surface(void* instance, std::string* error) const {
#if defined(__APPLE__) && !defined(QILIN_IOS)
    // Any thread: the view is there already (create).
    const auto find = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    const auto make = find ? reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(find(static_cast<VkInstance>(instance), "vkCreateMetalSurfaceEXT")) : nullptr;
    VkMetalSurfaceCreateInfoEXT ci{};
    ci.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    ci.pLayer = static_cast<const CAMetalLayer*>(SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metal_view_)));
    VkSurfaceKHR surface{};
    const VkResult made = make && ci.pLayer ? make(static_cast<VkInstance>(instance), &ci, nullptr, &surface) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (made != VK_SUCCESS) {
        if (error) *error = "can't make a Vulkan surface for the window (vkCreateMetalSurfaceEXT: VkResult " + std::to_string(int(made)) + ")";
        return 0;
    }
    return uint64_t(surface);
#else
    VkSurfaceKHR surface{};
    if (!SDL_Vulkan_CreateSurface(window_, static_cast<VkInstance>(instance), nullptr, &surface)) {
        if (error) *error = std::string("can't make a Vulkan surface for the window: ") + SDL_GetError();
        return 0;
    }
    return uint64_t(surface);
#endif
}
#else
Window::~Window() {
    SDL_RemoveEventWatch(on_app_event, nullptr);
    if (g_metal_view) SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
    if (window_) SDL_DestroyWindow(window_);
}

std::vector<const char*> Window::vulkan_instance_extensions() const {
    return {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME};
}

// MoltenVK's own, linked in: the renderer gives it to volk (volkInitializeCustom).
void* Window::vulkan_loader() const { return reinterpret_cast<void*>(&vkGetInstanceProcAddr); }

uint64_t Window::create_surface(void* instance, std::string* error) const {
    const auto create = reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(
        vkGetInstanceProcAddr(static_cast<VkInstance>(instance), "vkCreateMetalSurfaceEXT"));
    VkMetalSurfaceCreateInfoEXT ci{};
    ci.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    ci.pLayer = static_cast<const CAMetalLayer*>(g_metal_view ? SDL_Metal_GetLayer(g_metal_view) : nullptr);
    if (!create || !ci.pLayer) {
        if (error) *error = std::string("can't make a Vulkan surface for the window: ") + (create ? "its Metal view has no layer" : "no vkCreateMetalSurfaceEXT");
        return 0;
    }
    VkSurfaceKHR surface{};
    if (const VkResult r = create(static_cast<VkInstance>(instance), &ci, nullptr, &surface); r != VK_SUCCESS) {
        if (error) *error = "can't make a Vulkan surface for the window (vkCreateMetalSurfaceEXT: VkResult " + std::to_string(int(r)) + ")";
        return 0;
    }
    return uint64_t(surface);
}

bool Window::in_background() const { return g_background.load(); }
void Window::set_parked(bool parked) { g_parked.store(parked); }
void Window::set_park_pause(void (*pause)()) { g_park_pause.store(pause); }
#endif

namespace {
float desktop_aspect(SDL_DisplayID display) {
    const SDL_DisplayMode* mode = display ? SDL_GetDesktopDisplayMode(display) : nullptr;
    return mode && mode->w > 0 && mode->h > 0 ? float(mode->w) / float(mode->h) : 0.0f;
}
}  // namespace

float Window::screen_aspect() const { return desktop_aspect(SDL_GetDisplayForWindow(window_)); }

float Window::refresh_rate() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    return mode && mode->refresh_rate > 0 ? mode->refresh_rate : 0.0f;
}

float Window::main_screen_aspect() {
    std::string error;
    return start_video(&error) ? desktop_aspect(SDL_GetPrimaryDisplay()) : 0.0f;
}

void Window::pixel_size(uint32_t* width, uint32_t* height) const {
    int w = 0, h = 0;
    if (!SDL_GetWindowSizeInPixels(window_, &w, &h)) w = h = 0;
    if (width) *width = uint32_t(std::max(w, 0));
    if (height) *height = uint32_t(std::max(h, 0));
}

#if !defined(QILIN_IOS)
bool Window::minimized() const { return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0; }

bool Window::fullscreen() const { return fullscreen_; }
// The mode full screen has: null, the desktop's own (borderless), but where
// that was asked for and the desktop's refresh isn't even for 60 frames a
// second, the fastest at the same size that is. (144 Hz shows them for two
// and three refreshes by turns, 120 Hz each for two.)
static const SDL_DisplayMode* full_mode(SDL_Window* window, bool even) {
    const SDL_DisplayID on = SDL_GetDisplayForWindow(window);
    const SDL_DisplayMode* const desktop = even ? SDL_GetDesktopDisplayMode(on) : nullptr;
    // (A refresh the system doesn't say isn't known to be uneven.)
    if (!desktop || !(desktop->refresh_rate > 0) || even_refresh(double(desktop->refresh_rate))) return nullptr;
    int n = 0;
    SDL_DisplayMode** const modes = SDL_GetFullscreenDisplayModes(on, &n);
    static SDL_DisplayMode chosen;
    bool found = false;
    for (int i = 0; modes && i < n; ++i)
        if (const SDL_DisplayMode& m = *modes[i]; m.w == desktop->w && m.h == desktop->h && m.pixel_density == desktop->pixel_density &&
                                                  even_refresh(double(m.refresh_rate)) && (!found || m.refresh_rate > chosen.refresh_rate))
            chosen = m, found = true;
    SDL_free(modes);
    if (found) qilin::log_out("qilin_run: full screen at %.2f Hz: the desktop's %.2f Hz isn't a multiple of 60\n", double(chosen.refresh_rate), double(desktop->refresh_rate));
    else qilin::log_out("qilin_run: the screen has no refresh rate at its size that is a multiple of 60 Hz: full screen stays at %.2f Hz\n", double(desktop->refresh_rate));
    return found ? &chosen : nullptr;
}
// Whether the system took it.
bool Window::take_full_mode() {
    mode_screen_ = SDL_GetDisplayForWindow(window_);
    return SDL_SetWindowFullscreenMode(window_, full_mode(window_, even_refresh_ && !in_game_mode()));
}
void Window::apply_fullscreen(bool on) {
#if defined(__ANDROID__)
    if (!on) return;  // (the whole screen, always: the navigation bar laid over the game windowed)
#endif
    if (in_game_mode()) return;
    if (on && !fullscreen()) take_full_mode();  // (refused: borderless, as without)
    if (on != fullscreen() && !SDL_SetWindowFullscreen(window_, on)) {
        qilin::log_out("qilin_run: can't switch full screen %s (SDL: %s)\n", on ? "on" : "off", SDL_GetError());
        std::fflush(stdout);
        return;
    }
    fullscreen_ = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    fullscreen_accepted_ = on ? FullscreenChange::Fullscreen : FullscreenChange::Windowed;
}
#else
// In the background the window shows nothing: the renderer presents nothing.
bool Window::minimized() const { return g_background.load(); }
bool Window::fullscreen() const { return true; }  // the whole screen, always
#endif

#if defined(QILIN_IOS) || defined(__ANDROID__)
std::vector<std::string> Window::screens(int* current) const { return *current = -1, std::vector<std::string>{}; }
bool Window::move_to_screen(int) { return false; }
#else
std::vector<std::string> Window::screens(int* current) const {
    std::vector<std::string> names;
    std::vector<SDL_DisplayID> ids;
    (void)usable_areas(&ids);
    *current = -1;
    const SDL_DisplayID on = SDL_GetDisplayForWindow(window_);
    for (size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == on) *current = int(i);
        const char* name = SDL_GetDisplayName(ids[i]);
        // (Numbered: two of the same model have the same name.)
        names.push_back(std::to_string(i + 1) + ": " + (name && *name ? name : "?"));
    }
    return names;
}
bool Window::move_to_screen(int index) {
    std::vector<SDL_DisplayID> ids;
    const auto areas = usable_areas(&ids);
    if (index < 0 || size_t(index) >= areas.size()) return false;
    if (ids[size_t(index)] == SDL_GetDisplayForWindow(window_)) return true;
    // Out of full screen (or maximised), over to the other screen, and back
    // into it there: each step is asked of the system, so waited for.
    const bool full = fullscreen();
    if (full) {
        if (!SDL_SetWindowFullscreen(window_, false)) return false;
        SDL_SyncWindow(window_);
    }
    // (Asked only now: on Windows SDL says nothing of it in full screen, maximises
    // the window again as that ends, and then doesn't move it: full screen went
    // to the other screen, but the window back to the first as that ended.)
    const bool maximized = (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) != 0;
    if (maximized) SDL_RestoreWindow(window_), SDL_SyncWindow(window_);
    PlaceRect r;
    SDL_GetWindowSize(window_, &r.w, &r.h);
    // (Its title bar on the screen: one as high as the screen had it above, out of reach.)
    int title = 0;
    if (!SDL_GetWindowBordersSize(window_, &title, nullptr, nullptr, nullptr)) title = 0;
    r = centred_below({0, 0, std::max(r.w, 1), std::max(r.h, 1)}, areas[size_t(index)], title);
    bool ok = SDL_SetWindowSize(window_, r.w, r.h);
    ok = SDL_SetWindowPosition(window_, r.x, r.y) && ok;
    SDL_SyncWindow(window_);
    if (maximized) SDL_MaximizeWindow(window_);
    if (full) take_full_mode(), ok = SDL_SetWindowFullscreen(window_, true) && ok;
    return ok;  // (Wayland places windows itself: refused there)
}
#endif
void Window::request_screen(int index) { screen_requested_ = index; }

bool Window::room(int* width, int* height) const {
#if defined(__ANDROID__) || defined(QILIN_IOS)
    return (void)width, (void)height, false;
#else
    SDL_Rect r{};
    if (!SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window_), &r)) return false;
    int top = 0, left = 0, bottom = 0, right = 0;
    (void)SDL_GetWindowBordersSize(window_, &top, &left, &bottom, &right);
    *width = r.w - left - right, *height = r.h - top - bottom;
    return *width > 0 && *height > 0;
#endif
}

#if !defined(__ANDROID__) && !defined(QILIN_IOS)
// Around the middle it has, kept on its screen.
void Window::apply_size(int width, int height) {
    if (fullscreen()) return;
    if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(window_), SDL_SyncWindow(window_);
    PlaceRect was;
    SDL_Rect r{};
    if (!SDL_GetWindowPosition(window_, &was.x, &was.y) || !SDL_GetWindowSize(window_, &was.w, &was.h) ||
        !SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window_), &r)) return;
    int top = 0;
    (void)SDL_GetWindowBordersSize(window_, &top, nullptr, nullptr, nullptr);
    const PlaceRect to = resized(was, width, height, {r.x, r.y + top, r.w, r.h - top});
    SDL_SetWindowSize(window_, to.w, to.h);
    SDL_SetWindowPosition(window_, to.x, to.y);
}
#endif

void Window::request_fullscreen(bool on) {
    fullscreen_requested_ = on ? FullscreenChange::Fullscreen : FullscreenChange::Windowed;
}

bool Window::take_low_memory() { return g_low_memory.exchange(false); }

bool Window::take_fullscreen_switch(bool* on) {
    const auto accepted = fullscreen_accepted_.exchange(FullscreenChange::None);
    if (accepted == FullscreenChange::None) return false;
    *on = accepted == FullscreenChange::Fullscreen;
    return true;
}

bool Window::fullscreen_keys(const SDL_Event& e) {
    return e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
           (e.key.key == SDLK_F11 || ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && (e.key.mod & SDL_KMOD_ALT)));
}

#if !defined(__ANDROID__) && !defined(QILIN_IOS)
// QILIN_SWITCH_WINDOW=N (the tests): full screen there and back, at every Nth
// look at the window's events. SDL only notes full screen for a hidden window,
// so that one takes what full screen comes to for its surface: the screen's
// whole size and no border, then its own again.
void Window::switch_for_test() {
    static const int every = [] {
        const char* const e = std::getenv("QILIN_SWITCH_WINDOW");
        return e ? std::atoi(e) : 0;
    }();
    static int looks = 0;
    static SDL_Rect own{};
    if (every <= 0 || ++looks % every != 0) return;
    const bool full = ++switches_for_test_ % 2 == 1;
    if (switches_for_test_ % 10 == 0) qilin::log_out("qilin_run: full screen switched %d times\n", switches_for_test_);
    if (!hidden_) return apply_fullscreen(full);
    if (full) SDL_GetWindowPosition(window_, &own.x, &own.y), SDL_GetWindowSize(window_, &own.w, &own.h);
    SDL_Rect to = own;
    if (full && !SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &to)) return;
    SDL_SetWindowBordered(window_, !full);
    SDL_SetWindowPosition(window_, to.x, to.y);
    SDL_SetWindowSize(window_, to.w, to.h);
}
#endif

void Window::hide() {
#if !defined(__ANDROID__) && !defined(QILIN_IOS)
    if (window_ && !hidden_) SDL_HideWindow(window_);
#endif
}

void Window::pump(Input* input, const std::function<bool(const SDL_Event&)>& hook) {
#if !defined(QILIN_IOS)
    fullscreen_ = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (const auto request = fullscreen_requested_.exchange(FullscreenChange::None); request != FullscreenChange::None)
        apply_fullscreen(request == FullscreenChange::Fullscreen);
#if !defined(__ANDROID__)
    switch_for_test();
    if (const bool even = even_requested_; std::exchange(even_refresh_, even) != even && fullscreen() && !hidden_ && !take_full_mode())
        qilin::log_out("qilin_run: can't change the screen's refresh rate (SDL: %s)\n", SDL_GetError());
    if (const int to = screen_requested_.exchange(-1); to >= 0 && !move_to_screen(to))
        qilin::log_out("qilin_run: the system didn't move the window to the other screen (SDL: %s)\n", SDL_GetError());
    // Full screen taken to another screen (the system's own keys do that): the
    // mode chosen was the first one's, and its refresh rate went along. Looked
    // at again once the window has stayed there for half a second.
    if (even_refresh_ && fullscreen() && !hidden_) {
        if (const SDL_DisplayID on = SDL_GetDisplayForWindow(window_); on != moved_screen_) moved_screen_ = on, moved_at_ = SDL_GetTicks();
        else if (on && on != mode_screen_ && SDL_GetTicks() - moved_at_ >= 500 && !take_full_mode())
            qilin::log_out("qilin_run: can't change the screen's refresh rate (SDL: %s)\n", SDL_GetError());
    }
#endif
#endif
    const SDL_WindowID window_id = SDL_GetWindowID(window_);
    // (The app left: said before any event of its coming back.)
    const auto tell_left = [&hook] {
        if (!g_left.exchange(false) || !hook) return;
        SDL_Event left{};
        left.type = SDL_EVENT_DID_ENTER_BACKGROUND;
        hook(left);
    };
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        tell_left();
        if (!for_window(e, window_id)) continue;
#if !defined(QILIN_IOS)
        if (e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN || e.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN)
            fullscreen_ = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
#endif
        // (A move of nothing comes with the window's own changes, a resize
        // or full screen switched, not the mouse's: the cursor showed again.)
        // Nor is a finger the mouse.
        if (!from_touch(e) && ((e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.xrel != 0 || e.motion.yrel != 0)) ||
                               e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL))
            cursor_.moved(SDL_GetTicks());
        if (input) input->on_event(e);  // controller changes and our window's focus
        const bool handled = hook && hook(e);
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            quit_ = true;
            continue;
        }
        if (handled) continue;
        switch (e.type) {
        // Sound devices coming and going, for the log (a stop in the sound
        // with one of these near it is the device's doing).
        case SDL_EVENT_AUDIO_DEVICE_ADDED:
        case SDL_EVENT_AUDIO_DEVICE_REMOVED:
        case SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED:
            if (!e.adevice.recording) {
                const char* name = SDL_GetAudioDeviceName(e.adevice.which);
                qilin::log_out("qilin_run: sound device %s: %s\n",
                            e.type == SDL_EVENT_AUDIO_DEVICE_ADDED     ? "added"
                            : e.type == SDL_EVENT_AUDIO_DEVICE_REMOVED ? "removed"
                                                                       : "format changed",
                            name ? name : "(unnamed)");
                std::fflush(stdout);
            }
            break;
#if !defined(QILIN_IOS)
        case SDL_EVENT_KEY_DOWN:
            if (fullscreen_keys(e))
                apply_fullscreen(!fullscreen());
            break;
#endif
        default: break;
        }
    }
    tell_left();
#if defined(__ANDROID__) || defined(QILIN_IOS)
    static uint64_t next_look = 0;
    if (const uint64_t now = SDL_GetTicks(); now >= next_look) {
        next_look = now + 5000;
        if (const bool was = hot_, hot = hot_after(was, thermal_status()); hot != was) hot_ = hot;
        saves_power_ = platform::saves_power();
    }
#endif
#if !defined(__ANDROID__) && !defined(QILIN_IOS)
    static uint64_t next_look = 0;
    if (const uint64_t now = SDL_GetTicks(); now >= next_look) next_look = now + 5000, on_battery_ = platform::on_battery();
    if (const uint64_t size = size_requested_.exchange(0)) apply_size(int(uint32_t(size)), int(size >> 32));
#endif
    // (SDL hides it only over this window.)
    // Kept while a button is held, and while another window has the focus.
    bool wanted = cursor_wanted_ || SDL_GetMouseState(nullptr, nullptr) != 0;
#if !defined(QILIN_IOS) && !defined(__ANDROID__)
    wanted |= !(SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS);
#endif
    if (const bool show = cursor_.visible(SDL_GetTicks(), wanted); show != cursor_shown_) {
        cursor_shown_ = show;
        if (show) SDL_ShowCursor();
        else SDL_HideCursor();
    }
    // Minimised, the game kept the screen lit and the computer awake for a
    // picture nobody saw (SDL holds the screen saver off while video runs).
    // As it did under the open menu, where the game waits (screen_rest.hpp).
    if (const bool sleep = screen_may_rest(waiting_) || minimized(); sleep != SDL_ScreenSaverEnabled()) sleep ? (void)SDL_EnableScreenSaver() : (void)SDL_DisableScreenSaver();
#if !defined(QILIN_IOS) && !defined(__ANDROID__)
    note_place();
    // A window opened behind another (Windows refuses the focus to a program
    // started while the player types elsewhere, as from the launcher) gets
    // no event saying so, and a controller played it all the same. Only
    // where the system always says who has the focus; it comes with an
    // event like any other.
    if (input && !hidden_ && !std::exchange(focus_checked_, true)) {
        const char* driver = SDL_GetCurrentVideoDriver();
        const bool tells = driver && (!std::strcmp(driver, "windows") || !std::strcmp(driver, "cocoa"));
        if (tells && !(SDL_GetWindowFlags(window_) & (SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_HIDDEN))) {
            SDL_Event lost{};
            lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            lost.window.windowID = window_id;
            input->on_event(lost);
        }
    }
#endif
}

#if !defined(QILIN_IOS) && !defined(__ANDROID__)
// The window's place, written half a second after the player last moved it
// (so a run that ends in any way has kept it), and only when it changed: a
// window left where it opened writes nothing. Maximised or full screen, the
// place it goes back to is kept, brought over to the screen it is on now.
void Window::note_place() {
    if (place_file_.empty()) return;
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window_);
    if (flags & SDL_WINDOW_MINIMIZED) return;
    WindowPlace now = place_;
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) {
        // (Full screen keeps what it was before: a window maximised then, or not.)
        if (!(flags & SDL_WINDOW_FULLSCREEN)) now.maximized = true;
        const SDL_DisplayID on = SDL_GetDisplayForWindow(window_);
        if (on != place_display_) {
            place_display_ = on;
            std::vector<SDL_DisplayID> ids;
            const auto areas = usable_areas(&ids);
            const int kept = screen_of(now.rect, areas);
            for (size_t i = 0; i < ids.size(); ++i)
                if (ids[i] == on && int(i) != kept && now.rect.w > 0 && now.rect.h > 0) now.rect = centred(now.rect, areas[i]);
        }
    } else {
        now.maximized = false;
        if (!SDL_GetWindowPosition(window_, &now.rect.x, &now.rect.y) || !SDL_GetWindowSize(window_, &now.rect.w, &now.rect.h)) return;
        place_display_ = 0;
    }
    const uint64_t t = SDL_GetTicks();
    if (seen_ != now) seen_ = now, seen_at_ = t;
    if (t - seen_at_ < 500 || place_ == now) return;
    place_ = now;
    // The first look with nothing kept is where the window opened by itself.
    const bool opened = !std::exchange(place_kept_, true) && !(flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED));
    // (On a thread of its own: this one shows the picture. Said once if it fails.)
    if (!opened)
        file_writes().post([file = place_file_, text = place_text(now)]() -> std::string {
            static bool failed = false;  // (the file thread's alone)
            if (!atomic_write(file, text) && !std::exchange(failed, true))
                qilin::log_out("qilin_run: the window's place can't be kept in the data folder: the next start opens it as before\n");
            return {};
        }, kWindowPlaceSlot);
}
#endif

}  // namespace qilin::platform
