// The controller's buttons that can mute the sound: the ones a game can spare.
// By SDL's own names in the settings file ("misc1", "paddle1").
#pragma once

#include <string_view>

#include <SDL3/SDL_gamepad.h>

namespace qilin::ui {

struct MuteButton {
    SDL_GamepadButton button;
    const char* name;   // the settings file's
    const char* label;  // the menu's
};
inline constexpr MuteButton kMuteButtons[] = {
    {SDL_GAMEPAD_BUTTON_MISC1, "misc1", "Share button"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "touchpad", "Touchpad"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "paddle1", "Paddle 1"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "paddle2", "Paddle 2"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "paddle3", "Paddle 3"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "paddle4", "Paddle 4"},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, "leftstick", "Left stick click"},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "rightstick", "Right stick click"},
};
inline const MuteButton* mute_button(int sdl_button) {
    for (const MuteButton& b : kMuteButtons)
        if (int(b.button) == sdl_button) return &b;
    return nullptr;
}
inline const MuteButton* mute_button(std::string_view name) {
    for (const MuteButton& b : kMuteButtons)
        if (name == b.name) return &b;
    return nullptr;
}

// The Share or Capture button saves a screenshot, as it does on its console,
// where nothing else was given to it (`taken`). A PS5's is its microphone's.
inline bool screenshot_button(int sdl_button, SDL_GamepadType pad, bool taken) {
    return sdl_button == SDL_GAMEPAD_BUTTON_MISC1 && !taken && pad != SDL_GAMEPAD_TYPE_PS5;
}

}  // namespace qilin::ui
