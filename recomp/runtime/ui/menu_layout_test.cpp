// The settings menu's pages drawn (nowhere: no window, no graphics card) in its five languages at a
// phone's, a tablet's and a computer's size: no row wider than the window, no window past the screen's
// edge or under a phone's cutout. A failure names the size, the language and the page. Built twice:
// qilin_menu_layout_phone_test has QILIN_MENU_HANDHELD, a phone's or tablet's pages.
#include "menu.cpp"

#include <cstring>
#include <functional>
#include <memory>

#include <imgui_internal.h>

// The window, as far as the menu asks it, in place of window.cpp's.
namespace qilin::platform {
std::unique_ptr<Window> Window::create(const std::string&, uint32_t, uint32_t, bool, std::string*, bool, const std::filesystem::path&) {
    return std::unique_ptr<Window>(new Window());
}
Window::~Window() = default;
void Window::pixel_size(uint32_t* width, uint32_t* height) const { *width = 1280, *height = 720; }
float Window::refresh_rate() const { return 60.0f; }
bool Window::fullscreen_keys(const SDL_Event&) { return false; }
std::vector<std::string> Window::screens(int* current) const { return *current = 0, std::vector<std::string>{"Dell Inc. AW3423DWF (DisplayPort)", "LG TV"}; }
void Window::request_screen(int) {}
bool Window::fullscreen() const { return false; }
bool Window::room(int* width, int* height) const { return *width = 2560, *height = 1400, true; }
float Window::screen_aspect() const { return 16.0f / 9.0f; }
void Window::request_fullscreen(bool) {}
bool Window::take_fullscreen_switch(bool*) { return false; }
}  // namespace qilin::platform

namespace qilin::ui {

// The renderer, as far as the menu asks it: names, and nothing to draw on.
class NoRenderer final : public gfx::Renderer {
public:
    const std::string& device_name() const override { return name_; }
    const std::vector<std::string>& cards() const override { return cards_; }
    const std::string& card_refused() const override { return refused_; }
    const gfx::Config& config() const override { return config_; }
    const gfx::Picture& picture() const override { return picture_; }
    uint32_t max_anisotropy() const override { return 16; }
    uint32_t resolution_scale_x() const override { return 2; }
    uint32_t resolution_scale_y() const override { return 2; }
    Refusals refusals() const override { return all_refused ? Refusals{Refusals::Why::Memory, Refusals::Why::Device, Refusals::Why::Memory, Refusals::Why::Device, 4, 4, Refusals::Why::Memory} : Refusals{}; }
    bool all_refused = false;

    void clear(const gfx::Rect*, uint32_t, uint32_t, const float[4], float, uint32_t) override {}
    void present_again() override {}
    bool acquire_early() override { return true; }
    uint64_t frames_presented() const override { return 0; }
    void set_picture(const gfx::Picture&) override {}
    void set_anisotropy(uint32_t) override {}
    bool overlay(gfx::Overlay&) const override { return false; }
    void set_overlay(std::function<void(void*)>) override {}
    uint32_t back_index() const override { return 0; }
    uint32_t front_index() const override { return 1; }
    void flush() override {}
    gfx::Image read_front_buffer() override { return {}; }
    gfx::Image read_back_buffer() override { return {}; }
    gfx::Image read_shown(uint32_t, uint32_t) override { return {}; }
    gfx::Image read_frame_buffer(uint32_t) override { return {}; }
    void write_frame_buffer(uint32_t, const gfx::Image&) override {}
    void write_frame_buffer_rect(uint32_t, uint32_t, uint32_t, const gfx::Image&) override {}
    void show_front() override {}
    void set_gamma_ramp(const uint8_t[3][256]) override {}
    uint32_t create_texture(const gfx::TextureData&) override { return 0; }
    bool takes_blocks() const override { return false; }
    bool wide_lines() const override { return false; }
    bool update_texture(uint32_t, const gfx::TextureData&) override { return false; }
    void destroy_texture(uint32_t) override {}
    bool arena_alloc(uint32_t, uint32_t*) override { return false; }
    float* arena_attribute(uint32_t, uint32_t) override { return nullptr; }
    void arena_free(uint32_t, uint32_t) override {}
    void draw(const gfx::DrawCmd&) override {}
    uint32_t create_render_target(uint32_t, uint32_t) override { return 0; }
    uint32_t create_depth_target(uint32_t, uint32_t) override { return 0; }
    void set_render_target(uint32_t, uint32_t) override {}
    bool pack_depth(uint32_t, uint32_t) override { return false; }
    bool packs_depth() const override { return false; }
    gfx::Image read_render_target(uint32_t) override { return {}; }
    void write_render_target(uint32_t, const gfx::Image&) override {}
    Counts counts() const override { return {}; }
    uint32_t validation_errors() const override { return 0; }
    Costs take_costs() override { return {}; }
    void set_resolution_scale(uint32_t, uint32_t) override {}
    void copy_back_to_front() override {}
    void present(bool, bool) override {}
    void rotate_packed_display() override {}
    bool supports_frame_buffers(uint32_t, uint32_t, uint32_t, bool) const override { return true; }
    FrameBufferStatus reconfigure_frame_buffers(uint32_t, uint32_t, uint32_t, bool, bool, bool) override { return FrameBufferStatus::Ready; }
    void finish() override {}
    bool busy() const override { return false; }
    bool begin_visibility_test() override { return false; }
    bool end_visibility_test(uint32_t) override { return false; }
    VisibilityStatus visibility_test_result(uint32_t, uint64_t&) override { return VisibilityStatus::Missing; }
    bool counts_visibility() const override { return false; }
    gfx::Image read_back_buffer_samples() override { return {}; }
    void write_back_buffer_samples(uint32_t, uint32_t, const gfx::Image&) override {}
    std::vector<uint32_t> vertex_shader(const gfx::vsh::Program&, uint32_t) override { return {}; }
    std::vector<uint32_t> fragment_shader(const gfx::nv2a::CombinerSetup&) override { return {}; }
    bool unpack_depth(uint32_t, uint32_t) override { return false; }
    bool copy_between_frame_buffers(uint32_t, uint32_t, std::span<const CopyRegion>) override { return false; }
    void copy_frame_to_target(uint32_t, uint32_t, std::span<const CopyRegion>, uint32_t, uint32_t) override {}

private:
    gfx::Config config_;
    gfx::Picture picture_;
    std::string name_ = "NVIDIA GeForce RTX 4070 SUPER", refused_ = "it isn't there";
    std::vector<std::string> cards_{name_, "AMD Radeon RX 9070 XT"};
};

struct Screen {
    const char* name;
    float w, h;  // what the system leaves free (a phone's cutout taken off)
    float dpi;
};

struct MenuLayoutTest {
    int failures = 0, drawn = 0;

    void run(const Screen& screen, unsigned language) {
        NoRenderer renderer;
        platform::Input input;
        std::string error;
        const auto window = platform::Window::create("", 0, 0, false, &error);
        platform::Settings settings;
        platform::default_controls(settings);
        settings.menu_language = language;
        Menu menu(*window, renderer, settings, "C:/Users/Player/Saved Games/roadrage", {}, "The Simpsons: Road Rage", false, true, &input);
#if defined(QILIN_MENU_HANDHELD)
        menu.finger_menu_ = true;  // (laid out for fingers)
#endif
        IMGUI_CHECKVERSION();
        ::ImGui::CreateContext();
        ImGuiIO& io = ::ImGui::GetIO();
        io.IniFilename = nullptr, io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(screen.w, screen.h);
        set_menu_scale(menu_scale(int(screen.w), int(screen.h), screen.dpi, 100), menu.finger_menu_);
        // A few frames (a window's size settles over two), then every window's.
        const auto page = [&](const char* name, const std::function<void()>& before, void (Menu::*draw)() = &Menu::draw_menu) {
            for (int frame = 0; frame < 6; ++frame) {
                io.DeltaTime = 1.0f / 60;
                ::ImGui::NewFrame();
                if (frame == 1 && before) before();
                (menu.*draw)();
                ::ImGui::Render();
                if (auto* textures = ::ImGui::GetDrawData()->Textures)
                    for (ImTextureData* t : *textures)
                        if (t->Status != ImTextureStatus_OK) t->SetTexID(ImTextureID(1)), t->SetStatus(t->Status == ImTextureStatus_WantDestroy ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
            }
            ++drawn;
            const auto fail = [&](const ImGuiWindow& w, const char* what, float is, float room) {
                std::printf("FAIL %s, %s, %s: %s %s (%.0f of %.0f)\n", screen.name, qilin::text::kLanguages[language - 1].name, name, w.Name, what, double(is), double(room));
                ++failures;
            };
            for (const ImGuiWindow* w : ::ImGui::GetCurrentContext()->Windows) {
                if (!w->Active || w->Hidden) continue;
                if (w->ContentSize.x > w->WorkRect.GetWidth() + 1) fail(*w, "has a row wider than it", w->ContentSize.x, w->WorkRect.GetWidth());
                if (w->Flags & ImGuiWindowFlags_ChildWindow || w->Size.x < 60) continue;
                if (w->Pos.x < -0.5f || w->Pos.x + w->Size.x > screen.w + 0.5f) fail(*w, "is past the screen's side", w->Pos.x + w->Size.x, screen.w);
                if (w->Pos.y < -0.5f || w->Pos.y + w->Size.y > screen.h + 0.5f) fail(*w, "is past the screen's top or foot", w->Pos.y + w->Size.y, screen.h);
            }
        };
        const auto tab = [](int index) {
            return [index] {
                auto& bars = ::ImGui::GetCurrentContext()->TabBars;
                for (int b = 0; b < bars.GetMapSize(); ++b)
                    if (auto* bar = bars.TryGetMapData(b); bar && index < bar->Tabs.Size) ::ImGui::TabBarQueueFocus(bar, &bar->Tabs[index]);
            };
        };
        // Pressed as by a click: `label` on the menu, or on page `index`.
        const auto press = [](const char* label) {
            return [label] { ::ImGui::ActivateItemByID(::ImGui::FindWindowByName("Settings")->GetID(qilin::widgets::named(label).c_str())); };
        };
        const auto press_on = [](int index, const char* label) {
            return [index, label] {
                // (A page is a window of its own in the menu, but in a very small one.)
                for (ImGuiWindow* w : ::ImGui::GetCurrentContext()->Windows)
                    if (w->WasActive && (w->Flags & ImGuiWindowFlags_ChildWindow) && w->ParentWindow && !std::strcmp(w->ParentWindow->Name, "Settings"))
                        return ::ImGui::ActivateItemByID(w->GetID(qilin::widgets::named(label).c_str()));
                auto& bars = ::ImGui::GetCurrentContext()->TabBars;
                for (int b = 0; b < bars.GetMapSize(); ++b)
                    if (auto* bar = bars.TryGetMapData(b); bar && index < bar->Tabs.Size)
                        ::ImGui::ActivateItemByID(ImHashStr(qilin::widgets::named(label).c_str(), 0, bar->Tabs[index].ID));
            };
        };
        const auto asked = [&](const char* what) {
            if (::ImGui::GetCurrentContext()->OpenPopupStack.Size != 1) std::printf("FAIL the question didn't open: %s\n", what), ++failures;
            else ::ImGui::ClosePopupToLevel(0, false);
        };
        menu.hint_until_ = SDL_GetTicks() + 60000;
        page("the hint", {}, &Menu::draw_hint);
        menu.banner("SAVE0.dat is being used by another program (a virus scanner, a cloud folder or a backup, say) and can't be read.\n"
                    "Your save is kept as it is. Close that program and start the game again.");
        page("a notice", {}, &Menu::draw_hint);
        page("frame times", {}, &Menu::draw_frame_times);
        menu.frame_shown(16.7, {});
        page("frame times, counted", {}, &Menu::draw_frame_times);
        menu.open_ = true;
        menu.pause_why_ = "The graphics card stopped and was started again: the game goes on where it was. If it happens often, update its driver.";
        page("Controls", tab(0));
        // A controller tried out: a virtual one, its stick pushed.
        (void)SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD, desc.naxes = SDL_GAMEPAD_AXIS_COUNT, desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "A controller with quite a long name of its own (Bluetooth)";
        const SDL_JoystickID virtual_pad = SDL_AttachVirtualJoystick(&desc);
        SDL_Gamepad* const tried = virtual_pad ? SDL_OpenGamepad(virtual_pad) : nullptr;
        if (!tried) std::printf("FAIL no virtual controller: %s\n", SDL_GetError()), ++failures;
        SDL_SetJoystickVirtualAxis(SDL_GetGamepadJoystick(tried), SDL_GAMEPAD_AXIS_LEFTX, 20000);
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_DPAD_RIGHT; ++b) SDL_SetJoystickVirtualButton(SDL_GetGamepadJoystick(tried), b, true);
        SDL_UpdateGamepads();
        page("Controls, a controller there", {});
        page("Controls, a controller tried", press_on(0, "Try the controllers"));
        if (!menu.trying_pads_) std::printf("FAIL the controllers' page didn't open\n"), ++failures;
        // However the menu is closed, the controllers are its own again.
        menu.stop_trying();
        if (menu.trying_pads_ || !menu.end_trying_) std::printf("FAIL the controllers' test outlived the menu\n"), ++failures;
        // Nothing going on: drawn four times a second only; an event draws at once. (A pushed stick is something going on.)
        SDL_CloseGamepad(tried);
        SDL_DetachVirtualJoystick(virtual_pad);
        menu.used_at_ = 0, menu.drawn_at_ = 0;
        const auto expect = [&](bool ok, const char* what) {
            if (!ok) std::printf("FAIL %s\n", what), ++failures;
        };
        const uint64_t started = SDL_GetTicks();
        if (started < 2500) SDL_Delay(Uint32(2500 - started));  // (SDL's clock past the time the menu counts as just used)
        expect(menu.wants_frame() && !menu.wants_frame(), "a menu at rest is drawn once, then not again at once");
        menu.used_at_ = SDL_GetTicks();
        expect(menu.wants_frame() && menu.wants_frame(), "a menu in use is drawn each time");
        // A joystick without a layout, and what a report says of the computer.
        {
            SDL_VirtualJoystickDesc plain = desc;
            plain.type = SDL_JOYSTICK_TYPE_UNKNOWN, plain.vendor_id = 0x1234, plain.product_id = 0x4321;
            const SDL_JoystickID joystick = SDL_AttachVirtualJoystick(&plain);
            platform::Input with;
            (void)with.start();
            expect(with.unknown_pads().size() == 1, "the joystick isn't told");
            menu.input_ = &with;
            page("Controls, an unknown joystick", {});
            menu.input_ = &input;
            SDL_DetachVirtualJoystick(joystick);
        }
        const std::string report = menu.report();
        expect(report.contains("Processor: ") && report.contains(" GB of memory\n") && report.contains("Drawn at: 1280x960\n") && !report.contains("Saved Games"), "the report's details");
        expect(windows_name(10, 22631) == "Windows 11 (build 22631)" && windows_name(10, 19045) == "Windows 10 (build 19045)", "a Windows' name");
        expect(release_name("NAME=x\nPRETTY_NAME=\"SteamOS 3\"\nID=steamos\n") == "SteamOS 3" && release_name("NAME=x").empty(), "a Linux's name");
        expect(controller_line(1, SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6) == "Controller 2: ps5 (054c:0ce6)", "a controller's line");
        {
            const auto* const places = qilin::text::button_words(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e);
            const auto* const letters = qilin::text::button_words(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, true);
            expect(places->faces[0][0] == 'B' && letters->faces[0][0] == 'A' && letters->faces[3][0] == 'Y', "a Switch controller's letters");
        }
        // The buttons on the screen moved with the mouse, over the game.
        menu.arranging_ = true;
        page("Controls, being moved", {}, &Menu::draw_arranging);
        menu.arranging_ = false;
        // The mute's key: awaited, given, and taken by a control later.
        settings.mute_key = "M";
        settings.touch = platform::Settings::Touch::Always, settings.keyboard_player = 2;
        page("Controls, on the screen", {});
        page("Controls, back to the defaults", press_on(0, "This page back to the defaults"));
        asked("the controls");
        settings.keys[1] = settings.keys[0] = {"Left Shift", "Keypad Enter", "Space", "Backspace", "Page Down"};
        menu.capture_ = 1, menu.capture_until_ = SDL_GetTicks() + 60000;
        menu.note_ = "Left Shift moved here from Right stick click.";
        page("Controls, a key awaited", {});
        menu.capture_pad_ = true;
        page("Controls, a button awaited", {});
        menu.capture_ = -1, menu.capture_pad_ = false, menu.note_.clear();
        page("Display", tab(1));
        platform::choose_quality(settings, platform::Quality::Light);
        platform::found_files().textures({.read = true, .used = 214, .misnamed = 0, .archives = {"Springfield in high resolution v1.0.zip"}});
        page("Display, light", {});
        platform::found_files().textures({.read = true, .used = 0, .misnamed = 3, .archives = {}});
        page("Display, no picture's name right", {});
        page("Display, back to the defaults", press_on(1, "This page back to the defaults"));
        asked("the display");
        settings.fsr = true, settings.fsr3 = platform::Settings::Fsr3::Balanced, settings.fsr3_fg = true;
        settings.look = platform::Settings::Look::Crt, settings.hud_placement = platform::Settings::HudPlacement::Custom;
        settings.frame_rate = platform::Settings::FrameRate::Limit, settings.resolution = 4;
        settings.graphics_card = "AMD Radeon RX 7900 XT";
        renderer.all_refused = true;
        page("Display, all chosen and refused", {});
        page("Display, the colours", press_on(1, "Colours"));
        settings.fsr3 = platform::Settings::Fsr3::Off, settings.smaa = true;
        page("Display, SMAA refused", {});
        set_original_display(settings, true);
        page("Display, the original", {});
        set_original_display(settings, false);
        menu.earlier_listed_ = true;
        page("Game", tab(2));
        menu.earlier_ = {{"SAVE0", "Barbie", 1, "2026-12-24 18:03"}, {"SAVE1", "", 2, "2026-12-23 21:15"}}, menu.earlier_listed_ = true;
        menu.restore_ = menu.earlier_[0];
        menu.mods_ = {{"A mod with quite a long name of its own, version 2.1", "mods/a", true}}, menu.packed_mods_ = {"Springfield in high resolution v1.0.zip"};
        platform::found_files().mod(menu.mods_[0].name, 3, 3);
        menu.about_note_ = "This can't be kept for the next start: the data folder can't be written to.";
        settings.sound_device = "Speakers (Realtek High Definition Audio)", settings.balance = -40;
        page("Game, with saves", {});
        page("Game, back to the defaults", press_on(2, "This page back to the defaults"));
        asked("the game");
        page("Quit?", press("Quit the game"));
        asked("quit");
        ::ImGui::DestroyContext();
    }

    // The menu, just opened, and its question answer the first press of a key or of a controller's button, the question
    // with its first answer, whatever opened it and whatever the mouse did before; what was held as the menu came up
    // presses nothing.
    void first_press() {
        NoRenderer renderer;
        platform::Input input;
        std::string error;
        const auto window = platform::Window::create("", 0, 0, false, &error);
        platform::Settings settings;
        platform::default_controls(settings);
        settings.menu_language = 1;
        Menu menu(*window, renderer, settings, "C:/Users/Player/Saved Games/roadrage", {}, "The Simpsons: Road Rage", false, true, &input);
#if defined(QILIN_MENU_HANDHELD)
        menu.finger_menu_ = true;  // (laid out for fingers)
#endif
        IMGUI_CHECKVERSION();
        ::ImGui::CreateContext();
        ImGuiIO& io = ::ImGui::GetIO();
        io.IniFilename = nullptr, io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
        io.DisplaySize = ImVec2(1280, 800);
        set_menu_scale(menu_scale(1280, 800, 1.0f, 100), menu.finger_menu_);

        const ImGuiContext& g = *::ImGui::GetCurrentContext();
        const auto frames = [&](int count) {
            for (; count; --count) {
                io.DeltaTime = 1.0f / 60;
                ::ImGui::NewFrame();
                menu.draw_menu();
                ::ImGui::Render();
                if (auto* textures = ::ImGui::GetDrawData()->Textures)
                    for (ImTextureData* t : *textures)
                        if (t->Status != ImTextureStatus_OK) t->SetTexID(ImTextureID(1)), t->SetStatus(t->Status == ImTextureStatus_WantDestroy ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
            }
        };
        const auto tap = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true), frames(2);
            io.AddKeyEvent(key, false), frames(2);
        };
        const auto click = [&](float x, float y) {
            io.AddMousePosEvent(x, y), frames(2);
            io.AddMouseButtonEvent(0, true), frames(2);
            io.AddMouseButtonEvent(0, false), frames(2);
        };
        const auto visit = [&] {  // as tick() and close() begin and end one
            menu.close_asked_ = menu.quit_ = false;
            ::ImGui::SetWindowFocus(nullptr);
            io.ClearInputKeys(), io.ClearInputMouse();
            menu.focus_next_ = true;
        };
        const char* const kWays[] = {"the mouse", "the mouse, then moved", "the mouse, then clicked beside", "a key"};
        for (const ImGuiKey press : {ImGuiKey_Enter, ImGuiKey_GamepadFaceDown}) {
            const auto fail = [&](const char* where, const char* what) { std::printf("FAIL %s, %s: %s\n", where, ::ImGui::GetKeyName(press), what), ++failures; };
            for (int way = 0; way < 4; ++way) {
                visit(), frames(4);
                const ImGuiID quit = ::ImGui::FindWindowByName("Settings")->GetID(qilin::widgets::named("Quit the game").c_str());
                if (way == 3) {
                    for (int k = 0; k < 6 && g.NavId != quit; ++k) tap(k % 3 == 2 ? ImGuiKey_UpArrow : ImGuiKey_RightArrow);
                    if (g.NavId == quit) tap(ImGuiKey_Enter);
                } else {
                    bool found = false;  // (its place on the page's first lines)
                    for (float y = 14; y < 120 && !found; y += 14)
                        for (float x = 1270; x > 10 && !found; x -= 24) io.AddMousePosEvent(x, y), frames(1), found = g.HoveredId == quit;
                    click(io.MousePos.x, io.MousePos.y);
                }
                frames(3);
                if (g.OpenPopupStack.Size != 1) {
                    fail(kWays[way], "the question isn't there");
                    continue;
                }
                if (way == 1) io.AddMousePosEvent(300, 500), frames(2), io.AddMousePosEvent(320, 510), frames(2);
                if (way == 2) {
                    const ImGuiWindow& w = *g.OpenPopupStack[0].Window;
                    click(w.Pos.x + w.Size.x / 2, w.Pos.y + 4), click(5, 795);
                    if (!g.OpenPopupStack.Size && !menu.quit_) continue;  // (a click beside takes this question away: nothing was lost)
                }
                if (!g.NavCursorVisible) fail(kWays[way], "no answer is highlighted");
                tap(press);
                if (menu.quit_) fail(kWays[way], "the first press quits");
                if (g.OpenPopupStack.Size) fail(kWays[way], "the first press does nothing"), ::ImGui::ClosePopupToLevel(0, false);
            }
            click(640, 790);  // (no highlight, as a mouse leaves it)
            visit(), io.AddKeyEvent(press, true), frames(30);
            if (menu.close_asked_ || menu.quit_ || g.OpenPopupStack.Size) fail("held as the menu opens", "it presses something");
            io.AddKeyEvent(press, false), frames(2);
            if (!g.NavCursorVisible || !g.NavId) fail("the menu opened", "nothing is highlighted");
        }
        ++drawn;
    }
};

}  // namespace qilin::ui

int main() {
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");  // (no sound device is asked for)
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    using qilin::ui::Screen;
#if defined(QILIN_MENU_HANDHELD)
    // A 2400x1080 phone with its cutout at the left, a 4:3 tablet with its bar at the top, a small tablet.
    constexpr Screen kScreens[] = {{"phone", 2280, 1080, 2.75f}, {"tablet", 2048, 1488, 2.0f}, {"small tablet", 1280, 800, 1.33f}};
#else
    // The smallest window, a handheld computer, a large monitor at 150%.
    constexpr Screen kScreens[] = {{"640x480", 640, 480, 1.0f}, {"1280x800", 1280, 800, 1.0f}, {"4K", 3840, 2160, 1.5f}};
#endif
    qilin::ui::MenuLayoutTest test;
    for (const Screen& screen : kScreens)
        for (unsigned language = 1; language <= qilin::text::kLanguages.size(); ++language) test.run(screen, language);
    test.first_press();
    std::printf("%s: %d pages drawn\n", test.failures ? "FAILED" : "ok", test.drawn);
    return test.failures ? 1 : 0;
}
