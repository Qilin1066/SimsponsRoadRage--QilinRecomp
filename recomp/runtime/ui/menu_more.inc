// Parts of the settings menu that are the same in each project with this menu (a change to one goes to
// them all): the sound's mute, the picture and the delay in one choice, the controllers tried out, the
// controls on the screen put where the player wants them, and how often the open menu is drawn.
// Included by menu.cpp, in its namespace.

// ------------------------------------------------------------------ mute
// The volume stays as it is set: the sound comes back as loud as it was.
void Menu::mute(bool off) {
    s_.muted = off;
    changed();
    save();
    banner(off ? "Sound off" : "Sound on");
}

// The player's own key or button for it, in play (with the menu up they are the menu's).
bool Menu::mute_pressed(const SDL_Event& e) const {
    if (open_ || capture_ >= 0) return false;
    if (e.type == SDL_EVENT_KEY_DOWN)
        return !e.key.repeat && !s_.mute_key.empty() && e.key.scancode == SDL_GetScancodeFromName(s_.mute_key.c_str());
    // (A controller's buttons come while another program is played with it too.)
    if (e.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN || (input_ && !input_->focused())) return false;
    const MuteButton* const b = mute_button(std::string_view(s_.mute_button));
    return b && int(b->button) == int(e.gbutton.button);
}

void Menu::mute_settings() {
    if (ImGui::Checkbox("Mute", &s_.muted)) changed();
#if !defined(QILIN_MENU_HANDHELD)
    ImGui::PushID(kMuteCapture);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Mute with a key:");
    if (capture_ == kMuteCapture) {
        beside(ImGui::CalcTextSize("Press a key (Esc: cancel)").x);
        warn("Press a key (Esc: cancel)");
    } else {
        const std::string label = (s_.mute_key.empty() ? std::string("Choose") : key_label(s_.mute_key)) + "##key";
        beside(button_width(label.c_str()));
        if (ImGui::Button(label.c_str())) capture_ = kMuteCapture, capture_pad_ = false, capture_until_ = SDL_GetTicks() + 5000, note_.clear();
        if (!s_.mute_key.empty()) {
            beside(button_width("No key"));
            if (ImGui::Button("No key")) s_.mute_key.clear(), changed();
        }
    }
    ImGui::PopID();
#endif
    const MuteButton* const now = mute_button(std::string_view(s_.mute_button));
    if (begin_list("Mute with a controller button", now ? now->label : "No button")) {
        if (ImGui::Selectable("No button", !now)) s_.mute_button.clear(), changed();
        for (const MuteButton& b : kMuteButtons)
            if (ImGui::Selectable(b.label, now == &b)) s_.mute_button = b.name, changed();
        end_list();
    }
    if (now && (now->button == SDL_GAMEPAD_BUTTON_LEFT_STICK || now->button == SDL_GAMEPAD_BUTTON_RIGHT_STICK)) dim("(the game sees this button too)");
}

// ------------------------------------------------------- one choice for several
void Menu::quick_choices() {
    using platform::Quality;
    ImGui::SeparatorText("Quick choices");
    constexpr std::pair<const char*, Quality> kEach[] = {{"Light", Quality::Light}, {"Balanced", Quality::Balanced}, {"Best", Quality::Best}};
    bool first = true;
    for (const auto& [name, quality] : kEach) {
        if (!std::exchange(first, false)) beside(box_width(name));
        if (ImGui::RadioButton(name, platform::has_quality(s_, quality))) platform::choose_quality(s_, quality), changed();
    }
    dim("(resolution, edges and textures at once. Light: for a slow graphics card or a long battery; Best: for a fast one)");
    ImGui::BeginDisabled(platform::has_least_delay(s_));
    if (ImGui::Button("Least delay")) platform::choose_least_delay(s_), changed();
    ImGui::EndDisabled();
    dim_beside("(from a button to the screen: vsync and made frames off; the picture may tear)");
}

// ------------------------------------------------------- the controllers tried
// Each controller's sticks and triggers as they are and as the game gets them, its buttons and its battery.
void Menu::controller_view() {
    std::vector<PadView> pads;
    int count = 0;
    SDL_JoystickID* const ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) {
        SDL_Gamepad* const g = SDL_GetGamepadFromID(ids[i]);
        if (!g) continue;
        PadView v;
        if (const char* name = SDL_GetGamepadName(g)) v.name = name;
        const auto axis = [&](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(g, a)); };
        const auto up = [](int y) { return int16_t(std::min(-y, 32767)); };  // (SDL's sticks are positive down)
        v.sticks = {int16_t(axis(SDL_GAMEPAD_AXIS_LEFTX)), up(axis(SDL_GAMEPAD_AXIS_LEFTY)), int16_t(axis(SDL_GAMEPAD_AXIS_RIGHTX)), up(axis(SDL_GAMEPAD_AXIS_RIGHTY))};
        v.triggers = {float(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) / 32767.0f, float(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) / 32767.0f};
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
            if (SDL_GetGamepadButton(g, SDL_GamepadButton(b)))
                if (const int control = pad_control(ids[i], b, s_.face_letters); control >= 0) v.pressed += (v.pressed.empty() ? "" : ", ") + qilin::text::say(pad_label(platform::Control(control)));
        v.b = SDL_GetGamepadButton(g, s_.face_letters && platform::letters_swapped(g) ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST);
        const SDL_PowerState power = SDL_GetGamepadPowerInfo(g, &v.battery);
        v.charging = power == SDL_POWERSTATE_CHARGING;
        if (power != SDL_POWERSTATE_ON_BATTERY && power != SDL_POWERSTATE_CHARGING && power != SDL_POWERSTATE_CHARGED) v.battery = -1;
        pads.push_back(std::move(v));
    }
    SDL_free(ids);
    more_pad_views(&pads);
    trying_pads_ = false;
    if (std::exchange(end_trying_, false)) ImGui::SetNextItemOpen(false);
    if (pads.empty() || !ImGui::CollapsingHeader("Try the controllers")) {
        try_b_from_ = 0;
        return;
    }
    trying_pads_ = true;
    // Every button can be tried, the menu's own too: B held for a second is the way out.
    if (const uint64_t now = SDL_GetTicks(); std::ranges::none_of(pads, &PadView::b)) try_b_from_ = 0;
    else if (!try_b_from_) try_b_from_ = now;
    else if (now - try_b_from_ >= 1000) end_trying_ = true, pad_quiet_ = true, try_b_from_ = 0;  // (still held: not the menu's too)
    const float line = ImGui::GetFontSize(), radius = line * 2.4f, gap = line;
    const ImU32 edge = IM_COL32(200, 200, 200, 255), grey = IM_COL32(150, 150, 150, 255), yellow = IM_COL32(255, 217, 102, 255);
    for (const PadView& v : pads) {
        if (v.battery < 0) ::ImGui::TextUnformatted(v.name.c_str());
        else if (v.charging) ImGui::Text("%s, battery %d%%, charging", v.name.c_str(), v.battery);
        else ImGui::Text("%s, battery %d%%", v.name.c_str(), v.battery);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        for (size_t k = 0; k < 2; ++k) {
            const ImVec2 c(at.x + radius + float(k) * (radius * 2 + gap), at.y + radius);
            int16_t x = v.sticks[2 * k], y = v.sticks[2 * k + 1];
            const auto place = [&](int16_t px, int16_t py) {
                const float fx = float(px) / 32767.0f, fy = float(py) / 32767.0f, length = std::max(1.0f, std::sqrt(fx * fx + fy * fy));  // (kept in the circle)
                return ImVec2(c.x + fx / length * radius, c.y - fy / length * radius);
            };
            dl->AddCircle(c, radius, edge);
            if (s_.stick_deadzone) dl->AddCircleFilled(c, radius * float(s_.stick_deadzone) / 100.0f, IM_COL32(120, 60, 60, 160));
            // (A ring and a dot: the two colours alone aren't told apart by everyone.)
            dl->AddCircle(place(x, y), line * 0.35f, grey, 0, line * 0.12f);
            as_the_game_reads(&x, &y);
            dl->AddCircleFilled(place(x, y), line * 0.25f, yellow);
        }
        for (size_t k = 0; k < 2; ++k) {
            const ImVec2 from(at.x + (radius * 2 + gap) * 2 + float(k) * line * 2, at.y), to(from.x + line, at.y + radius * 2);
            dl->AddRectFilled(ImVec2(from.x, to.y - (to.y - from.y) * std::clamp(v.triggers[k], 0.0f, 1.0f)), to, yellow);
            dl->AddRect(from, to, edge);
        }
        ImGui::Dummy(ImVec2((radius * 2 + gap) * 2 + line * 3, radius * 2));
        if (v.pressed.empty()) dim("Pressed: nothing");
        else ImGui::TextWrapped("Pressed: %s", v.pressed.c_str());
    }
    dim("(the menu doesn't follow a controller while this is open. Hold Pad B for a second to close it)");
    dim("(sticks: the ring as they are, the dot as the game gets them; the bars are the triggers)");
}

// ------------------------------------------------- the controls on the screen moved
// In place of the menu, over the dimmed game: a part follows the finger (or the mouse) that holds it.
bool Menu::arrange(const SDL_Event& e) {
    const auto done = [this] {
        arranging_ = false, arranged_ = -1;
        pad_quiet_ = true;  // (a controller's button that ended it isn't also the menu's)
        focus_next_ = true;
        save();
    };
    const auto at = [&](float x, float y, bool down, bool up) {
        using namespace platform;
        place_touch();
        if (down) {
            arranged_ = -1;
            if (const TouchSpot& cog = touch_.layout().at(TouchKey::Settings);
                std::fabs(x - cog.x) <= cog.w + 14 * touch_.layout().unit && std::fabs(y - cog.y) <= cog.h + 14 * touch_.layout().unit) return done();
            if (const auto part = touch_part_at(touch_.layout(), x, y)) {
                const TouchSpot s = touch_part(touch_.layout(), *part);
                arranged_ = int(*part), arranged_x_ = s.x - x, arranged_y_ = s.y - y;
            }
        } else if (arranged_ >= 0) {
            s_.touch_moved[size_t(arranged_)] = touch_moved_to(touch_layout_now(false), TouchPart(arranged_), x + arranged_x_, y + arranged_y_);
        }
        if (up) arranged_ = -1;
    };
    // (SDL gives a finger as the mouse too, and on phones the mouse as a finger.)
    if ((e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID) ||
        ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.which == SDL_TOUCH_MOUSEID)) return true;
    switch (e.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN: at(e.button.x, e.button.y, true, false); return true;
        case SDL_EVENT_MOUSE_MOTION: at(e.motion.x, e.motion.y, false, false); return true;
        case SDL_EVENT_MOUSE_BUTTON_UP: at(e.button.x, e.button.y, false, true); return false;  // (ImGui hears of every button let go)
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            // One finger at a time: a second would pull the part out from under the first.
            const uint64_t id = e.tfinger.fingerID;
            const bool down = e.type == SDL_EVENT_FINGER_DOWN, up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
            int width = 0, height = 0;
            if (!SDL_GetWindowSize(window_.sdl(), &width, &height) || (arranged_ >= 0 && id != arranging_finger_)) return true;
            if (down) arranging_finger_ = id;
            at(e.tfinger.x * float(width), e.tfinger.y * float(height), down, up);
            return true;
        }
        case SDL_EVENT_KEY_DOWN:
            if (!e.key.repeat) done();
            return true;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: done(); return true;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WILL_ENTER_BACKGROUND: arranged_ = -1; return false;
        default: return false;
    }
}

void Menu::draw_arranging() {
    place_touch();
    const ImGuiViewport* const vp = ImGui::GetMainViewport();
    ImDrawList* const dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y), IM_COL32(0, 0, 0, 120));
    draw_touch(dl, touch_.layout(), true);
    for (size_t k = 0; k < platform::kTouchParts; ++k) {
        const platform::TouchSpot s = platform::touch_part(touch_.layout(), platform::TouchPart(k));
        const float edge = 6 * touch_.layout().unit;
        dl->AddRect(ImVec2(s.x - s.w - edge, s.y - s.h - edge), ImVec2(s.x + s.w + edge, s.y + s.h + edge),
                    int(k) == arranged_ ? IM_COL32(255, 217, 102, 255) : IM_COL32(255, 255, 255, 110), edge, 2 * touch_.layout().unit);
    }
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    ImGui::Begin("##arranging", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushTextWrapPos(std::min(vp->WorkSize.x * 0.45f, 22 * ImGui::GetFontSize()));
    ImGui::TextUnformatted("Drag the buttons to where your thumbs are. The cog at the top, or any key, ends this.");
    ImGui::PopTextWrapPos();
    ImGui::End();
}

// Beside the sliders of touch_settings.
void Menu::touch_more() {
    if (ImGui::Button("Move the buttons")) {
        arranging_ = true, arranged_ = -1;
        touch_try_until_ = 0;
        menu_touch_.cancel();
    }
    if (s_.touch_moved != platform::TouchMoves{}) {
        beside(button_width("Put them back"));
        if (ImGui::Button("Put them back")) s_.touch_moved = {}, touch_try_until_ = SDL_GetTicks() + 1200, changed();
    }
#if defined(__ANDROID__)
    if (ImGui::Checkbox("The phone itself rumbles", &s_.phone_rumble)) changed();
    dim_beside("(while no controller is connected)");
    if (ImGui::Checkbox("Feel each press", &s_.touch_feel)) changed();
#endif
}

platform::TouchLayout Menu::touch_layout_now(bool moved) const {
    int width = 0, height = 0;
    if (!SDL_GetWindowSize(window_.sdl(), &width, &height) || width <= 0 || height <= 0) return touch_.layout();
    SDL_Rect safe{};
    if (!SDL_GetWindowSafeArea(window_.sdl(), &safe) || safe.w <= 0 || safe.h <= 0) safe = {0, 0, width, height};
    return platform::touch_layout({float(safe.x), float(safe.y), float(safe.w), float(safe.h)}, touch_unit(), s_.touch_size, s_.touch_left_handed,
                                  moved ? s_.touch_moved : platform::TouchMoves{});
}

// ------------------------------------------------------- how often it is drawn
// The open menu, on a game that stands still: as often as the screen shows
// pictures while something goes on in it, else four times a second.
bool Menu::wants_frame() {
    const uint64_t now = SDL_GetTicks();
    const bool busy = !drawn_at_ || now - used_at_ < 2000 || capture_ >= 0 || pad_quiet_ || close_asked_ || textures_waiting_ || screenshot_wanted_ ||
                      now < touch_try_until_ || direct_pads_there() || pad_held();
    if (!busy && now - drawn_at_ < 250) return false;
    drawn_at_ = std::max<uint64_t>(now, 1);
    return true;
}
