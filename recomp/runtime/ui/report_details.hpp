// The computer, for a report: what an error is looked for by, and nothing that
// names the player, a folder or a device of theirs.
#pragma once

#include <cstdio>
#include <cstdint>
#include <string>
#include <string_view>

#include <SDL3/SDL.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace qilin::ui {

// PRETTY_NAME of a Linux's os-release file, or nothing.
inline std::string release_name(std::string_view text) {
    constexpr std::string_view kKey = "PRETTY_NAME=";
    for (size_t at = 0; at < text.size();) {
        const size_t end = text.find('\n', at);
        std::string_view line = text.substr(at, end == std::string_view::npos ? end : end - at);
        if (line.starts_with(kKey)) {
            line.remove_prefix(kKey.size());
            while (!line.empty() && (line.back() == '\r' || line.back() == '"' || line.back() == '\'')) line.remove_suffix(1);
            if (!line.empty() && (line.front() == '"' || line.front() == '\'')) line.remove_prefix(1);
            return std::string(line);
        }
        if (end == std::string_view::npos) break;
        at = end + 1;
    }
    return {};
}

// A Windows by its build (11 calls itself 10.0 still).
inline std::string windows_name(uint32_t major, uint32_t build) {
    return "Windows " + (major == 10 ? std::string(build >= 22000 ? "11" : "10") : std::to_string(major)) + " (build " + std::to_string(build) + ")";
}

inline std::string system_name() {
#if defined(_WIN32)
    using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto get = ntdll ? reinterpret_cast<Version>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
    if (get && get(&v) == 0) return windows_name(v.dwMajorVersion, v.dwBuildNumber);
#elif defined(__linux__) && !defined(__ANDROID__)
    if (std::FILE* const f = std::fopen("/etc/os-release", "r")) {
        char text[4096];
        const size_t got = std::fread(text, 1, sizeof text, f);
        std::fclose(f);
        if (const std::string name = release_name({text, got}); !name.empty()) return "Linux, " + name;
    }
#endif
    return SDL_GetPlatform();
}

inline std::string computer_line(int threads, int megabytes) {
    return "Processor: " + std::to_string(threads) + (threads == 1 ? " thread, " : " threads, ") + std::to_string((megabytes + 512) / 1024) + " GB of memory";
}

// A controller by its kind and its maker's numbers: no name (players name them).
inline std::string controller_line(uint32_t port, SDL_GamepadType type, uint16_t vendor, uint16_t product) {
    const char* const kind = SDL_GetGamepadStringForType(type);
    char ids[16];
    std::snprintf(ids, sizeof ids, "%04x:%04x", unsigned(vendor), unsigned(product));
    return "Controller " + std::to_string(port + 1) + ": " + (kind && *kind ? kind : "unknown") + " (" + ids + ")";
}

}  // namespace qilin::ui
