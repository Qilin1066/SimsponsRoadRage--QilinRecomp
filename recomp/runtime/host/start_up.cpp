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

// ---- The session's end (watch_session_end) ----
constexpr wchar_t kSessionClass[] = L"QilinSessionEnd";
std::atomic<HWND> g_session_window{nullptr};
std::atomic<HANDLE> g_session_thread{nullptr};
std::atomic<HANDLE> g_let_go{nullptr};  // an event: quit_done was called (made once, never closed)
std::atomic<DWORD> g_session_limit{0};

LRESULT CALLBACK session_message(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_QUERYENDSESSION: return TRUE;  // (another program may still refuse: nothing is done yet)
    case WM_ENDSESSION:
        if (w) {
            g_quit_asked.fetch_add(1);
            // The system may end the process as soon as this returns. The
            // game's own loop does the quitting; this thread holds nothing it
            // could want.
            WaitForSingleObject(g_let_go.load(), g_session_limit.load());
        }
        return 0;
    case WM_CLOSE: return 0;  // (the game's own window gets one too, and answers it)
    default: return DefWindowProcW(window, message, w, l);
    }
}

void no_session_window(const char* what, DWORD error) {
    qilin::log_error("qilin: signing out of Windows won't be noticed: %s (error %lu)\n", what, static_cast<unsigned long>(error));
}

DWORD WINAPI session_thread(void*) {
    const HINSTANCE program = GetModuleHandleW(nullptr);
    WNDCLASSW kind{};
    kind.lpfnWndProc = session_message;
    kind.hInstance = program;
    kind.lpszClassName = kSessionClass;
    if (!RegisterClassW(&kind)) {
        no_session_window("no window class", GetLastError());
        return 0;
    }
    // A top-level window (a message-only one doesn't get these messages),
    // never shown: no place in the taskbar, no focus.
    const HWND window = CreateWindowExW(0, kSessionClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, program, nullptr);
    if (!window) {
        no_session_window("no window", GetLastError());
        UnregisterClassW(kSessionClass, program);
        return 0;
    }
    g_session_window = window;
    const HANDLE let_go = g_let_go.load();
    while (MsgWaitForMultipleObjectsEx(1, &let_go, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    }
    g_session_window = nullptr;
    DestroyWindow(window);
    UnregisterClassW(kSessionClass, program);
    return 0;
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

#if defined(_WIN32)
void watch_session_end(std::chrono::milliseconds limit) {
    if (g_session_thread.load()) return;
    if (!g_let_go.load()) g_let_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_let_go.load()) return no_session_window("no event", GetLastError());
    ResetEvent(g_let_go.load());
    g_session_limit = static_cast<DWORD>(limit.count());
    g_session_thread = CreateThread(nullptr, 0, session_thread, nullptr, 0, nullptr);
    if (!g_session_thread.load()) no_session_window("no thread", GetLastError());
}

void quit_done() {
    const HANDLE thread = g_session_thread.exchange(nullptr);
    if (!thread) return;
    SetEvent(g_let_go.load());
    if (GetThreadId(thread) != GetCurrentThreadId() && WaitForSingleObject(thread, 1000) == WAIT_OBJECT_0) CloseHandle(thread);
    else g_session_thread = thread;  // (still there: not a second one beside it)
}

void* session_window() { return g_session_window.load(); }
#else
void watch_session_end(std::chrono::milliseconds) {}
void quit_done() {}
void* session_window() { return nullptr; }
#endif

bool quit_asked() { return g_quit_asked.load(std::memory_order_relaxed) > 0; }

}  // namespace qilin::host
