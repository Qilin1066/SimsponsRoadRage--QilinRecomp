// Arithmetic shared by NT waits and timers (sched.cpp). A guest interval is
// in 100 ns ticks: negative is relative to now, positive a system time (100
// ns since 1601, clock::system_time()'s). Every step saturates instead of
// overflowing, so INT64_MIN or a due time centuries away waits "for ever"
// rather than wrapping into the past. From GBTGhoulies--QilinRecomp 0.45.0.
#pragma once
#include <chrono>
#include <cstdint>
#include <vector>

namespace qilin::host::time {

using Clock = std::chrono::steady_clock;

// Ticks from now until `due`, given the system time now; 0 if it's past.
inline uint64_t interval_ticks(int64_t due, uint64_t system_now) {
    if (due < 0) return uint64_t{0} - uint64_t(due);  // INT64_MIN too: 2^63
    return uint64_t(due) > system_now ? uint64_t(due) - system_now : 0;
}
inline uint64_t add(uint64_t at, uint64_t ticks) { return ticks > UINT64_MAX - at ? UINT64_MAX : at + ticks; }
// `now` plus `ticks`, the clock's last instant if that is past it.
inline Clock::time_point deadline(Clock::time_point now, uint64_t ticks) {
    if (ticks > uint64_t(INT64_MAX) / 100) return Clock::time_point::max();
    const auto delta = std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(int64_t(ticks * 100)));
    return now > Clock::time_point::max() - delta ? Clock::time_point::max() : now + delta;
}
// A periodic timer's next due time after it fired at `due`: its phase kept,
// but the expirations missed while the host stalled run together into one
// rather than firing back to back.
inline uint64_t next_period(uint64_t due, uint64_t period, uint64_t now) {
    if (!period || due > now) return due;
    return add(now, period - (now - due) % period);
}

// ---- the PC's sleep
// The host's steady clock runs on while a Windows PC or a Mac sleeps. What
// reads the clock every few milliseconds, and finds it has moved on by more
// than this since it last did, was asleep (or stopped in a debugger).
inline constexpr std::chrono::seconds kSleptAfter{5};
template <class Duration>
constexpr bool slept(Duration since_last) { return since_last > kSleptAfter; }

// ---- the time zone
// When a zone changes its clocks, as the Xbox's settings and Windows' rules
// say it: the nth `weekday` (0 Sunday) of a month, 5 the last, at an hour of
// the local time before the change. Month 0: it never does.
struct ZoneDate {
    uint8_t month = 0, week = 0, weekday = 0, hour = 0;
    bool operator==(const ZoneDate&) const = default;
};
// Minutes, as Win32's TIME_ZONE_INFORMATION: UTC = local time + bias, plus
// the bias of the part of the year.
struct Zone {
    int32_t bias = 0, standard_bias = 0, daylight_bias = 0;
    ZoneDate standard, daylight;  // when each begins
    bool operator==(const Zone&) const = default;
};
inline ZoneDate zone_date(std::chrono::year_month_day day, uint32_t hour) {
    using namespace std::chrono;
    const unsigned d = unsigned(day.day()), days_in_month = unsigned(year_month_day_last(day.year(), month_day_last(day.month())).day());
    return {uint8_t(unsigned(day.month())), uint8_t(d + 7 > days_in_month ? 5 : (d - 1) / 7 + 1),
            uint8_t(weekday(sys_days(day)).c_encoding()), uint8_t(hour)};
}
// The zone of a system that only says its offset at a moment: `offset` gives
// the seconds east of UTC at a Unix time. The year `now` is in is searched
// for its two changes; the smaller offset is standard time, whatever the
// system calls it (Ireland's data has daylight saving in winter). A zone
// with none, or with more than two (a break for Ramadan), is its offset now.
template <class Offset>
Zone zone_from_offsets(Offset offset, int64_t now) {
    using namespace std::chrono;
    constexpr int64_t kDay = 86400;
    const auto year = year_month_day(floor<days>(sys_seconds(seconds(now)))).year();
    const int64_t from = sys_seconds(sys_days(year / January / 1)).time_since_epoch().count(),
                  to = sys_seconds(sys_days((year + years(1)) / January / 1)).time_since_epoch().count();
    struct Change {
        int64_t at;
        int32_t before, after;
    };
    std::vector<Change> changes;
    for (int64_t t = from; t < to; t += kDay) {
        const int32_t before = offset(t), after = offset(t + kDay);
        if (before == after) continue;
        int64_t low = t, high = t + kDay;  // changed by high, not by low
        while (high - low > 1) {
            const int64_t middle = low + (high - low) / 2;
            (offset(middle) == before ? low : high) = middle;
        }
        changes.push_back({high, before, after});
    }
    Zone z;
    if (changes.size() != 2 || changes[0].before != changes[1].after || changes[0].after != changes[1].before) {
        z.bias = -int32_t(offset(now)) / 60;
        return z;
    }
    for (const Change& c : changes) {
        const sys_seconds wall{seconds(c.at + c.before)};
        const auto day = floor<days>(wall);
        const ZoneDate date = zone_date(year_month_day(day), uint32_t(duration_cast<hours>(wall - day).count()));
        if (c.after < c.before) z.standard = date, z.bias = -c.after / 60;
        else z.daylight = date;
    }
    z.daylight_bias = -(changes[0].after > changes[0].before ? changes[0].after - changes[0].before
                                                             : changes[0].before - changes[0].after) / 60;
    return z;
}

}  // namespace qilin::host::time
