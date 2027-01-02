// A crash in native code, or an exception nobody caught, leaves a line on
// stderr (the launcher's run.log) saying what it was and where, before the
// system ends the program as it would have. From ApbArcade--QilinRecomp's
// app/crash.cpp (itself Toy Commander's and Metropolis Street Racer's) and
// Ridge Racer 7's fault reports.
//
// A fault in guest memory isn't one of these: guest_ram.cpp's handler stops
// the run over it, naming the guest address, before anything here sees it
// (on Windows its vectored handler runs first; elsewhere it passes a fault
// outside guest memory on to the handler installed before it, this one).
//
// Each of those lines comes after the build's (build_line.hpp), so the end
// of run-errors.log, pasted on its own, names the release; announce_build
// makes that line first thing.
//
// Runtime code: no std::format.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <new>
#include <string>
#include <system_error>
#include <thread>

#include "build_line.hpp"
#include "host.hpp"
#include "log.hpp"
#include "menu_text.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cstddef>
#include <vector>
#endif

#ifndef QILIN_VERSION
#error "QILIN_VERSION: the project's version (CMakeLists.txt's project())"
#endif

namespace qilin::host {
namespace {
std::atomic<std::thread::id> g_reporting{};  // the thread whose report is being written
std::atomic<bool> g_box_up{false};           // show_stop_reason's box waits for its OK

constexpr const char *kNewReport = "crash-report-new.txt", *kOldReport = "crash-report.txt";
std::atomic<const std::filesystem::path*> g_kept{nullptr};  // never freed: a handler reads it
std::atomic<bool> g_keeping{false};                         // the build's line is in it

// Into the report kept (keep_crash_report), what the log gets. From a signal
// handler too: opened, written and closed each time, no more.
void keep(const char* text, size_t size) {
    const std::filesystem::path* const name = g_kept.load();
    if (!name || !size) return;
    const bool first = !g_keeping.exchange(true);
    const auto put = [&](auto&& write_some) {
        if (first && g_build_line_size) write_some(g_build_line, g_build_line_size), write_some("\n", size_t(1));
        write_some(text, size);
    };
#if defined(_WIN32)
    const HANDLE f = CreateFileW(name->c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, first ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    put([&](const char* t, size_t n) { DWORD done = 0; WriteFile(f, t, DWORD(n), &done, nullptr); });
    CloseHandle(f);
#else
    const int f = open(name->c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | (first ? O_TRUNC : 0), 0644);
    if (f < 0) return;
    put([&](const char* t, size_t n) { [[maybe_unused]] const ssize_t done = write(f, t, n); });
    close(f);
#endif
}
}  // namespace

bool claim_report() {
    std::thread::id nobody{};
    if (g_reporting.compare_exchange_strong(nobody, std::this_thread::get_id())) return true;
    if (nobody == std::this_thread::get_id()) return false;
    // Another thread's: it ends the process once it has said it all, perhaps
    // after its box. For as long as a report can take, if it never does.
    for (int k = 0; k < 100 || g_box_up.load(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::_Exit(3);
}

namespace {

#if defined(_WIN32)
// The calls that led to a crash, innermost first: each as the module and the
// offset in it, and the game's function where it is one (the lifted code
// has unwind data like any other). Last in the report: a damaged stack can
// end the program here, with the rest said.
void say_calls([[maybe_unused]] const CONTEXT& from) {
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT c = from;
    std::fputs("  called from:\n", stderr);
    keep("  called from:\n", 15);
    for (int k = 0; k < 24 && c.Rip; ++k) {
        DWORD64 image = 0;
        if (PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &image, nullptr)) {
            void* handler = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, f, &c, &handler, &frame, nullptr);
        } else if (k == 0) {  // a function without a frame, or a call to a bad address: its caller is on the stack
            DWORD64 back = 0;
            SIZE_T read = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(c.Rsp), &back, sizeof back, &read) || read != sizeof back) break;
            c.Rip = back;
            c.Rsp += 8;
        } else {
            break;
        }
        if (!c.Rip) break;
        HMODULE module = nullptr;
        char path[MAX_PATH] = "?";
        const char* base = path;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(c.Rip),
                               &module) && module && GetModuleFileNameA(module, path, MAX_PATH) < MAX_PATH)
            for (const char* p = path; *p; ++p)
                if (*p == '\\' || *p == '/') base = p + 1;
        uintptr_t past = 0;
        const uint32_t fn = g_lifted_function_at ? g_lifted_function_at(uintptr_t(c.Rip), &past) : 0;
        char line[MAX_PATH + 80];
        const int n = fn ? std::snprintf(line, sizeof line, "    %s+0x%llX (the game's %08X +0x%llX)\n", base, static_cast<unsigned long long>(c.Rip - uintptr_t(module)),
                                         fn, static_cast<unsigned long long>(past))
                         : std::snprintf(line, sizeof line, "    %s+0x%llX\n", base, static_cast<unsigned long long>(c.Rip - uintptr_t(module)));
        std::fputs(line, stderr);
        keep(line, size_t(std::clamp(n, 0, int(sizeof line) - 1)));
        std::fflush(stderr);
    }
#endif
}

// The filter this one replaced: the C runtime's own. A C++ exception nobody
// caught reaches the filter first, as a Windows exception (Microsoft's code,
// or GCC's and Clang's "GCC" ones), and it is the runtime's filter that turns
// it into std::terminate, where terminated() below has its message. So that
// one is always called on, and a C++ exception is left to it without a line
// here (a filter that returned without it ended the program before
// std::terminate was reached).
LPTOP_LEVEL_EXCEPTION_FILTER g_runtime_filter = nullptr;

LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    const bool cpp_exception = code == 0xE06D7363 || (code & 0x20FFFFFF) == 0x20474343;
    if (!cpp_exception && claim_report()) {
        // Where, as the module and the offset in it (what a debugger or the
        // build's PDB turns into a function), and for an access violation the
        // address it read or wrote. A stack overflow runs this on the stack's
        // guarantee (guard_thread_stack): nothing here needs much.
        void* const at = e->ExceptionRecord->ExceptionAddress;
        HMODULE module = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(at),
                               &module) &&
            module) {
            char path[MAX_PATH];
            if (const DWORD n = GetModuleFileNameA(module, path, MAX_PATH); n > 0 && n < MAX_PATH) {
                const char* base = path;
                for (const char* p = path; *p; ++p)
                    if (*p == '\\' || *p == '/') base = p + 1;
                std::snprintf(name, sizeof name, "%s", base);
            }
        }
        const unsigned long long offset = module ? static_cast<unsigned long long>(uintptr_t(at) - uintptr_t(module)) : 0;
        char access[96] = "";
        // What the code is, for the common ones (a player pasting the line
        // can't look a number up): the access's kind and address for an
        // access violation.
        if (code == EXCEPTION_STACK_OVERFLOW) std::snprintf(access, sizeof access, " (stack overflow)");
        else if (code == EXCEPTION_INT_DIVIDE_BY_ZERO) std::snprintf(access, sizeof access, " (integer division by zero)");
        else if (code == EXCEPTION_ILLEGAL_INSTRUCTION) std::snprintf(access, sizeof access, " (illegal instruction)");
        else if (code == EXCEPTION_IN_PAGE_ERROR) std::snprintf(access, sizeof access, " (a mapped file's page couldn't be read)");
        if (code == EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters >= 2) {
            const ULONG_PTR kind = e->ExceptionRecord->ExceptionInformation[0];
            std::snprintf(access, sizeof access, " (%s host address %p)", kind == 0 ? "reading" : kind == 1 ? "writing" : "executing",
                          reinterpret_cast<void*>(e->ExceptionRecord->ExceptionInformation[1]));
        }
        say_build_line(stderr);
        static char why[600];  // (not on what is left of the stack)
        std::snprintf(why, sizeof why, "crashed: exception %08lX%s at %p (%s+0x%llX), thread %lu", static_cast<unsigned long>(code), access,
                      at, name, offset, static_cast<unsigned long>(GetCurrentThreadId()));
        qilin::log_error("qilin: %s\n", why);
        // The game's function the code was in, and the guest's registers.
        static char where[512];
        const size_t described = describe_fault(where, sizeof where, uintptr_t(at));
        std::fwrite(where, 1, described, stderr);
        keep(why, std::strlen(why)), keep("\n", 1), keep(where, described);
        std::fflush(stderr);
        finish_file_work_within(std::chrono::seconds(2));  // a save just written, and the history's copy of it
        std::fflush(stdout);
        if (code != EXCEPTION_STACK_OVERFLOW) say_calls(*e->ContextRecord);  // (no room for it then)
        show_stop_reason(why);
    }
    return g_runtime_filter ? g_runtime_filter(e) : EXCEPTION_CONTINUE_SEARCH;
}

// What Microsoft's C library does past the exception filter, and that ended
// the game with no report: an invalid argument to it (a closed file, a null
// format), and a call into an object being made or destroyed.
void last_words(const char* cause = nullptr);
void __cdecl invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    last_words("an invalid argument to the C library (a closed or null file, a null format, a size past a buffer)");
    std::_Exit(3);
}
void __cdecl pure_call() {
    last_words("a pure virtual function called (an object used while it was being made or destroyed)");
    std::_Exit(3);
}
#else
// Only what a signal handler may call: the line is put together by hand and
// written with write(). The default is back as it ends, so returning runs the
// instruction again and the system ends the program as it would have (with
// its core dump or crash report). Not before: another thread falling
// meanwhile must come here and wait, not end this one's report halfway.
void crashed(int sig, siginfo_t* info, void* context) {
    if (!claim_report()) {  // a fault in the report itself: what's written stands
        signal(sig, SIG_DFL);
        return;
    }
    [[maybe_unused]] const ssize_t build = write(2, g_build_line, g_build_line_size);
    char line[160] = "\n";  // the build line's end (nothing written before announce_build)
    size_t n = g_build_line_size ? 1 : 0;
    const auto text = [&](const char* t) {
        while (*t && n < sizeof line - 1) line[n++] = *t++;
    };
    const auto hex = [&](unsigned long long v, int digits) {
        for (int k = digits - 1; k >= 0 && n < sizeof line - 1; --k) line[n++] = "0123456789ABCDEF"[(v >> (4 * k)) & 15u];
    };
    text("qilin: crashed: signal ");
    hex(static_cast<unsigned>(sig), 2);
    // Its name, which a player pasting the line can't look up for a number
    // (SIGBUS is 7 on Linux and 10 on macOS).
    text(sig == SIGSEGV ? " (hex, SIGSEGV: a bad memory access)"
         : sig == SIGBUS ? " (hex, SIGBUS: a bad memory access)"
         : sig == SIGILL ? " (hex, SIGILL: an illegal instruction)"
         : sig == SIGFPE ? " (hex, SIGFPE: an arithmetic error)"
         : sig == SIGTRAP ? " (hex, SIGTRAP: a check compiled into the program failed)"
         : sig == SIGABRT ? " (hex, SIGABRT: the program ended itself)"
                         : " (hex)");
    if (sig != SIGABRT) {
        text(" at host address ");
        hex(reinterpret_cast<unsigned long long>(info ? info->si_addr : nullptr), 16);
    }
    text("\n");
    [[maybe_unused]] const ssize_t written = write(2, line, n);
    // The address above is the memory's (or the instruction's, for SIGILL
    // and SIGFPE); the code's, and the game's function, are what find it.
    char where[512];
    const size_t described = describe_fault(where, sizeof where, fault_pc(context));
    [[maybe_unused]] const ssize_t place = write(2, where, described);
    const size_t skip = g_build_line_size ? 1 : 0;  // (its own line's end is in the report already)
    keep(line + skip, n - skip), keep(where, described);
    finish_file_work_within(std::chrono::seconds(2));  // a save the game was writing (it takes no lock)
    // guest_ram.cpp's handler calls this one for a fault outside guest
    // memory and returns: the default taken back here, so the fault, coming
    // again, ends the process instead of coming back here.
    signal(sig, SIG_DFL);
    if (sig == SIGTRAP) raise(sig);  // (an x86 processor goes on after the trap instead of coming to it again)
}
#endif

// What to do about the exceptions a PC short of memory brings.
const char* advice(const std::exception& x) {
    if (dynamic_cast<const std::bad_alloc*>(&x)) return ": the computer has no memory left for the game. Close other programs, then start it again";
    if (const auto* s = dynamic_cast<const std::system_error*>(&x); s && s->code() == std::errc::resource_unavailable_try_again)
        return ": the system can't start another thread, usually for want of memory. Close other programs, then start the game again";
    return "";
}

// The last words of a program about to abort: the exception nobody caught (a
// std::filesystem error, no memory), if there is one. No allocation here:
// there may be no memory. The files the game wrote get two seconds to finish,
// not more: the thread that finishes them may be the one that ends.
#if defined(_WIN32)
void last_words(const char* cause) {
#else
void last_words(const char* cause = nullptr) {
#endif
    if (!claim_report()) return;  // said already (terminated's abort, or a second failure here)
    static char why[512] = "an abort: the program ended itself";
    if (cause) {
        std::snprintf(why, sizeof why, "%s", cause);
    } else if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            std::snprintf(why, sizeof why, "an exception nobody caught: %s%s", x.what(), advice(x));
        } catch (...) {
            std::snprintf(why, sizeof why, "an exception nobody caught");
        }
    }
    say_build_line(stderr);
    qilin::log_error("qilin: stopped by %s\n", why);
    std::fflush(stdout);
    std::fflush(stderr);
    finish_file_work_within(std::chrono::seconds(2));
    show_stop_reason(why);
}

[[noreturn]] void terminated() {
    last_words();
#if !defined(_WIN32)
    std::signal(SIGABRT, SIG_DFL);  // said already
#endif
    std::abort();
}

#if defined(_WIN32)
// Microsoft's runtime keeps std::set_terminate's function for each thread by
// itself, so an exception on any thread but the first (a pipeline's, the
// mixer's, a file's, every guest thread's but the first) went to the default
// one and the program ended with nothing said. That one aborts, and abort's
// signal is the whole process's.
void aborted(int) { last_words(); }
#endif

}  // namespace

void announce_build(const char* title) {
    if (g_build_line_size) return;
    const int n = std::snprintf(g_build_line, sizeof g_build_line, "%s QilinRecomp %s (%s %s)", title, QILIN_VERSION, kBuildSystem,
                                kBuildProcessor);
    g_build_line_size = n > 0 ? std::min(size_t(n), sizeof g_build_line - 1) : 0;
#if defined(QILIN_IOS)
    // Said once, by platform::ios::start, after it has put stdout where it
    // stays (log.txt, or the console with QILIN_LOG=console).
#else
    // Each line to the log as it's said: into a file stdout is written 4 KB
    // at a time, and a game ended from the task manager (or by a driver that
    // took the process with it) lost the lines a report needs, the last.
#if defined(_WIN32)
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // (line buffering is full buffering there)
#else
    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
#endif
    qilin::log_out("%s\n", g_build_line);
    std::fflush(stdout);
    say_build_line(stderr);
#endif
}

void report_crashes() {
    std::set_terminate(terminated);
#if defined(_WIN32)
    std::signal(SIGABRT, aborted);
    (void)_set_invalid_parameter_handler(invalid_parameter);
    (void)_set_purecall_handler(pure_call);
    const LPTOP_LEVEL_EXCEPTION_FILTER before = SetUnhandledExceptionFilter(crashed);
    if (before != crashed) g_runtime_filter = before;
#else
    struct sigaction action {};
    action.sa_sigaction = crashed;
    // On the thread's alternate stack (guard_thread_stack): a stack overflow
    // faults with no room left on the thread's own stack to run the handler.
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    // SIGTRAP too: on ARM64 a trap the compiler puts in (a failed check) is a
    // brk instruction, which raises it. And SIGABRT, for a library's abort;
    // terminated has said its own by then.
    for (const int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT}) sigaction(sig, &action, nullptr);
    // The launcher or terminal the log goes to may be closed: the next line
    // written to it ended the game, perhaps in the middle of a save.
    std::signal(SIGPIPE, SIG_IGN);
#endif
    guard_thread_stack();
}

void keep_crash_report(const std::filesystem::path& folder) {
#if !defined(__ANDROID__) && !defined(QILIN_IOS)
    g_kept = new std::filesystem::path(folder / kNewReport);
#else
    (void)folder;
#endif
}

std::string take_crash_report(const std::filesystem::path& folder) {
    std::error_code ec;
    if (!std::filesystem::exists(folder / kNewReport, ec)) return {};
    std::filesystem::rename(folder / kNewReport, folder / kOldReport, ec);
    return ec ? std::string() : std::string(kOldReport);  // (a folder that can't be written to: it would be said at every start)
}

bool stderr_seen() {
#if defined(_WIN32)
    const HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return false;
    DWORD mode = 0;
    if (!GetConsoleMode(out, &mode)) return true;  // a file, a pipe, or thrown away on purpose
    DWORD processes[2] = {};
    return GetConsoleProcessList(processes, 2) > 1;
#else
    return true;
#endif
}

#if defined(_WIN32)
namespace {
DWORD WINAPI stop_box(void* why) {
    g_box_up = true;
    // Not owned by the game's window, whose thread may be the one stopping
    // or be waiting for it; above it, as it may fill the screen.
    const auto wide = [](const std::string& s) {
        std::wstring w(size_t(std::max(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
        return w;
    };
    // In the player's language, as the log has it in English.
    std::string text = qilin::text::say(static_cast<const char*>(why));
    text += "\n\n" + qilin::text::say("This version:") + " ";
    text += g_build_line;
    MessageBoxW(nullptr, wide(text).c_str(), wide(qilin::text::say("The game has stopped")).c_str(), MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    return 0;
}
}  // namespace
#endif

void show_stop_reason(const char* why) {
    if (!g_keeping) keep("stopped: ", 9), keep(why, std::strlen(why)), keep("\n", 1);
#if defined(_WIN32)
    if (stderr_seen()) return;
    // One box: another thread that stops meanwhile waits for the first to
    // end the process, rather than ending it under the box.
    static std::atomic<bool> shown{false};
    if (shown.exchange(true)) Sleep(INFINITE);
    // On a thread of its own: a box on the window's thread would run the
    // window's messages, and with them the renderer that has just failed.
    if (const HANDLE box = CreateThread(nullptr, 0, stop_box, const_cast<char*>(why), 0, nullptr)) {
        // (A thread can't start while the one that failed holds the system's
        // loader lock: then there's no box, and the game ends without it.)
        if (WaitForSingleObject(box, 5000) == WAIT_TIMEOUT && g_box_up) WaitForSingleObject(box, INFINITE);
        CloseHandle(box);
    }
#else
    (void)why;
#endif
}

void guard_thread_stack() {
#if defined(_WIN32)
    // Room for the filter's line when the thread's stack is used up: without
    // it a stack overflow ends the process with nothing said.
    ULONG size = 64 * 1024;
    SetThreadStackGuarantee(&size);
#else
    // The same elsewhere: an alternate signal stack for this thread, which
    // the crash handler and guest_ram.cpp's fault handler (both SA_ONSTACK)
    // run on, so a stack overflow is still reported in run-errors.log.
    // Released when the thread ends.
    struct AltStack {
        std::vector<char> memory;
        bool installed = false;
        AltStack() : memory(size_t(64) * 1024) {
            stack_t ss{};
            ss.ss_sp = memory.data();
            ss.ss_size = memory.size();
            installed = sigaltstack(&ss, nullptr) == 0;
        }
        ~AltStack() {
            if (!installed) return;
            stack_t ss{};
            ss.ss_flags = SS_DISABLE;
            sigaltstack(&ss, nullptr);
        }
        AltStack(const AltStack&) = delete;
        AltStack& operator=(const AltStack&) = delete;
    };
    thread_local AltStack alt;
    (void)alt;
#endif
}

}  // namespace qilin::host
