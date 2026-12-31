// iPadOS and iOS (ios.hpp): QILIN_IOS builds only, as Toy Commander's
// host/src/ios.cpp (ToyCommander--QilinRecomp).
#include "ios.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <SDL3/SDL.h>
#include <TargetConditionals.h>
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>

#include "build_line.hpp"
#include "game_file.hpp"
#include "path.hpp"
#include "log.hpp"

// Calls fn(arg) with the stack pointer at `top` (rounded down to 16 bytes),
// and puts the caller's back after it. The frame pointer chain runs on into
// the caller's frame, so backtraces cross over. fn must not throw.
extern "C" int qilin_call_on_stack(void* arg, int (*fn)(void*), void* top);
#if defined(__aarch64__)
asm(R"(
	.text
	.globl _qilin_call_on_stack
	.p2align 2
_qilin_call_on_stack:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	and x2, x2, #0xfffffffffffffff0
	mov sp, x2
	blr x1
	mov sp, x29
	ldp x29, x30, [sp], #16
	ret
)");
#else
#error "no stack switch for this processor (recomp/runtime/platform/ios.cpp): the iOS kit is arm64 only"
#endif

namespace qilin::platform::ios {

namespace {
std::string g_title;
std::string g_log_location;
// In the data folder: what stopped the game on a thread that couldn't show
// it (show_fatal), shown at the next start.
constexpr const char* kLastStop = "last-stop.txt";
constexpr const char* kPreviousLog = "log-previous.txt";
char g_last_stop_file[1024] = "";  // its path, made at the start: keep_stop may run in a fault handler

[[noreturn]] void die(const char* what) {
    qilin::log_error("qilin_run: %s\n", what);
    std::fflush(nullptr);
    show_fatal(what);
    std::_Exit(70);
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch; });
    return s;
}

// The device's backup (iCloud's 5 GB, by default) leaves the folder out:
// Documents is backed up whole, and a disc folder is gigabytes the player
// has already. The saves, in the data folder, stay in it.
void leave_out_of_backup(const std::filesystem::path& folder) {
    const std::string path = folder.string();
    const CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(path.data()),
                                                                 CFIndex(path.size()), true);
    if (!url) return;
    if (!CFURLSetResourcePropertyForKey(url, kCFURLIsExcludedFromBackupKey, kCFBooleanTrue, nullptr))
        qilin::log_error("qilin_run: the disc folder stays in the device's backup\n");
    CFRelease(url);
}
}  // namespace

bool self_test() {
    static const bool on = [] {
        const char* v = std::getenv("QILIN_IOS_SELFTEST");
        return v && *v && *v != '0';
    }();
    return on;
}

std::filesystem::path documents() {
    // An app's HOME is its own container; Documents is made with it. (The
    // same std::filesystem::path route as every other data folder:
    // settings.cpp's default_data_folder.)
    const char* home = std::getenv("HOME");
    if (!home || !*home) die("no HOME: can't find the app's Documents folder");
    return std::filesystem::path(home) / "Documents";
}

std::vector<std::filesystem::path> disc_folders() {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(documents(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = qilin::utf8_path(it->path().filename());
        // (Not "._" folders, the Mac's resource forks, nor the data folder.)
        if (name.empty() || name[0] == '.' || name == "qilin" || !it->is_directory(ec)) continue;
        std::error_code inner;
        for (std::filesystem::directory_iterator f(it->path(), inner), fend; !inner && f != fend; f.increment(inner))
            if (std::ranges::contains(qilin::kProgramNames, lower(qilin::utf8_path(f->path().filename()))) && f->is_regular_file(inner)) {
                found.push_back(it->path());
                leave_out_of_backup(it->path());
                break;
            }
    }
    std::sort(found.begin(), found.end());
    return found;
}

void start(std::string_view title, const std::filesystem::path& data) {
    g_title = title;
    const auto log_path = (data / "log.txt").lexically_relative(documents());
    g_log_location = "The log is in the game's folder in the Files app: " + qilin::utf8_path(log_path) + ".";
    // The home indicator hidden, and a swipe from any edge kept for the game
    // first (a second swipe goes to the system): SDL's "2". Landscape only.
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#if TARGET_OS_SIMULATOR
    // The Simulator's Metal (GPU family Apple 2, argument buffers tier 1)
    // aborts in MoltenVK's argument-buffer descriptors at the first
    // vkUpdateDescriptorSets (Toy Commander's finding): MoltenVK binds
    // resources directly there instead. A real iPad keeps MoltenVK's default.
    setenv("MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS", "0", 0);
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        qilin::log_error("qilin_run: SDL can't start: %s\n", SDL_GetError());
        std::_Exit(70);
    }
    std::error_code ec;
    std::filesystem::create_directories(data, ec);
    // What stopped the game last time, where it couldn't be shown then
    // (show_fatal): read now, shown once the log is in place.
    std::string last_stop;
    if (std::FILE* f = qilin::open_file(data / kLastStop, "r")) {
        char text[1024];
        last_stop.assign(text, std::fread(text, 1, sizeof text, f));
        std::fclose(f);
        std::filesystem::remove(data / kLastStop, ec);
    }
    if (const std::string file = qilin::utf8_path(data / kLastStop); file.size() < sizeof g_last_stop_file)
        std::memcpy(g_last_stop_file, file.c_str(), file.size() + 1);
    bool kept_log = false;
    const auto say_last_stop = [&] {
        if (last_stop.empty()) return;
        const std::string stop_title = g_title + " stopped last time";
        std::string text = last_stop;
        if (kept_log) text += "\n\nThat run's log is in the game's folder in the Files app: " + qilin::utf8_path((data / kPreviousLog).lexically_relative(documents())) + ".";
        tell(stop_title.c_str(), text.c_str());
    };
    const char* log = std::getenv("QILIN_LOG");
    if (log && std::strcmp(log, "console") == 0) {
        say_build_line(stdout);  // the console's first line, made before start (build_line.hpp)
        return say_last_stop();
    }
    // Nobody sees an app's output: it goes to the data folder, which the
    // Files app shows, for a report. (The self test's too: CI reads it from
    // the Simulator's app container.) The runtime writes to both streams.
    // The last run's is kept beside it: this start is where the player hears
    // that it stopped, and opening the log had just emptied it.
    std::filesystem::rename(data / "log.txt", data / kPreviousLog, ec);
    kept_log = !ec;
    if (std::FILE* f = qilin::open_file(data / "log.txt", "w")) {
        std::fflush(nullptr);  // what's buffered from before goes where it was meant to, not into the log
        dup2(fileno(f), 1);
        dup2(fileno(f), 2);
        std::fclose(f);
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    }
    say_build_line(stdout);  // the log's first line, made before start (build_line.hpp)
    say_last_stop();
}

void tell(const char* title, const char* text) {
    qilin::log_error("qilin_run: %s: %s\n", title, text);
    if (self_test()) return;
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title, text, nullptr))
        qilin::log_error("qilin_run: can't show the message: %s\n", SDL_GetError());
}

bool ask(const char* title, const char* text, const char* yes, const char* no) {
    qilin::log_error("qilin_run: %s: %s\n", title, text);
    if (self_test()) return false;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, yes},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, no},
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.title = title;
    box.message = text;
    box.numbuttons = 2;
    box.buttons = buttons;
    int pressed = 0;
    if (!SDL_ShowMessageBox(&box, &pressed)) {
        qilin::log_error("qilin_run: can't show the message: %s\n", SDL_GetError());
        return false;
    }
    return pressed == 1;
}

void keep_stop(const char* message, size_t length) {
    if (!g_last_stop_file[0]) return;
    const int fd = open(g_last_stop_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    [[maybe_unused]] const ssize_t written = write(fd, message, length);
    if (g_build_line_size) {  // which build stopped (build_line.hpp)
        [[maybe_unused]] const ssize_t gap = write(fd, "\n\n", 2);
        [[maybe_unused]] const ssize_t build = write(fd, g_build_line, g_build_line_size);
    }
    close(fd);
}

void show_fatal(const char* message) {
    if (self_test()) return;  // the log has it
    static std::atomic<bool> showing{false};  // a stop while showing one: the first is enough
    if (showing.exchange(true)) return;
    if (!pthread_main_np()) {
        // A message is UIKit's, which is the main thread's, and that thread
        // is waiting for its turn at the guest's processor, which the
        // stopped thread holds: asking it to show one would wait for ever.
        // Kept for the next start instead (start), and the app ends.
        keep_stop(message, std::strlen(message));
        return;
    }
    std::string text = std::string(message) + "\n\n" + g_log_location;
    if (g_build_line_size) text += std::string("\n\n") + g_build_line;  // which build (build_line.hpp)
    const std::string title = g_title + " stopped";
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), text.c_str(), nullptr))
        qilin::log_error("qilin_run: can't show the message: %s\n", SDL_GetError());
}

int run_on_big_stack(int (*body)(void*), void* arg, size_t bytes) {
    // A guard region below it: running off the end faults at once.
    const size_t guard = size_t(sysconf(_SC_PAGESIZE)) * 4;
    bytes = (bytes + guard - 1) & ~(guard - 1);
    void* p = mmap(nullptr, bytes + guard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) die("can't make the game's stack");
    if (mprotect(p, guard, PROT_NONE) != 0) die("can't guard the game's stack");
    return qilin_call_on_stack(arg, body, static_cast<char*>(p) + guard + bytes);
}

namespace {
void say_where(const char* what) {
    qilin::log_error("QILIN_IOS_SELFTEST: ended by %s\n", what);
    void* frames[64];
    const int n = backtrace(frames, 64);
    backtrace_symbols_fd(frames, n, 2);
}
void on_signal(int sig) {
    say_where(sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGABRT ? "SIGABRT" : sig == SIGILL ? "SIGILL" : sig == SIGTRAP ? "SIGTRAP" : "a signal");
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
}  // namespace

void log_endings() {
    for (int sig : {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGPIPE}) std::signal(sig, on_signal);
    std::atexit([] { say_where("exit()"); });
}

}  // namespace qilin::platform::ios
