#include "clock.hpp"
#include "host.hpp"

#include <chrono>
#include <cstdio>

int main() {
    using namespace std::chrono_literals;
    using namespace qilin::host;
    // The PC's sleep, on the real clock: a gap between the scheduler's
    // beats comes off the game's clock, once; the beats before don't.
    {
        const auto t = clock::now() + 24h;  // ahead of the real clock, which mustn't reach it
        game_clock_beat(t);
        game_clock_beat(t + 1ms);
        game_clock_beat(t + 4s);
        if (game_clock_stopped(t + 4s) != 0ns) return 6;
        game_clock_beat(t + 4s + 8h);
        if (game_clock_stopped(t + 4s + 8h) != 8h) return 7;
        game_clock_beat(t + 5s + 8h);
        game_clock_beat(t + 4s);  // an older reading takes nothing back
        if (game_clock_stopped(t + 5s + 8h) != 8h) return 8;
        // Linux: the steady clock stood still, the one since the boot didn't.
        const uint64_t slept = times_slept();
        game_clock_beat(t + 6s + 8h, 5ms);
        game_clock_beat(t + 6s + 8h + 1ms, 2h);
        game_clock_beat(t + 6s + 8h + 2ms, 2h);
        if (times_slept() != slept + 1 || game_clock_stopped(t + 6s + 8h + 2ms) != 8h) return 9;
    }
    clock::use_virtual();
    clock::spend(1ms);
    game_clock_pause(true);
    clock::spend(2ms);
    if (tsc_now() != 0) return 1;
    clock::spend(1ms);
    if (tsc_now() != 0) return 2;
    game_clock_pause(false);
    if (tsc_now() != 0) return 3;
    clock::spend(1ms);
    if (tsc_now() != 733333) return 4;
    const auto before = tsc_now();
    if (qilin::rt::rdtsc(0) <= before || qilin::rt::rdtsc(0) <= before + 14) return 5;
    // --prepare-shaders' clock: what is spent counts several times over, a wait's end doesn't.
    clock::use_virtual(8);
    const auto at = clock::now();
    clock::spend(1ms);
    if (clock::now() - at != 8ms) return 6;
    clock::advance_to(at + 10ms);
    if (clock::now() - at != 10ms) return 7;
    std::puts("tsc_test: passed");
}
