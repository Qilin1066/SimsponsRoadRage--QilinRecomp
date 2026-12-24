// F9 captures (capture.hpp), from GBTGhoulies--QilinRecomp's Direct3D, with
// what isn't Direct3D's taken out of it: the files, the bookkeeping, the tar.
// The program's output copied in at the end (copy_output) is from
// BarbieWildHorseRescue--QilinRecomp.
#include "capture.hpp"
#include "capture_archive.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <system_error>
#include <unordered_map>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <limits.h>
#endif

#include "gfx.hpp"
#include "path.hpp"
#include "profile_redaction.hpp"
#include "log.hpp"

namespace qilin::gfx::capture {
namespace {

// The most of each output file a capture takes: its last 16 MB.
constexpr std::streamoff kMaxOutput = std::streamoff(16) << 20;

// The file descriptor 1 or 2 (stdout, stderr) writes to, if it's a file
// (the launcher's run.log and run-errors.log); empty for a console or a pipe.
std::filesystem::path output_file([[maybe_unused]] int which) {
#if defined(_WIN32)
    const HANDLE h = GetStdHandle(which == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    if (h == nullptr || h == INVALID_HANDLE_VALUE || GetFileType(h) != FILE_TYPE_DISK) return {};
    std::wstring name(32768, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(h, name.data(), DWORD(name.size()), FILE_NAME_NORMALIZED);
    if (n == 0 || n >= name.size()) return {};
    name.resize(n);
    return std::filesystem::path(name);
#elif defined(__APPLE__)
    char name[PATH_MAX] = {};
    if (fcntl(which, F_GETPATH, name) == -1) return {};
    return std::filesystem::path(name);
#elif defined(__linux__)
    std::error_code ec;
    std::filesystem::path name = std::filesystem::read_symlink("/proc/self/fd/" + std::to_string(which), ec);
    return ec ? std::filesystem::path() : name;
#else
    return {};
#endif
}

// The program's output so far, flushed first: the files stdout and stderr
// go to, copied into `dir` under their own names (run.log, run-errors.log),
// the last kMaxOutput bytes of a longer one. Nothing for a console or a pipe.
void copy_output(const std::filesystem::path& dir) {
    const ProfileRedaction privacy;
    std::fflush(stdout);
    std::fflush(stderr);
    std::filesystem::path done;
    for (const int which : {1, 2}) {
        const std::filesystem::path from = output_file(which);
        std::error_code ec;
        if (from.empty() || !std::filesystem::is_regular_file(from, ec)) continue;
        if (!done.empty() && std::filesystem::equivalent(from, done, ec)) continue;  // both into one file
        done = from;
        const std::filesystem::path to = dir / from.filename();
        if (std::filesystem::exists(to, ec)) continue;
        std::ifstream in(from, std::ios::binary);
        if (!in) continue;
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg();
        const auto length = std::min(size, kMaxOutput + static_cast<std::streamoff>(privacy.lookbehind()));
        if (size < 0 || !in.seekg(size - length)) continue;
        std::string data(static_cast<size_t>(length), '\0');
        if (!in.read(data.data(), static_cast<std::streamsize>(length))) continue;
        privacy.redact(data);
        if (data.size() > kMaxOutput) data.erase(0, data.size() - kMaxOutput);
        std::FILE* out = qilin::open_file(to, "wbx");
        if (!out) continue;
        const bool written = std::fwrite(data.data(), 1, data.size(), out) == data.size();
        if (std::fclose(out) != 0 || !written) std::filesystem::remove(to, ec);
    }
}

struct State {
    std::filesystem::path dir;
    ProfileRedaction privacy;
    std::FILE* log = nullptr;  // open while capturing
    uint32_t until = 0;        // the last swap captured
    bool output = false;       // the program's output is copied in at the end
    // A render target's draws and clears so far, and the count at its last write (plus one).
    std::unordered_map<uint32_t, uint32_t> version, dumped;
    uint32_t files = 0;
    // At exit (std::exit included) with a capture unfinished: its trace closed, the folder named.
    ~State() {
        if (!log) return;
        std::fclose(log);
        qilin::log_error("qilin: unfinished capture files remain in %s\n", qilin::utf8_path(dir).c_str());
    }
};
State& state() {
    static State s;
    return s;
}

}  // namespace

bool active() { return state().log != nullptr; }
const std::filesystem::path& dir() { return state().dir; }
uint32_t until() { return state().until; }

bool begin(const std::filesystem::path& data_folder, uint32_t first, const std::string& header, bool with_output) {
    State& s = state();
    if (s.log) return false;
    const auto parent = data_folder / "captures";
    s.dir = reserve_folder(parent);
    if (!s.dir.empty()) s.log = qilin::open_file(s.dir / "trace.txt", "w");
    if (!s.log) {
        qilin::log_out("qilin_run: can't write a capture to %s\n", qilin::utf8_path(s.dir.empty() ? parent : s.dir).c_str());
        std::fflush(stdout);
        return false;
    }
    s.until = first + kFrames;
    s.output = with_output;
    s.version.clear(), s.dumped.clear(), s.files = 0;
    std::string safe_header = header;
    s.privacy.redact(safe_header);
    std::fputs(safe_header.c_str(), s.log);
    if (header.empty() || header.back() != '\n') std::fputc('\n', s.log);
    return true;
}

bool line(const std::string& text) {
    State& s = state();
    if (!s.log) return false;
    write(text);
    // What a render target holds changes with each draw and clear into it.
    if (text.starts_with("draw ") || text.starts_with("clear "))
        if (const size_t at = text.find(" rt="); at != std::string::npos) ++s.version[uint32_t(std::strtoul(text.c_str() + at + 4, nullptr, 16))];
    return true;
}

void write(const std::string& text) {
    State& s = state();
    if (!s.log) return;
    if (!s.privacy.active()) {
        std::fputs(text.c_str(), s.log);
        return;
    }
    std::string safe_text = text;
    s.privacy.redact(safe_text);
    std::fputs(safe_text.c_str(), s.log);
}

bool want_target(uint32_t address) {
    State& s = state();
    if (!s.log || s.files >= kMaxTargetFiles) return false;
    uint32_t& at = s.dumped[address];
    const uint32_t now = s.version[address] + 1;
    if (at == now) return false;
    at = now, ++s.files;
    return true;
}

std::optional<std::string> end_if_done(uint32_t swap) {
    State& s = state();
    if (!s.log || swap < s.until) return std::nullopt;
    std::fclose(s.log);
    s.log = nullptr;
    finish_png_writes();  // its frames, still being compressed
    if (s.output) copy_output(s.dir);
    const std::string where = qilin::utf8_path(archive_for(s.dir));
    std::string message = pack(s.dir) ? "Captured " + std::to_string(kFrames) + " frames to " + where
                                      : "Captured " + std::to_string(kFrames) + " frames to " + qilin::utf8_path(s.dir) + " (they couldn't be packed)";
    qilin::log_out("qilin_run: %s\n", message.c_str());
    std::fflush(stdout);
    return message;
}

void abandon() {
    State& s = state();
    if (!s.log) return;
    std::fclose(s.log);
    s.log = nullptr;
    qilin::log_error("qilin: unfinished capture files remain in %s\n", qilin::utf8_path(s.dir).c_str());
}

bool pack(const std::filesystem::path& folder) {
    return pack_flat_capture(folder);
}

}  // namespace qilin::gfx::capture
