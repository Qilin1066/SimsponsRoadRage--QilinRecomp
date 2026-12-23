// The settings menu's logic that needs no window: the controller's Back and
// Start shortcut (menu_shortcut.hpp) and the frame-time overlay's figures
// (frame_times.hpp). Neither had a test; the shortcut's last fix (a release
// with no press tracked must not rearm it) is checked here.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "frame_times.hpp"
#include "menu_layout.hpp"
#include "menu_shortcut.hpp"
#include "screenshot_name.hpp"

namespace {

int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                                   \
        }                                                                                 \
    } while (0)

bool close_to(double a, double b) { return std::fabs(a - b) < 1e-3; }

constexpr bool kStart = true, kBack = false, kDown = true, kUp = false;

// The menu's text size: with the window, by its tighter side; readable on a
// dense screen where its lines still fit; never past its limits.
void menu_size() {
    using qilin::menu_scale;
    CHECK(close_to(menu_scale(1280, 720, 1), 1.25) && close_to(menu_scale(2560, 1440, 1), 2.5));
    CHECK(close_to(menu_scale(960, 2160, 1), 1.25));             // narrow and tall: by its width
    CHECK(close_to(menu_scale(320, 240, 1), 1.0) && close_to(menu_scale(7680, 4320, 1), 3.75));
    CHECK(menu_scale(1280, 720, 2) > 1.9 && menu_scale(1280, 720, 2) <= 2.0001);  // 200%: larger text in the same window
    CHECK(menu_scale(640, 480, 3) <= 1.0001);                    // too small for it: its lines first
    CHECK(close_to(menu_scale(0, 0, 0), 1.0));
}

// Two screenshots in a second don't take each other's place.
void screenshot_names() {
    std::vector<std::string> there;
    const auto take = [&] {
        there.push_back(qilin::screenshot_name(2026, 3, 9, 7, 5, 1, [&](const std::string& n) { return std::ranges::find(there, n) != there.end(); }));
        return there.back();
    };
    CHECK(take() == "2026-03-09 07-05-01.png");
    CHECK(take() == "2026-03-09 07-05-01 (2).png" && take() == "2026-03-09 07-05-01 (3).png");
    CHECK(qilin::screenshot_name(2026, 3, 9, 7, 5, 1, [](const std::string&) { return true; }).empty());
}

void menu_shortcut() {
    using qilin::MenuShortcut;
    // Back then Start on one controller: once, however long they're held
    // (SDL repeats no button presses, but a second press event must not count).
    {
        MenuShortcut m;
        CHECK(!m.button(1, kBack, kDown, false, true));
        CHECK(m.button(1, kStart, kDown, false, true));
        CHECK(!m.button(1, kStart, kDown, false, true));
        // Start let go and pressed again with Back still held: again.
        CHECK(!m.button(1, kStart, kUp, false, true));
        CHECK(m.button(1, kStart, kDown, false, true));
    }
    // Start then Back works the same.
    {
        MenuShortcut m;
        CHECK(!m.button(1, kStart, kDown, false, true));
        CHECK(m.button(1, kBack, kDown, false, true));
    }
    // Back on one controller and Start on another: no chord.
    {
        MenuShortcut m;
        CHECK(!m.button(1, kBack, kDown, false, true));
        CHECK(!m.button(2, kStart, kDown, false, true));
    }
    // With the menu open, Start alone closes it; Back alone doesn't.
    {
        MenuShortcut m;
        CHECK(m.button(1, kStart, kDown, true, true));
        CHECK(!m.button(2, kBack, kDown, true, true));
        CHECK(!m.button(3, kStart, kDown, false, true));  // closed: Start alone is the game's
    }
    // A press while the shortcut isn't allowed is used up: the chord it
    // starts doesn't fire until that button is let go and pressed again.
    {
        MenuShortcut m;
        CHECK(!m.button(1, kBack, kDown, false, false));
        CHECK(!m.button(1, kStart, kDown, false, true));
        CHECK(!m.button(1, kBack, kUp, false, true));
        CHECK(m.button(1, kBack, kDown, false, true));
    }
    // A release with no press tracked (its press came before a focus loss
    // cleared the state) doesn't rearm a used-up chord.
    {
        MenuShortcut m;
        CHECK(!m.button(1, kBack, kDown, false, false));
        CHECK(!m.button(1, kStart, kUp, false, true));  // unmatched
        CHECK(!m.button(1, kStart, kDown, false, true));
    }
    // clear() (focus lost) and remove() (controller gone) forget the presses.
    {
        MenuShortcut m;
        CHECK(!m.button(1, kBack, kDown, false, true));
        m.clear();
        CHECK(!m.button(1, kStart, kDown, false, true));
        CHECK(!m.button(2, kBack, kDown, false, true));
        m.remove(2);
        CHECK(!m.button(2, kStart, kDown, false, true));
    }
}

void frame_times() {
    using qilin::ui::FrameTimes;
    {
        FrameTimes t;
        CHECK(t.summary().frames == 0 && t.summary().fps == 0);
        // Nothing that isn't a positive, finite time is counted.
        t.add(0);
        t.add(-5);
        t.add(std::numeric_limits<double>::quiet_NaN());
        t.add(std::numeric_limits<double>::infinity());
        t.add(1e300);   // beyond a float
        t.add(1e-300);  // a float's zero
        CHECK(t.size() == 0);
    }
    // 1000 frames: 990 of 10 ms, 9 of 20 ms and one of 40 ms. The 1% low is
    // the mean of the slowest ten (22 ms), the 0.1% low the slowest one.
    {
        FrameTimes t;
        for (int i = 0; i < 1000; ++i) t.add(i == 500 ? 40.0 : (i % 100 == 7 && i < 900) ? 20.0 : 10.0);
        const auto s = t.summary();
        CHECK(s.frames == 1000);
        CHECK(close_to(s.average_ms, (990 * 10.0 + 9 * 20.0 + 40.0) / 1000));
        CHECK(close_to(s.fps, 1000 / s.average_ms));
        CHECK(close_to(s.worst_ms, 40));
        CHECK(close_to(s.low1_fps, 1000 / 22.0));
        CHECK(close_to(s.low01_fps, 1000 / 40.0));
    }
    // Fewer than 100 frames: the lows are the slowest frame.
    {
        FrameTimes t;
        for (double ms : {16.0, 17.0, 33.0, 16.0}) t.add(ms);
        const auto s = t.summary();
        CHECK(s.frames == 4 && close_to(s.worst_ms, 33) && close_to(s.low1_fps, 1000 / 33.0) && close_to(s.low01_fps, 1000 / 33.0));
    }
    // The window keeps the newest kWindow; recent() gives them oldest first.
    {
        FrameTimes t;
        for (size_t i = 1; i <= FrameTimes::kWindow + 100; ++i) t.add(double(i));
        CHECK(t.size() == FrameTimes::kWindow);
        const std::vector<float> last = t.recent(3);
        CHECK(last.size() == 3 && last[0] == float(FrameTimes::kWindow + 98) && last[2] == float(FrameTimes::kWindow + 100));
        CHECK(close_to(t.summary().worst_ms, double(FrameTimes::kWindow + 100)));
        CHECK(t.recent(FrameTimes::kWindow * 2).size() == FrameTimes::kWindow);
        t.clear();
        CHECK(t.size() == 0 && t.recent(5).empty());
    }
    // The summary is of the last 20 s by time, not a count of frames: at
    // 120 fps a slow frame 25 s ago is out of it, one 15 s ago in.
    {
        FrameTimes t;
        const double frame = 1000.0 / 120.0;
        for (int i = 0; i < 120 * 30; ++i) t.add(i == 120 * 5 ? 50.0 : i == 120 * 15 ? 30.0 : frame);
        CHECK(t.size() == 120 * 30);
        const auto s = t.summary();
        CHECK(s.frames >= 120 * 20 - 10 && s.frames <= 120 * 20);
        CHECK(close_to(s.worst_ms, 30));
    }
}

}  // namespace

int main() {
    menu_size();
    menu_shortcut();
    screenshot_names();
    frame_times();
    if (failures) {
        std::fprintf(stderr, "qilin_ui_logic_tests: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("qilin_ui_logic_tests: all passed\n");
    return 0;
}
