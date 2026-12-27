// A phone's own motor, for the game's rumble while no controller is connected,
// and a short tick under each button pressed on the screen. Android's, through
// SDL; elsewhere nothing happens.
#pragma once

#include <cstdint>

#if defined(__ANDROID__)
#include <SDL3/SDL.h>
#endif

namespace qilin::platform {

class PhoneMotor {
public:
#if defined(__ANDROID__)
    // The strength wanted from now on (0: rest).
    void set(uint16_t level) {
        if (level == level_) return;
        level_ = level;
        play_on(SDL_GetTicks());
    }
    // Every frame or so: the system plays a rumble of a set length, asked for
    // again a little before it ends.
    void keep(uint64_t now) {
        if (level_ && now >= again_) play_on(now);
    }
    void tick() {
        if (!level_ && open()) SDL_PlayHapticRumble(motor_, 0.35f, 15);
    }

private:
    void play_on(uint64_t now) {
        if (!open()) return;
        if (!level_) {
            SDL_StopHapticRumble(motor_);
            return;
        }
        SDL_PlayHapticRumble(motor_, float(level_) / 65535.0f, 300);
        again_ = now + 200;
    }
    bool open() {
        if (asked_) return motor_ != nullptr;
        asked_ = true;
        if (!SDL_InitSubSystem(SDL_INIT_HAPTIC)) return false;
        int count = 0;
        SDL_HapticID* const ids = SDL_GetHaptics(&count);
        for (int i = 0; ids && i < count && !motor_; ++i) {
            motor_ = SDL_OpenHaptic(ids[i]);
            if (motor_ && !SDL_InitHapticRumble(motor_)) SDL_CloseHaptic(motor_), motor_ = nullptr;
        }
        SDL_free(ids);
        return motor_ != nullptr;
    }
    SDL_Haptic* motor_ = nullptr;  // (for as long as the program runs)
    bool asked_ = false;
    uint16_t level_ = 0;
    uint64_t again_ = 0;
#else
    void set(uint16_t) {}
    void keep(uint64_t) {}
    void tick() {}
#endif
};

}  // namespace qilin::platform
