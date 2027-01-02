// A controller whose letters are the other way round from the Xbox's (a
// Nintendo one's A is at the right, its X at the top): the game's A on its
// own A in place of the button below (Settings::face_letters).
#pragma once

#include <SDL3/SDL_gamepad.h>

namespace qilin::platform {

inline bool letters_swapped(SDL_Gamepad* pad) { return pad && SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_SOUTH) == SDL_GAMEPAD_BUTTON_LABEL_B; }

// The button with the letter the Xbox controller has at `b`, and the other way; any other button is itself.
constexpr SDL_GamepadButton by_letter(SDL_GamepadButton b) {
    switch (b) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return SDL_GAMEPAD_BUTTON_EAST;
        case SDL_GAMEPAD_BUTTON_EAST: return SDL_GAMEPAD_BUTTON_SOUTH;
        case SDL_GAMEPAD_BUTTON_WEST: return SDL_GAMEPAD_BUTTON_NORTH;
        case SDL_GAMEPAD_BUTTON_NORTH: return SDL_GAMEPAD_BUTTON_WEST;
        default: return b;
    }
}

}  // namespace qilin::platform
