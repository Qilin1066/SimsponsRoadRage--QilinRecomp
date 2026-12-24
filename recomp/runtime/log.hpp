// The program's lines to stdout and stderr (the launcher's run.log and
// run-errors.log), each put together first and handed over in one write.
// Microsoft's printf to an unbuffered stream that isn't a console, which is
// what both are there, makes a system call for every character: a line took
// some hundreds of microseconds of a frame, and two threads' lines could end
// up inside each other.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

namespace qilin {

inline void log_whole(std::FILE* to, const char* format, va_list arguments) {
    va_list again;
    va_copy(again, arguments);
    char line[1024];  // (no allocation for a line of ordinary length: a crash's are said here too)
    const int length = std::vsnprintf(line, sizeof line, format, arguments);
    if (length >= int(sizeof line)) {
        std::string longer(size_t(length), '\0');
        std::vsnprintf(longer.data(), longer.size() + 1, format, again);
        std::fwrite(longer.data(), 1, longer.size(), to);
    } else if (length > 0) {
        std::fwrite(line, 1, size_t(length), to);
    }
    va_end(again);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
inline void log_out(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    log_whole(stdout, format, arguments);
    va_end(arguments);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
inline void log_error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    log_whole(stderr, format, arguments);
    va_end(arguments);
}

}  // namespace qilin
