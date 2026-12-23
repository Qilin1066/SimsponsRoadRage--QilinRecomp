// What a stop with an error still does for the player before the process
// ends (host::at_stop sets it, with the game's window): the files the game
// wrote finished, the controllers' motors stopped, and the reason shown
// where nobody can see the log. rt::trap runs it, and the renderer, which
// knows nothing of the host, before it ends the run over a failed driver.
#pragma once

#include <atomic>

namespace qilin {

inline std::atomic<void (*)(const char* why)> g_stop_notice{nullptr};

inline void notify_stop(const char* why) {
    if (const auto notice = g_stop_notice.load()) notice(why);
}

}  // namespace qilin
