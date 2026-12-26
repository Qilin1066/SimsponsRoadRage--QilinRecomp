// sched::precise_wait_until: the last stretch of a frame's wait, to the
// frame's time within a few microseconds (sched.hpp). From GBTGhoulies.
#include "sched.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "clock.hpp"
#include "log.hpp"
#include "qilin/host/thread_priority.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#if defined(_WIN32)
namespace {
struct WaitTimer {
    HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    ~WaitTimer() { if (handle) CloseHandle(handle); }
};
}
#endif

namespace qilin::host::sched {

namespace {
std::atomic<bool> g_spare{false};
}

void spare_processor(bool spare) { g_spare.store(spare, std::memory_order_relaxed); }

std::chrono::microseconds next_spin(std::chrono::microseconds was, std::chrono::microseconds late, std::chrono::microseconds least) {
    const auto need = std::clamp(2 * late, least, std::chrono::microseconds(2000));
    return need > was ? need : was - (was - need) / 16;
}

void precise_wait_until(Clock::time_point t) {
    using namespace std::chrono;
    // Virtual time moves only as the guest does: nothing to wait for here.
    if (clock::is_virtual()) return;
    // Most of it asleep (a high-resolution timer on Windows, whose ordinary
    // sleeps end on the system's timer tick), the last 2 ms spinning: the
    // timer's short waits still ended up to 1.7 ms late in GBTGhoulies' self test.
#if defined(_WIN32)
    // Following its lateness instead, when the processor is to be spared: on a
    // computer busy with other programs that was half as long in GBTGhoulies,
    // and frames ended as punctually. (From the 2 ms each time that begins.)
    constexpr microseconds kSpin{2000};
    static thread_local microseconds spared = kSpin;
    const bool spare = g_spare.load(std::memory_order_relaxed);
    if (!spare) spared = kSpin;
    const microseconds spin = spared;
    if (const auto left = t - spin - Clock::now(); left > Clock::duration::zero()) {
        static thread_local WaitTimer timer;
        LARGE_INTEGER due;
        due.QuadPart = -std::max<long long>(1, duration_cast<nanoseconds>(left).count() / 100);  // relative, 100 ns units
        if (!timer.handle || !SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) ||
            WaitForSingleObject(timer.handle, INFINITE) != WAIT_OBJECT_0)
            std::this_thread::sleep_until(t - spin);
        if (spare) spared = next_spin(spin, duration_cast<microseconds>(Clock::now() - (t - spin)), microseconds(300));
    }
    // The spin keeps the processor, at a raised priority, rather than
    // yielding it at each look at the clock: on a machine busy with other
    // programs a yielded thread got no boost back, and waited for its turn
    // for up to 2.8 s (the system's rescue of starved threads comes after
    // about 4 s). At most 2 ms of it.
    if (Clock::now() < t) {
        const HANDLE self = GetCurrentThread();
        const int was = GetThreadPriority(self);
        const bool raised = was != THREAD_PRIORITY_ERROR_RETURN && was < THREAD_PRIORITY_HIGHEST && SetThreadPriority(self, THREAD_PRIORITY_HIGHEST);
        while (Clock::now() < t) YieldProcessor();
        if (raised) SetThreadPriority(self, was);
    }
#else
    // Asleep until a little before it, then looking at the clock: from twice
    // as long before as sleeps have lately ended late, 0.2 to 2 ms. Off
    // Windows they mostly end within a tenth of a millisecond, and 2 ms of
    // looking each frame was an eighth of a 60 Hz frame's processor time at
    // full load, on a battery too. A sleep that ends later counts at once;
    // one that ends sooner is followed over some 16 waits.
    static thread_local microseconds spin{2000};
    if (const auto wake = t - spin; Clock::now() < wake) {
        std::this_thread::sleep_until(wake);
        spin = next_spin(spin, duration_cast<microseconds>(Clock::now() - wake), microseconds(200));
    }
    while (Clock::now() < t) std::this_thread::yield();
#endif
}

void run_above_background() {
#if defined(_WIN32)
    if (!priorities_raised()) return;
    if (!SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS))
        qilin::log_error("qilin: the process's priority stays normal (error %lu)\n", (unsigned long)GetLastError());
#else
    raise_this_thread(ThreadRole::game);
#endif
}

void run_behind() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_DEFAULT, 0);
#else
    setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 4);  // (Linux: this thread's alone)
#endif
}

void run_on_time() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#else
    raise_this_thread(ThreadRole::clock);
#endif
}

}  // namespace qilin::host::sched
