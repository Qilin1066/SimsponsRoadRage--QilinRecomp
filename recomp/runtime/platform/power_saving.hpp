// Whether a phone or tablet should be spared: the player asked it to save its battery (the system's battery saver, the
// iPad's low power mode, or Android's battery mode for this game, GameActivity.java's savesPower), or it is too hot to go
// on as it is, and the system slows it down. False elsewhere. On the thread SDL's events are read on; every few seconds is
// enough.
#pragma once

#include <SDL3/SDL_power.h>

#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#include <android/thermal.h>
#include <jni.h>
#elif defined(QILIN_IOS)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace qilin::platform {

inline bool saves_power() {
#if defined(__ANDROID__)
    auto* const env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto* const activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return false;
    bool saves = false;
    jclass type = env->GetObjectClass(activity);
    if (const jmethodID asked = env->GetMethodID(type, "savesPower", "()Z")) saves = env->CallBooleanMethod(activity, asked) == JNI_TRUE;
    if (env->ExceptionCheck()) env->ExceptionClear(), saves = false;
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
    return saves;
#elif defined(QILIN_IOS)
    const auto type = objc_getClass("NSProcessInfo");
    const id info = type ? reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(reinterpret_cast<id>(type), sel_registerName("processInfo")) : id{};
    return info && reinterpret_cast<BOOL (*)(id, SEL)>(objc_msgSend)(info, sel_registerName("isLowPowerModeEnabled"));
#else
    return false;
#endif
}

// The system's word on the heat, by Android's numbers: 0 none, 1 light, 2 moderate, 3 severe and up.
inline int thermal_status() {
#if defined(__ANDROID__)
    static AThermalManager* const manager = AThermal_acquireManager();  // (for as long as the program runs)
    const int status = manager ? static_cast<int>(AThermal_getCurrentThermalStatus(manager)) : 0;
    return status > 0 ? status : 0;
#elif defined(QILIN_IOS)
    // NSProcessInfo's thermalState: 0 nominal, 1 fair, 2 serious, 3 critical.
    const auto type = objc_getClass("NSProcessInfo");
    const id info = type ? reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(reinterpret_cast<id>(type), sel_registerName("processInfo")) : id{};
    const long state = info ? reinterpret_cast<long (*)(id, SEL)>(objc_msgSend)(info, sel_registerName("thermalState")) : 0;
    return state <= 0 ? 0 : state == 1 ? 1 : static_cast<int>(state) + 1;
#else
    return 0;
#endif
}

// Hot from severe on, and no longer once it is back under moderate: a device
// at the edge doesn't change every few seconds.
constexpr bool hot_after(bool hot, int status) { return hot ? status >= 2 : status >= 3; }

// A computer on its battery, as the system tells it (false where it has none, or doesn't say).
inline bool on_battery() {
#if defined(__ANDROID__) || defined(QILIN_IOS)
    return false;
#else
    return SDL_GetPowerInfo(nullptr, nullptr) == SDL_POWERSTATE_ON_BATTERY;
#endif
}

// Whether the picture rate is held at 60: a device that spares itself, or a computer on its battery whose player asked for that.
constexpr bool spares_power(bool device, bool battery, bool asked) { return device || (battery && asked); }

}  // namespace qilin::platform
