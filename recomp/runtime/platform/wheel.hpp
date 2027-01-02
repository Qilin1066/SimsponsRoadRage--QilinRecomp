// A PC steering wheel as a pad (input.cpp). SDL lists a wheel (a Logitech,
// Thrustmaster, Fanatec... it knows by its maker's ids) as a joystick and
// deliberately gives it no gamepad layout, so without one it could not be
// played at all. Its layout is made here, from what the wheel has and where
// its axes rest when it is opened:
//
//   the wheel itself (axis 0)        the left stick's x, the whole way, no dead zone
//   the first pedal (gas)            the right trigger
//   the second pedal (brake)         the left trigger
//   buttons 0 to 3                   south, east, west, north (A, B, X, Y by position)
//   buttons 4 and 5 (the paddles)    the right and the left shoulder
//   buttons 8 and 9                  back and start
//   the first hat                    the D-pad
//
// A pedal rests at one end of its axis: one resting at the top is read the
// other way up. Pedals sharing one axis (the gas one way, the brake the
// other, resting in the middle) are its two halves. A wheel's inputs can be
// bound again in the settings like any pad's.
//
// No SDL here: platform_tests.cpp checks the layouts made.
#pragma once

#include <cstdint>
#include <iterator>
#include <span>
#include <string>

namespace qilin::platform {

// SDL's mapping line for a wheel: its GUID (as SDL_GUIDToString writes it), its
// name, how many axes, buttons and hats it has, and where each axis rests
// (SDL's -32768 to 32767; a missing value counts as the middle).
inline std::string wheel_mapping(const std::string& guid, const std::string& name, int axes, int buttons, int hats,
                                 std::span<const int16_t> rest) {
    std::string line = guid + ",";
    for (const char ch : name.empty() ? std::string("Steering wheel") : name)
        line += ch == ',' || ch == '\n' || ch == '\r' ? ' ' : ch;  // (a comma would end the name)
    line += ",";
    const auto resting = [&](int axis) { return axis < int(rest.size()) ? int(rest[size_t(axis)]) : 0; };
    if (axes > 0) line += "leftx:a0,";
    // The pedals: the axes after the wheel's that rest at an end, in order.
    int pedals[2] = {-1, -1}, found = 0;
    for (int axis = 1; axis < axes && found < 2; ++axis)
        if (resting(axis) > 16384 || resting(axis) < -16384) pedals[found++] = axis;
    const auto pedal = [&](int axis) {
        return std::string(resting(axis) > 0 ? "~a" : "a") + std::to_string(axis);  // (from its rest to the other end)
    };
    if (found > 0) line += "righttrigger:" + pedal(pedals[0]) + ",";
    if (found > 1) line += "lefttrigger:" + pedal(pedals[1]) + ",";
    if (found == 0 && axes > 1) line += "righttrigger:-a1,lefttrigger:+a1,";  // one axis, resting in the middle: both pedals
    static constexpr const char* kButtons[] = {"a", "b", "x", "y", "rightshoulder", "leftshoulder", nullptr, nullptr, "back", "start"};
    for (int b = 0; b < buttons && b < int(std::size(kButtons)); ++b)
        if (kButtons[b]) line += std::string(kButtons[b]) + ":b" + std::to_string(b) + ",";
    if (hats > 0) line += "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,";
    return line;
}

// The same for a joystick or controller SDL doesn't know, asked for by the
// player ("Use it" in the settings menu): the order most such controllers'
// buttons have, and every button given a place, so that the menu can put each
// where it belongs. Axes that rest at an end are triggers, the others the sticks.
inline std::string joystick_mapping(const std::string& guid, const std::string& name, int axes, int buttons, int hats, std::span<const int16_t> rest) {
    std::string line = guid + ",";
    for (const char ch : name.empty() ? std::string("Controller") : name) line += ch == ',' || ch == '\n' || ch == '\r' ? ' ' : ch;
    line += ",";
    static constexpr const char* kSticks[] = {"leftx", "lefty", "rightx", "righty"};
    static constexpr const char* kTriggers[] = {"lefttrigger", "righttrigger"};
    int sticks = 0, triggers = 0;
    for (int axis = 0; axis < axes; ++axis) {
        const int at = axis < int(rest.size()) ? int(rest[size_t(axis)]) : 0;
        if (axis > 1 && (at > 16384 || at < -16384)) {
            if (triggers < 2) line += std::string(kTriggers[triggers++]) + ":" + (at > 0 ? "~a" : "a") + std::to_string(axis) + ",";
        } else if (sticks < 4) {
            line += std::string(kSticks[sticks++]) + ":a" + std::to_string(axis) + ",";
        }
    }
    // (Buttons 6 and 7 are the triggers where no axis is.)
    const char* const kButtons[] = {"a", "b", "x", "y", "leftshoulder", "rightshoulder", triggers ? "back" : "lefttrigger", triggers ? "start" : "righttrigger",
                                    triggers ? "leftstick" : "back", triggers ? "rightstick" : "start", triggers ? "paddle1" : "leftstick",
                                    triggers ? "paddle2" : "rightstick", triggers ? "paddle3" : "paddle1", triggers ? "paddle4" : "paddle2"};
    for (int b = 0; b < buttons && b < int(std::size(kButtons)); ++b) line += std::string(kButtons[b]) + ":b" + std::to_string(b) + ",";
    if (hats > 0) line += "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,";
    return line;
}

}  // namespace qilin::platform
