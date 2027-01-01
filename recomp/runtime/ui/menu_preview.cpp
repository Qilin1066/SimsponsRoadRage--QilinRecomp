// qilin_menu_preview: the window, the renderer's present pass and the
// settings menu, with a test card where the game's picture will be. It is
// how the menu and the picture settings (scaling, smoothing, FSR, SMAA, the
// CRT look, vsync, full screen, the keys) are tried before the game runs,
// and it reads and writes the real settings file.
//
//   qilin_menu_preview [--data-dir DIR] [--frames N] [--open-menu] [--hidden] [--gpu N]
//                      [--size WxH] [--page 0-2] [--scroll 0-1] [--screen-scale S]
//                      [--press KEY,KEY,...] [--shot FILE.png] [--phone] [--touch FRAME:FINGER:X:Y,...] [--threaded]
//
// --frames N stops after N frames (for checks without a person);
// --open-menu opens the menu at start, as F1 would; --hidden never shows the
// window (ctest's run: drawn and presented all the same, nothing on screen,
// the focus left where it is). For pictures of the pages without a screen:
// --size is the window's, --page and --scroll what is open and how far down,
// --screen-scale a dense screen's (1.5: Windows' 150%), --press keys pressed
// one after another (SDL's names, "Alt+Return"; leave: another window takes the focus), --shot the last frame saved, menu and all.
// --phone: as on a phone or tablet, the controls on the screen come up when
// it is touched. --touch: fingers, as real events: from that frame (the menu
// is there from the first) finger 1, 2, ... is at X, Y (0 to 1 across the
// window), or FRAME:FINGER:up, or :cancel (the system took it), or FRAME:0:leave
// (the app goes to the background). What player 1's controller reads is then
// printed whenever it changes.
// --threaded: drawn on a thread of its own, as the game is, and gone on with
// after a lost graphics device.
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "command_line.hpp"
#include "file_worker.hpp"
#include "gfx.hpp"
#include "input.hpp"
#include "menu.hpp"
#include "path.hpp"
#include "settings.hpp"
#include "window.hpp"
#include "log.hpp"

using namespace qilin;

namespace {

constexpr uint32_t kWidth = 640, kHeight = 480;  // the console's frame

// The settings' picture, for the renderer (as the runtime applies them).
void apply(gfx::Renderer& r, platform::Input& input, const platform::Settings& s, float aspect) {
    gfx::Picture p = r.picture();
    p.scaling = gfx::Picture::Scaling(uint8_t(s.scaling));
    p.smooth = s.smooth;
    p.fsr = s.fsr;
    p.sharpness = float(s.sharpness) / 100.0f;
    p.smaa = s.smaa;
    p.fsr3 = s.fsr3 != platform::Settings::Fsr3::Off;
    p.fsr3_ratio = platform::fsr3_ratio(s.fsr3);
    p.fsr3_fg = p.fsr3 && s.fsr3_fg;
    p.look = gfx::Picture::Look(uint8_t(s.look));
    p.scanlines = float(s.scanlines) / 100.0f;
    p.mask = float(s.mask) / 100.0f;
    p.vsync = s.vsync;
    p.low_latency = s.low_latency;
    p.aspect = aspect;
    r.set_picture(p);
    r.set_anisotropy(s.anisotropy);
    input.set_keys(s.keys);
    // As the game applies them (d3d.cpp), so the preview's controller feels
    // the same: its button layout, rumble strength and stick dead zone too.
    input.set_pad(s.pad);
    input.set_rumble(s.rumble);
    input.set_rumble_strength(s.rumble_strength);
    input.set_stick_deadzone(s.stick_deadzone);
    input.set_stick_sensitivity(s.stick_sensitivity);
    input.set_trigger_deadzone(s.trigger_deadzone);
    input.set_keyboard_steering(s.keyboard_steering);
    input.set_tilt_steering(s.tilt_steering);
    input.set_second_keys(s.second_keys);
    input.set_gas_latch(uint32_t(s.gas_latch));
    input.set_keyboard_port(s.keyboard_player - 1);
}

// A test card: colour bars, a grey ramp, a border at the frame's edge and a
// bar that moves a pixel a frame (tearing and pacing show on it).
void draw_card(gfx::Renderer& r, uint64_t frame) {
    const float black[4] = {0, 0, 0, 1};
    r.clear(nullptr, 0, gfx::kClearColor | gfx::kClearDepth | gfx::kClearStencil, black, 1.0f, 0);
    auto fill = [&](int32_t x, int32_t y, uint32_t w, uint32_t h, float red, float green, float blue) {
        const gfx::Rect rect{x, y, w, h};
        const float c[4] = {red, green, blue, 1};
        r.clear(&rect, 1, gfx::kClearColor, c, 1.0f, 0);
    };
    fill(0, 0, kWidth, kHeight, 1, 1, 1);
    fill(2, 2, kWidth - 4, kHeight - 4, 0.08f, 0.08f, 0.10f);
    static const float kBars[7][3] = {{1, 1, 1}, {1, 1, 0}, {0, 1, 1}, {0, 1, 0}, {1, 0, 1}, {1, 0, 0}, {0, 0, 1}};
    for (int k = 0; k < 7; ++k) fill(40 + 80 * k, 60, 80, 200, kBars[k][0] * 0.75f, kBars[k][1] * 0.75f, kBars[k][2] * 0.75f);
    for (int k = 0; k < 16; ++k) fill(40 + 35 * k, 280, 35, 60, float(k) / 15.0f, float(k) / 15.0f, float(k) / 15.0f);
    for (int k = 0; k < 280; k += 2) fill(40 + k, 360, 1, 40, 1, 1, 1);  // single-pixel lines: scaling and smoothing show here
    fill(int32_t(40 + frame % 560), 420, 8, 20, 1, 0.6f, 0.8f);
}

}  // namespace

int main(int argc, char** argv) {
    // On Windows the arguments as UTF-16 made UTF-8 (a data folder outside
    // the code page), as qilin_run reads them.
    const qilin::CommandLine command_line(argc, argv);
    argc = command_line.count();
    argv = command_line.values();
    std::filesystem::path folder = platform::default_data_folder();
    long frames = -1;
    bool open_menu = false, hidden = false, phone = false, threaded = false;
    struct Touch {
        uint64_t frame = 0;
        int finger = 0;
        float x = 0, y = 0;
        std::string what;  // empty: at x, y
    };
    std::vector<Touch> touches;
    int gpu = -1, page = -1, width = 0, height = 0;
    float scroll = -1, screen_scale = 0;
    std::string shot;
    std::vector<std::string> presses;
    for (int k = 1; k < argc; ++k) {
        const std::string a = argv[k];
        if (a == "--data-dir" && k + 1 < argc) folder = qilin::native_path(argv[++k]);
        else if (a == "--frames" && k + 1 < argc) frames = std::atol(argv[++k]);
        else if (a == "--gpu" && k + 1 < argc) gpu = std::atoi(argv[++k]);
        else if (a == "--page" && k + 1 < argc) page = std::atoi(argv[++k]);
        else if (a == "--scroll" && k + 1 < argc) scroll = float(std::atof(argv[++k]));
        else if (a == "--screen-scale" && k + 1 < argc) screen_scale = float(std::atof(argv[++k]));
        else if (a == "--shot" && k + 1 < argc) shot = argv[++k];
        else if (a == "--size" && k + 1 < argc) {
            const std::string size = argv[++k];
            const size_t x = size.find('x');
            width = std::atoi(size.c_str()), height = x == std::string::npos ? 0 : std::atoi(size.c_str() + x + 1);
        } else if (a == "--press" && k + 1 < argc) {
            const std::string list = argv[++k];
            for (size_t at = 0; at <= list.size();) {
                const size_t end = std::min(list.find(',', at), list.size());
                presses.push_back(list.substr(at, end - at));
                at = end + 1;
            }
        } else if (a == "--touch" && k + 1 < argc) {
            const std::string list = argv[++k];
            for (size_t at = 0; at <= list.size();) {
                const size_t end = std::min(list.find(',', at), list.size());
                const std::string one = list.substr(at, end - at);
                Touch t;
                char what[8] = {};
                unsigned frame = 0;
                if (std::sscanf(one.c_str(), "%u:%d:%f:%f", &frame, &t.finger, &t.x, &t.y) != 4) {
                    if (std::sscanf(one.c_str(), "%u:%d:%7[a-z]", &frame, &t.finger, what) != 3) {
                        qilin::log_error("qilin_menu_preview: --touch can't read \"%s\"\n", one.c_str());
                        return 2;
                    }
                    t.what = what;
                }
                t.frame = frame;
                touches.push_back(std::move(t));
                at = end + 1;
            }
        } else if (a == "--phone") phone = true;
        else if (a == "--open-menu") open_menu = true;
        else if (a == "--hidden") hidden = true;
        else if (a == "--threaded") threaded = true;
        else {
            qilin::log_error("usage: qilin_menu_preview [--data-dir DIR] [--frames N] [--open-menu] [--hidden] [--gpu N]\n"
                                 "  [--size WxH] [--page 0-2] [--scroll 0-1] [--screen-scale S] [--press KEY,KEY,...] [--shot FILE.png]\n"
                                 "  [--phone] [--touch FRAME:FINGER:X:Y,...] [--threaded]\n");
            return 2;
        }
    }
    static platform::Settings settings = platform::load_settings(folder);
    qilin::log_out("qilin_menu_preview: settings in %s\n", qilin::utf8_path(platform::settings_file(folder)).c_str());

    const float aspect = platform::aspect_ratio(settings, platform::Window::main_screen_aspect());
    std::string why;
    std::unique_ptr<platform::Window> window = platform::Window::create(
        "The Simpsons: Road Rage", uint32_t(480.0f * (aspect > 0 ? aspect : 4.0f / 3.0f) + 0.5f), 480, settings.fullscreen, &why, hidden,
        folder / "window.txt");
    if (!window) {
        qilin::log_error("qilin_menu_preview: no window: %s\n", why.c_str());
        return 77;  // nothing to show it on: skipped, not failed
    }
    if (width > 0 && height > 0) {
        SDL_SetWindowSize(window->sdl(), width, height);
        SDL_SyncWindow(window->sdl());
    }
    platform::Input input;
    if (input.start()) input.add_mappings(folder / "gamecontrollerdb.txt");

    gfx::Config gc;
    gc.width = kWidth;
    gc.height = kHeight;
    gc.gpu = gpu;
    platform::Window* w = window.get();
    gc.surface.instance_extensions = w->vulkan_instance_extensions();
    gc.surface.loader = w->vulkan_loader();
    gc.surface.create = [w](void* instance, std::string* error) { return w->create_surface(instance, error); };
    gc.surface.size = [w](uint32_t* pw, uint32_t* ph) {
        if (w->minimized()) *pw = *ph = 0;
        else w->pixel_size(pw, ph);
    };
    std::unique_ptr<gfx::Renderer> renderer = gfx::Renderer::create(gc, &why);
    if (!renderer) {
        qilin::log_error("qilin_menu_preview: can't start the renderer: %s\n", why.c_str());
        return frames >= 0 ? 77 : 3;  // a check on a machine without Vulkan: skipped, not failed
    }
    if (threaded) renderer = gfx::make_threaded(std::move(renderer));
    qilin::log_out("qilin_menu_preview: %s\n", renderer->device_name().c_str());
    auto shape = [&] {
        const float a = platform::aspect_ratio(settings, window->screen_aspect());
        return a > 0 ? a : 4.0f / 3.0f;
    };
    apply(*renderer, input, settings, shape());

    std::unique_ptr<ui::Menu> menu;
    // A key's press or release, in this window's queue alone.
    const auto key_event = [&](std::string name, bool down) {
        const bool alt = name.starts_with("Alt+");
        if (alt) name.erase(0, 4);
        SDL_Event e;
        std::memset(&e, 0, sizeof e);
        if (name == "leave") {  // (the window's focus: lost, then back)
            e.type = down ? SDL_EVENT_WINDOW_FOCUS_LOST : SDL_EVENT_WINDOW_FOCUS_GAINED;
            e.window.windowID = SDL_GetWindowID(window->sdl());
            SDL_PushEvent(&e);
            return;
        }
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.scancode = SDL_GetScancodeFromName(name.c_str());
        e.key.key = SDL_GetKeyFromScancode(e.key.scancode, SDL_KMOD_NONE, false);
        e.key.down = down;
        e.key.mod = alt ? SDL_KMOD_LALT : SDL_KMOD_NONE;
        e.key.windowID = SDL_GetWindowID(window->sdl());
        SDL_PushEvent(&e);
    };
    std::vector<int> fingers_down;
    const auto touch_event = [&](const Touch& t) {
        SDL_Event e;
        std::memset(&e, 0, sizeof e);
        if (t.what == "leave") {  // (as SDL tells it: to the watchers, never through the queue)
            e.type = SDL_EVENT_DID_ENTER_BACKGROUND;
            SDL_PushEvent(&e);
            return;
        }
        const auto there = std::ranges::find(fingers_down, t.finger);
        const bool was = there != fingers_down.end();
        if (!t.what.empty()) {
            e.type = t.what == "cancel" ? SDL_EVENT_FINGER_CANCELED : SDL_EVENT_FINGER_UP;
            if (was) fingers_down.erase(there);
        } else {
            e.type = was ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_DOWN;
            if (!was) fingers_down.push_back(t.finger);
        }
        static float at_x[16] = {}, at_y[16] = {};
        const size_t n = size_t(t.finger) % 16;
        if (t.what.empty()) at_x[n] = t.x, at_y[n] = t.y;
        e.tfinger.touchID = 77;
        e.tfinger.fingerID = SDL_FingerID(t.finger);
        e.tfinger.x = at_x[n], e.tfinger.y = at_y[n];
        e.tfinger.pressure = 1;
        e.tfinger.windowID = SDL_GetWindowID(window->sdl());
        SDL_PushEvent(&e);
    };
    platform::PadState read{};
    read.connected = true;
    auto last = std::chrono::steady_clock::now();
    bool went_elsewhere = false;
    for (uint64_t frame = 0; frames < 0 || frame < uint64_t(frames); ++frame) {
        if (menu) window->pump(&input, [&](const SDL_Event& e) {
            // (--touch's leave as pushed, which no system does: only what the window makes of it, untimed, counts.)
            return e.type == SDL_EVENT_DID_ENTER_BACKGROUND && e.common.timestamp ? false : menu->handle(e);
        });
        else window->pump(&input);
        if (window->quit_requested() || (menu && menu->quit_requested())) {
            // The window closed with the menu up: its changes saved, as the game does (d3d.cpp), not lost.
            if (menu && menu->open()) menu->close_and_save();
            break;
        }
        // (From the tenth frame, one every six: pressed for three.)
        if (const uint64_t at = frame - 10; menu && frame >= 10 && at / 6 < presses.size() && at % 3 == 0)
            key_event(presses[size_t(at / 6)], at % 6 == 0);
        if (menu && !touches.empty()) {
            for (const Touch& t : touches)
                if (t.frame == frame) touch_event(t);
            // (What the frame before's fingers made.)
            if (const platform::PadState now = input.state(0); now != read) {
                read = now;
                qilin::log_out("pad at frame %llu: connected %d buttons %02x analog", static_cast<unsigned long long>(frame), int(now.connected), unsigned(now.buttons));
                for (const uint8_t v : now.analog) qilin::log_out(" %u", unsigned(v));
                qilin::log_out(" sticks %d %d %d %d\n", now.thumbs[0], now.thumbs[1], now.thumbs[2], now.thumbs[3]);
            }
        }
        // As the game (d3d.cpp, graphics_anew), but at once.
        if (renderer->lost()) {
            qilin::log_out("qilin_menu_preview: lost: %s\n", renderer->lost_why().c_str());
            if (menu) menu->let_go();
            const bool elsewhere = renderer->lost_elsewhere();
            went_elsewhere |= elsewhere;
            for (int tries = 1; !renderer->renew(elsewhere || tries > 3, &why); ++tries) {
                if (tries == 20) {
                    qilin::log_error("qilin_menu_preview: no graphics device again: %s\n", why.c_str());
                    return 6;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            apply(*renderer, input, settings, shape());
            qilin::log_out("qilin_menu_preview: drawing goes on with %s%s\n", renderer->device_name().c_str(),
                           elsewhere ? " (the window's new screen)" : "");
        }
        if (menu && menu->let_go_of()) (void)menu->take_up();
        draw_card(*renderer, frame);
        if (menu) menu->tick();
        renderer->present();
        if (!shot.empty() && frames > 0 && frame + 1 == uint64_t(frames)) {
            uint32_t pw = 0, ph = 0;
            window->pixel_size(&pw, &ph);
            if (!gfx::write_png(shot, renderer->read_presented(pw, ph, true))) {
                qilin::log_error("qilin_menu_preview: can't write %s\n", shot.c_str());
                return 5;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (menu && settings.performance_overlay)
            menu->frame_shown(std::chrono::duration<double, std::milli>(now - last).count(), {"the menu's preview: a test card, no game"});
        last = now;
        // The menu, once the window has shown a frame (it draws with the window's images).
        if (!menu) {
            auto m = std::make_unique<ui::Menu>(*window, *renderer, settings, folder,
                                                [&](const platform::Settings& s) { apply(*renderer, input, s, shape()); },
                                                "The Simpsons: Road Rage", false, false, &input);
            if (!m->ok()) {
                qilin::log_error("qilin_menu_preview: the menu can't draw on this window\n");
                return 4;
            }
            menu = std::move(m);
            menu->preview_view(page, scroll, screen_scale);
            if (phone) menu->phone();
            if (open_menu) key_event("F1", true);
        }
        if (!settings.vsync) std::this_thread::sleep_for(std::chrono::milliseconds(4));  // unpaced otherwise: this is a preview
    }
    renderer->flush();
    // What the tests ask for in the environment has happened, or they would pass without it.
    const auto asked = [](const char* name) { const char* const e = std::getenv(name); return e && std::atoi(e) > 0; };
    if (asked("QILIN_SURFACE_ELSEWHERE") && !went_elsewhere) return qilin::log_error("qilin_menu_preview: the window never went to another card's screen\n"), 8;
    if (asked("QILIN_SWITCH_WINDOW") && window->switched_for_test() < 10)
        return qilin::log_error("qilin_menu_preview: full screen switched %d times\n", window->switched_for_test()), 8;
    if (const uint32_t wrong = renderer->validation_errors()) {
        qilin::log_error("qilin_menu_preview: %u errors the validation layer told\n", wrong);
        return 7;
    }
    if (menu && !touches.empty()) {
        platform::file_writes().wait();  // (the menu saves on a thread of its own: read before it had, this failed now and then)
        static const char* const kShown[] = {"auto", "always", "off"};
        qilin::log_out("qilin_menu_preview: controls on the screen: %s; the menu is %s\n", kShown[size_t(platform::load_settings(folder).touch)],
                    menu->open() ? "open" : "shut");
    }
    qilin::log_out("qilin_menu_preview: closed\n");
    return 0;
}
