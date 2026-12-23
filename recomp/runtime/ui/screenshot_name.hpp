// A screenshot's file name: the local time it was taken, so a folder of them
// sorts in order, with a number after it where that second has one already.
#pragma once

#include <cstdio>
#include <string>

namespace qilin {

// `taken` says whether a name is in use. Empty when there is none left.
template <class Taken>
std::string screenshot_name(int year, int month, int day, int hour, int minute, int second, const Taken& taken) {
    char time[64];
    std::snprintf(time, sizeof time, "%04d-%02d-%02d %02d-%02d-%02d", year, month, day, hour, minute, second);
    for (int n = 1; n < 1000; ++n) {
        std::string name = time + (n > 1 ? " (" + std::to_string(n) + ")" : std::string()) + ".png";
        if (!taken(name)) return name;
    }
    return {};
}

}  // namespace qilin
