#include "short_memory.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace qilin::host {
namespace {

// (Not touched: it counts against what the system has promised, and takes no
// memory of the other programs'.)
constexpr size_t kReserve = size_t{16} << 20;
constexpr auto kPause = std::chrono::milliseconds(50);
constexpr int64_t kLongestMs = 2000, kGivenUpMs = 10000;

std::atomic<bool> g_watching{false};
std::atomic<void*> g_reserve{nullptr};
thread_local bool t_may_fail = false;
thread_local int64_t t_since = 0, t_last = 0;  // this thread's present wait: its beginning and its last pause's end
// When this thread gave up last. (Its own: a picture too large for a worker,
// which goes on without it, ended the run on the game's thread, whose next
// allocation then failed at once.)
thread_local int64_t t_given_up = 0;

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1;
}

// (operator new calls it again and again until it throws.)
void refused() {
    if (t_may_fail || !wait_for_memory()) throw std::bad_alloc();
}

}  // namespace

void watch_memory() {
    if (g_watching.exchange(true)) return;
    g_reserve = std::malloc(kReserve);
    std::set_new_handler(refused);
}

bool wait_for_memory() {
    if (void* const reserve = g_reserve.exchange(nullptr)) {
        std::free(reserve);
        return true;
    }
    const int64_t now = now_ms();
    if (t_given_up && now - t_given_up < kGivenUpMs) return false;
    if (!t_last || now - t_last > 4 * kPause.count()) t_since = now;  // (another allocation than the last one waited for)
    if (now - t_since >= kLongestMs) {
        t_given_up = now, t_last = 0;
        return false;
    }
    std::this_thread::sleep_for(kPause);
    t_last = now_ms();
    return true;
}

MayFail::MayFail() : was_(t_may_fail) { t_may_fail = true; }
MayFail::~MayFail() { t_may_fail = was_; }

}  // namespace qilin::host
