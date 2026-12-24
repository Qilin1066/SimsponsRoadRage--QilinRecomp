#include "start_up.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#endif

#include <SDL3/SDL_cpuinfo.h>

#include "file_store.hpp"
#include "log.hpp"
#include "overlay_layers.hpp"
#include "settings.hpp"

namespace qilin::host {
namespace {

#if defined(_WIN32)
std::string system_name() {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto entry = [&](const char* name) { return ntdll ? reinterpret_cast<void*>(GetProcAddress(ntdll, name)) : nullptr; };
    using GetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    using WineVersion = const char*(__cdecl*)();
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    std::string name = "Windows";
    // (Not GetVersionEx, which answers Windows 8 to a program with no manifest for a later one.)
    if (const auto get = reinterpret_cast<GetVersion>(entry("RtlGetVersion")); get && get(&v) == 0)
        name += " " + std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) + "." + std::to_string(v.dwBuildNumber);
    if (const auto wine = reinterpret_cast<WineVersion>(entry("wine_get_version"))) name += std::string(" (Wine ") + wine() + ")";
    return name;
}
std::string processor_name() {
    wchar_t text[128] = L"";
    DWORD size = sizeof text;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, text,
                     &size) != ERROR_SUCCESS)
        return "unknown processor";
    std::string name;
    for (const wchar_t* p = text; *p; ++p) name += *p < 0x80 ? char(*p) : '?';
    return name;
}
#elif defined(__APPLE__)
std::string sysctl_text(const char* name) {
    char text[256];
    size_t size = sizeof text;
    return sysctlbyname(name, text, &size, nullptr, 0) == 0 && size ? std::string(text, size - 1) : std::string();
}
std::string system_name() {
#if defined(QILIN_IOS)
    return "iOS " + sysctl_text("kern.osproductversion");
#else
    return "macOS " + sysctl_text("kern.osproductversion");
#endif
}
std::string processor_name() {
    const std::string name = sysctl_text("machdep.cpu.brand_string");
    return name.empty() ? "unknown processor" : name;
}
#else
// The value after `key` and its ':' or '=' in a system's text file, unquoted.
std::string line_of(const char* file, std::string_view key) {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (!line.starts_with(key)) continue;
        const size_t at = line.find_first_of(":=");
        if (at == std::string::npos) continue;
        std::string value = line.substr(at + 1);
        std::erase(value, '"');
        const size_t first = value.find_first_not_of(" \t");
        return first == std::string::npos ? std::string() : value.substr(first);
    }
    return {};
}
std::string system_name() {
    utsname u{};
    const std::string kernel = uname(&u) == 0 ? std::string(u.sysname) + " " + u.release : std::string("Linux");
    const std::string name = line_of("/etc/os-release", "PRETTY_NAME=");
    return name.empty() ? kernel : name + " (" + kernel + ")";
}
std::string processor_name() {
    std::string name = line_of("/proc/cpuinfo", "model name");
    if (name.empty()) name = line_of("/proc/cpuinfo", "Hardware");
    return name.empty() ? "unknown processor" : name;
}
#endif

std::filesystem::path& start_mark() {
    static std::filesystem::path* const p = new std::filesystem::path;  // (read as the process ends)
    return *p;
}
std::atomic<bool> g_start_marked{false};

std::atomic<int> g_quit_asked{0};
#if defined(_WIN32)
BOOL WINAPI on_console_event(DWORD event) {
    const bool again = g_quit_asked.fetch_add(1) > 0;
    // (Asked twice: the game isn't answering, and Windows ends it.)
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) return again ? FALSE : TRUE;
    // The console closed or the session ending: Windows ends the process as
    // soon as this returns, and after five seconds anyway. The run's end
    // doesn't return from that.
    Sleep(4800);
    return TRUE;
}
#elif !defined(QILIN_IOS) && !defined(__ANDROID__)
void on_quit_signal(int) {
    if (g_quit_asked.fetch_add(1) >= 1) _exit(130);  // asked twice: the game isn't answering
}
void catch_quit_signal(int number) {
    struct sigaction now{}, action{};
    // (One the program was started to ignore, as under nohup, stays ignored.)
    if (sigaction(number, nullptr, &now) != 0 || now.sa_handler == SIG_IGN) return;
    action.sa_handler = on_quit_signal;
    sigemptyset(&action.sa_mask);
    sigaction(number, &action, nullptr);
}
#endif

}  // namespace

void begin_start(const std::filesystem::path& data) {
    const char* const asked = std::getenv("QILIN_VULKAN_LAYERS");
    const bool off = asked && !std::strcmp(asked, "off"), on = asked && !std::strcmp(asked, "on");
    if (asked && *asked && !off && !on) qilin::log_error("qilin_run: QILIN_VULKAN_LAYERS is on or off, not \"%s\"; ignored\n", asked);
    start_mark() = data / "starting.txt";
    std::error_code ec;
    const bool failed_before = std::filesystem::exists(start_mark(), ec);
    if (off || (failed_before && !on)) {
        gfx::leave_out_overlays();
        qilin::log_out("qilin_run: other programs' Vulkan overlays are left out of this run (%s)\n",
                       off ? "QILIN_VULKAN_LAYERS=off" : "the last start never showed the game's picture; QILIN_VULKAN_LAYERS=on keeps them");
    }
    g_start_marked = platform::atomic_write(start_mark(),
                                            "The game started and hasn't shown its first picture yet. It deletes this file when it does; found here by "
                                            "the next start, that one leaves other programs' Vulkan overlays out of the game.\n");
}

void start_done() {
    if (!g_start_marked.exchange(false)) return;
    std::error_code ec;
    std::filesystem::remove(start_mark(), ec);
}

std::string computer_line() {
    return system_name() + ", " + processor_name() + ", " + std::to_string(SDL_GetNumLogicalCPUCores()) + " threads, " +
           std::to_string(SDL_GetSystemRAM()) + " MB of memory";
}

void log_computer() { qilin::log_out("qilin_run: computer: %s\n", computer_line().c_str()); }

void log_settings(const platform::Settings& s) {
    std::string text;
    for (const std::string& line : platform::changed_settings(s)) text += (text.empty() ? "" : "; ") + line;
    qilin::log_out("qilin_run: settings not at their defaults: %s\n", text.empty() ? "none" : text.c_str());
}

void catch_quit_requests([[maybe_unused]] bool window) {
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console_event, TRUE);
#elif !defined(QILIN_IOS) && !defined(__ANDROID__)
    if (!window) catch_quit_signal(SIGINT), catch_quit_signal(SIGTERM);
    catch_quit_signal(SIGHUP);
#endif
}

bool quit_asked() { return g_quit_asked.load(std::memory_order_relaxed) > 0; }

}  // namespace qilin::host
