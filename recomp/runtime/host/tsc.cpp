// The Xbox's time-stamp counter, from the host's clock: what lifted `rdtsc`
// reads (XAPI's QueryPerformanceCounter, the engine's timers).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <mutex>

#include "clock.hpp"
#include "host.hpp"
#include "time.hpp"

namespace qilin::host {

namespace {
constexpr uint64_t kTscHz = 733333333;  // the console's processor clock
// Pause transitions and effective counter readings share one clock snapshot.
std::mutex g_lock;
std::atomic<bool> g_paused{false};
std::atomic<int64_t> g_skipped{0};        // ns the game stood still under the menu, pauses ended
clock::Clock::time_point g_paused_since;  // the pause under way (under the lock)
// When the clock was last read by the scheduler's clock thread (each
// millisecond), 0 before it starts: a long gap since is the PC's sleep,
// which the game's clock leaves out as it does a pause. Whichever reader
// is first after it takes it off, so none sees the jump: a race's
// countdown would otherwise have run out overnight.
std::atomic<int64_t> g_seen{0};
std::atomic<uint64_t> g_times_slept{0};
std::atomic<int64_t> g_ahead{-1};  // boot_clock_ahead at the last beat, -1 before the first

int64_t ns_of(clock::Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}
bool just_slept(clock::Clock::time_point now) {
    const int64_t seen = g_seen.load(std::memory_order_acquire);
    return seen && time::slept(std::chrono::nanoseconds(ns_of(now) - seen)) && !clock::is_virtual();
}
void take_off_sleep(clock::Clock::time_point now) {  // the lock held
    if (!just_slept(now)) return;
    if (!g_paused.load(std::memory_order_relaxed)) {  // (a pause's own time covers it)
        g_skipped.fetch_add(ns_of(now) - g_seen.load(std::memory_order_relaxed), std::memory_order_relaxed);
        g_times_slept.fetch_add(1, std::memory_order_relaxed);
    }
    g_seen.store(ns_of(now), std::memory_order_release);
}

clock::Clock::time_point game_time() {
    const auto as_duration = [](int64_t ns) {
        return std::chrono::duration_cast<clock::Clock::duration>(std::chrono::nanoseconds(ns));
    };
    const auto skipped = g_skipped.load(std::memory_order_relaxed);
    if (!g_paused.load(std::memory_order_acquire)) {
        const auto now = clock::now();
        // Both checks are needed: a complete pause can occur between clock reads.
        if (!just_slept(now) && !g_paused.load(std::memory_order_acquire) && skipped == g_skipped.load(std::memory_order_relaxed))
            return now - as_duration(skipped);
    }
    const std::lock_guard lock(g_lock);
    take_off_sleep(clock::now());
    const auto now = g_paused.load(std::memory_order_relaxed) ? g_paused_since : clock::now();
    return now - as_duration(g_skipped.load(std::memory_order_relaxed));
}
}  // namespace

bool game_clock_paused() { return g_paused.load(std::memory_order_relaxed); }
uint64_t times_slept() { return g_times_slept.load(std::memory_order_relaxed); }

void game_clock_pause(bool on) {
    std::lock_guard lk(g_lock);
    if (on == g_paused.load(std::memory_order_relaxed)) return;
    const auto t = clock::now();
    take_off_sleep(t);
    if (on) g_paused_since = t;
    else g_skipped.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(t - g_paused_since).count(), std::memory_order_relaxed);
    g_paused.store(on, std::memory_order_release);
}

std::chrono::nanoseconds boot_clock_ahead() {
#if defined(__linux__)
    const auto read = [](clockid_t id) {
        timespec t{};
        clock_gettime(id, &t);
        return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
    };
    const int64_t steady = read(CLOCK_MONOTONIC);
    return std::chrono::nanoseconds(std::max<int64_t>(read(CLOCK_BOOTTIME) - steady, 0));
#else
    return std::chrono::nanoseconds(0);
#endif
}

void game_clock_beat(clock::Clock::time_point now, std::chrono::nanoseconds boot_ahead) {
    if (just_slept(now)) {
        const std::lock_guard lk(g_lock);
        take_off_sleep(now);
    }
    // Only forward: `now` may have been read before another reader's.
    int64_t seen = g_seen.load(std::memory_order_relaxed);
    while (ns_of(now) > seen && !g_seen.compare_exchange_weak(seen, ns_of(now), std::memory_order_release, std::memory_order_relaxed)) {
    }
    // Linux's steady clock stands still while the computer sleeps, so the game's
    // has nothing to leave out, but it did sleep. (A second: more than lies
    // between the readings of the two clocks. A pause isn't counted, as above.)
    if (const int64_t before = g_ahead.exchange(boot_ahead.count(), std::memory_order_relaxed);
        before >= 0 && boot_ahead.count() - before > 1'000'000'000 && !clock::is_virtual() && !g_paused.load(std::memory_order_relaxed))
        g_times_slept.fetch_add(1, std::memory_order_relaxed);
}

std::chrono::nanoseconds game_clock_stopped(clock::Clock::time_point now) {
    if (!g_paused.load(std::memory_order_acquire)) return std::chrono::nanoseconds(g_skipped.load(std::memory_order_relaxed));
    std::lock_guard lk(g_lock);
    int64_t ns = g_skipped.load(std::memory_order_relaxed);
    if (g_paused.load(std::memory_order_relaxed) && now > g_paused_since)
        ns += std::chrono::duration_cast<std::chrono::nanoseconds>(now - g_paused_since).count();
    return std::chrono::nanoseconds(ns);
}

uint64_t tsc_now(std::chrono::nanoseconds work) {
    // Start in game time, so a pause before the first read cannot underflow the counter.
    static const auto start = game_time();
    if (work.count()) clock::spend(work);
    const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(game_time() - start).count());
    return ns / 1000000000u * kTscHz + ns % 1000000000u * kTscHz / 1000000000u;
}

}  // namespace qilin::host

namespace qilin::rt {
// With virtual time each read is a little work, so a loop timing itself by
// the counter (XAPI's calibration against QueryPerformanceCounter) ends.
uint64_t rdtsc(uint32_t) {
    return host::tsc_now(host::clock::kRdtscCost);
}
}  // namespace qilin::rt
