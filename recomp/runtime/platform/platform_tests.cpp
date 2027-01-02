// The platform layer's reliability without a game disc, a window or a real
// controller: the player's files replaced whole (file_store), the settings
// across a replacement, a byte-order mark and an unreadable file, rumble
// stopped by the settings and at shutdown, a fifth controller taking the
// port a removed one leaves, and the sound output through an outage.
// From GBTGhoulies--QilinRecomp's platform_tests (0.44.0, 0.46.0).
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "../ui/mute_button.hpp"
#include "audio_out.hpp"
#include "cursor_timer.hpp"
#include "earlier_saves.hpp"
#include "file_store.hpp"
#include "file_worker.hpp"
#include "found_files.hpp"
#include "input.hpp"
#include "linux_pads.hpp"
#include "pause_rest.hpp"
#include "power_saving.hpp"
#include "quick_presses.hpp"
#include "wheel.hpp"
#include "window_place.hpp"
#include "path.hpp"
#include "settings.hpp"

namespace {
int failures = 0;
#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                                  \
        }                                                                                \
    } while (0)

struct Motors {
    Uint16 left = 0, right = 0;
};
bool SDLCALL rumble_motors(void* user, Uint16 left, Uint16 right) {
    *static_cast<Motors*>(user) = {left, right};
    return true;
}

// No temporary left behind in `folder` (file_store's ".tmp." siblings).
bool no_temporaries(const std::filesystem::path& folder) {
    for (const auto& entry : std::filesystem::directory_iterator(folder))
        if (qilin::utf8_path(entry.path().filename()).find(".tmp.") != std::string::npos) return false;
    return true;
}
}  // namespace

int main() {
    using namespace qilin::platform;
    namespace fs = std::filesystem;
    // A folder named outside every code page, as a player's may be.
    const fs::path root = fs::temp_directory_path() / qilin::native_path("qilin-roadrage-platform-\xc3\xa9-\xe4\xbf\x9d\xe5\xad\x98");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    {
        // One copy of the game at a time on a data folder (run.cpp): a second
        // lock on it is refused while it's held; let go, the lock file is gone
        // on Windows (none left behind after a run) and it can be taken again.
        const fs::path held = (fs::temp_directory_path() / "qilin-roadrage-lock-test").concat("-" + std::to_string(std::random_device{}()));
        fs::create_directories(held);
        std::string why;
        CHECK(lock_folder(held, "test.lock", 0, &why) && why.empty());
        CHECK(!lock_folder(held, "test.lock", 0, &why));
        CHECK(lock_folder(held / "missing" / "deeper", "test.lock", 0, &why) && !why.empty());  // can't be made: the game goes on
        CHECK(fs::exists(held / "test.lock"));
        unlock_folder();
#ifdef _WIN32
        CHECK(!fs::exists(held / "test.lock"));  // deleted on close
#endif
        CHECK(lock_folder(held, "test.lock", 0, &why) && why.empty());
        unlock_folder();
        std::error_code held_ec;
        fs::remove_all(held, held_ec);
    }

    {
        // The mouse's cursor over the game: hidden once the mouse has been
        // still for a moment, back as it moves, kept while the menu is up.
        CursorTimer cursor;
        CHECK(cursor.visible(0, false) && !cursor.visible(CursorTimer::kShownMs, false));
        cursor.moved(10000);
        CHECK(cursor.visible(10000 + CursorTimer::kShownMs - 1, false) && !cursor.visible(10000 + CursorTimer::kShownMs, false));
        CHECK(cursor.visible(60000, true) && cursor.visible(60001, false) && !cursor.visible(60000 + CursorTimer::kShownMs, false));
    }
    {
        // A press between two looks is held at the next one; not a bounce,
        // not at a full rate of looks, not after a long time without one.
        QuickPresses<8> quick;
        const std::bitset<8> none;
        CHECK(quick.look(none, 1000).none());
        quick.press(3);
        CHECK(quick.look(none, 1030).test(3) && quick.look(none, 1060).none());
        quick.press(3);
        CHECK(quick.look(none, 1070).none() && quick.look(none, 1100).none());
        std::bitset<8> held;
        held.set(2);
        CHECK(quick.look(held, 1130).none());
        quick.press(2);
        CHECK(quick.look(none, 1160).none());
        quick.press(1);
        CHECK(quick.look(none, 3000).none());
        quick.press(1), quick.drop();
        CHECK(quick.look(none, 3030).none());
    }
    {
        // A steering wheel's layout, by where its pedals rest.
        const auto has = [](const std::string& line, const char* part) { return line.contains(part); };
        const std::vector<int16_t> up{0, 32767, 32767, 32767}, down{-3, -32768, -32768}, middle{0, 0}, mixed{-32768, 0, 32767, -32768};
        std::string m = wheel_mapping("030000006d0400004fc2000000000000", "G29, wheel", 4, 25, 1, up);
        CHECK(m.starts_with("030000006d0400004fc2000000000000,G29  wheel,leftx:a0,"));
        CHECK(has(m, "righttrigger:~a1,") && has(m, "lefttrigger:~a2,") && !has(m, "a3") && has(m, "a:b0,") && has(m, "rightshoulder:b4,"));
        CHECK(has(m, "back:b8,") && has(m, "start:b9,") && !has(m, ":b6,") && has(m, "dpup:h0.1,"));
        m = wheel_mapping("0", "Wheel", 3, 8, 0, down);
        CHECK(has(m, "righttrigger:a1,") && has(m, "lefttrigger:a2,") && !has(m, "dpup") && !has(m, "start:"));
        m = wheel_mapping("0", "", 2, 6, 1, middle);
        CHECK(has(m, ",Steering wheel,") && has(m, "righttrigger:-a1,") && has(m, "lefttrigger:+a1,"));
        m = wheel_mapping("0", "Wheel", 4, 0, 0, mixed);
        CHECK(has(m, "righttrigger:~a2,") && has(m, "lefttrigger:a3,"));
    }
    {
        // The files written behind the game: in order, the newest of a slot
        // alone, what a job says handed back, a job that throws said too.
        FileWorker worker;
        std::atomic<bool> go{false};
        std::vector<int> ran;  // (the worker's alone until wait)
        worker.post([&]() -> std::string {
            while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return "first";
        });
        for (int n = 1; n <= 3; ++n) worker.post([&ran, n]() -> std::string { ran.push_back(n); return {}; }, kSettingsFileSlot);
        worker.post([]() -> std::string { throw std::runtime_error("disk gone"); });
        CHECK(!worker.wait(std::chrono::milliseconds(20)) && !worker.looks_idle());
        go = true;
        CHECK(worker.wait(std::chrono::seconds(5)) && ran == std::vector<int>{3} && worker.looks_idle());
        const auto notes = worker.take_notes();
        CHECK(notes.size() == 2 && notes[0] == "first" && notes[1].contains("disk gone") && worker.take_notes().empty());
    }
    {
        // An earlier state of a save out of the history: each file as it was
        // until then, by its copies' dates; the request kept for the next start.
        const fs::path data = root / "earlier", save = data / "partition1" / "UDATA" / "4541000d" / "00000001";
        const fs::path history = data / "save-history" / "partition1" / "UDATA" / "4541000d" / "00000001";
        const auto now = fs::file_time_type::clock::now();
        const auto put = [&](const fs::path& file, std::string_view bytes, int hours_ago) {
            fs::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << bytes;
            fs::last_write_time(file, now - std::chrono::hours(hours_ago));
        };
        put(save / "game.sav", "now", 1);
        put(save / "SaveMeta.xbx", std::string_view("N\0a\0m\0e\0=\0B\0a\0r\0t\0\r\0\n\0", 22), 9);
        put(history / "game.sav" / "1.bin", "older", 1);
        put(history / "game.sav" / "2.bin", "oldest", 5);
        put(history / "extra.sav" / "1.bin", "extra", 5);
        const auto list = earlier_saves(data);
        CHECK(list.size() == 2 && list[0].name == "Bart" && list[0].folder == "UDATA/4541000d/00000001" && list[0].before > list[1].before);
        CHECK(!list.empty() && list[0].when.size() == 16);
        std::string why;
        if (list.size() == 2) {
            const auto first = earlier_files(data, list[0], &why), second = earlier_files(data, list[1], &why);
            CHECK(first && first->size() == 1 && first->front().second == "older");
            CHECK(second && second->size() == 2 && std::ranges::any_of(*second, [](const auto& f) { return f.second == "oldest"; }));
            CHECK(!restore_asked(data) && ask_restore(data, list[1]) && restore_asked(data) && *restore_asked(data) == list[1]);
            cancel_restore(data);
            CHECK(!restore_asked(data));
            // The choice is the same moment whenever it is looked at, for a file of any fraction of a second (it was
            // one second or the next by when it was read, and the save given back was then another).
            bool same = true;
            for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1100); std::chrono::steady_clock::now() < until;) {
                const auto again = earlier_saves(data);
                const auto files = earlier_files(data, list[1], &why);
                same = same && again == list && files && files->size() == 2;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            CHECK(same);
        }
        // A clock set back between two savings: the copy made last is dated before the older ones, and is still the
        // newest. Savings a few seconds apart are choices of their own once half a minute is over.
        const fs::path clocked = root / "clocked", its = clocked / "save-history" / "partition1" / "UDATA" / "4541000d" / "00000001" / "game.sav";
        const auto dated = [&](const char* file, std::string_view bytes, int minutes_ago) {
            put(its / file, bytes, 0);
            fs::last_write_time(its / file, now - std::chrono::minutes(minutes_ago));
        };
        dated("1.bin", "newest", 120), dated("2.bin", "middle", 30), dated("3.bin", "first", 180);
        const auto by_number = earlier_saves(clocked);
        CHECK(by_number.size() == 3);
        for (size_t k = 0; k < by_number.size() && k < 3; ++k) {
            const auto state = earlier_files(clocked, by_number[k], &why);
            CHECK(state && state->front().second == (k == 0 ? "newest" : k == 1 ? "middle" : "first"));
        }
        fs::remove_all(clocked);
        const fs::path quick = root / "quick", often = quick / "save-history" / "partition1" / "UDATA" / "4541000d" / "00000001" / "game.sav";
        for (int n = 1; n <= 4; ++n) {
            put(often / (std::to_string(n) + ".bin"), "state " + std::to_string(n), 0);
            fs::last_write_time(often / (std::to_string(n) + ".bin"), now - std::chrono::seconds(20 * n));
        }
        const auto quickly = earlier_saves(quick);
        CHECK(quickly.size() == 2);
        if (quickly.size() == 2) {
            const auto newest = earlier_files(quick, quickly[0], &why);
            CHECK(newest && newest->front().second == "state 2");
        }
        EarlierSave elsewhere;
        elsewhere.folder = "UDATA/../..", elsewhere.before = 1;
        CHECK(!earlier_files(data, elsewhere, &why) && ask_restore(data, elsewhere) && !restore_asked(data));
    }
    {
        // The sound's cushion: it grows at the third gap within ten seconds,
        // to 160 ms at most, and comes down after ten minutes without one.
        GrownCushion g;
        uint64_t at = 1000;
        const auto bad = [&] { return g.dry(at += 100) || g.dry(at += 100) || g.dry(at += 100); };
        const auto minutes = [&](uint32_t n) {
            bool less = false;
            for (uint32_t k = 0; k < n * 60; ++k) less |= g.played(48000, 48000), at += 1000;
            return less;
        };
        CHECK(!minutes(30) && g.ms() == 0 && bad() && bad() && g.ms() == 40);
        CHECK(!minutes(9) && !g.dry(at) && !minutes(9) && minutes(1) && g.ms() == 20);
        CHECK(bad() && g.ms() == 40 && !minutes(19) && minutes(1) && minutes(20) && g.ms() == 0 && !minutes(60));
        for (int k = 0; k < 12; ++k) bad();
        CHECK(g.ms() == GrownCushion::kMostGrownMs);
        CHECK(AudioOut::cushion_for(0, 0) == 60 && AudioOut::cushion_for(480, 48000) == 60 && AudioOut::cushion_for(1920, 48000) == 100 &&
              AudioOut::cushion_for(48000, 48000) == 200);
    }
    // The settings: written, replaced (Windows too), read back; a BOM from an editor accepted.
    Settings s = default_settings();
    s.volume = 37;
    s.sound_device = "USB interface";
    CHECK(save_settings(root, s));
    s.volume = 62;
    CHECK(save_settings(root, s));
    CHECK(load_settings(root).volume == 62);
    CHECK(load_settings(root).sound_device == "USB interface");
    std::vector<std::string> warnings;
    CHECK(parse_settings("\xef\xbb\xbf[sound]\r\nvolume = 27\r\n", warnings).volume == 27 && warnings.empty());
    CHECK(no_temporaries(root));
    // A settings file that is there but can't be read (here a folder) gives
    // the defaults and is left as it is, never replaced with them.
    {
        const fs::path locked = root / "locked";
        fs::create_directories(settings_file(locked));
        CHECK(load_settings(locked).volume == default_settings().volume);
        CHECK(fs::is_directory(settings_file(locked)));
    }
    // A file with a line that can't be read (a hand edit, "vsync = of") is
    // kept as roadrage.ini.bak, as the next save leaves that line out; one
    // with only a newer version's setting (kept on save) isn't copied.
    {
        const fs::path edited = root / "edited", newer = root / "newer";
        fs::create_directories(edited);
        fs::create_directories(newer);
        std::ofstream(settings_file(edited), std::ios::binary) << "[display]\nvsync = of\n";
        std::ofstream(settings_file(newer), std::ios::binary) << "[display]\nhdr_glow = 3\n";
        fs::path backup = settings_file(edited), newer_backup = settings_file(newer);
        backup += ".bak";
        newer_backup += ".bak";
        CHECK(load_settings(edited).dropped_lines && !load_settings(newer).dropped_lines);
        std::string kept;
        CHECK(read_file(backup, kept) && kept.contains("vsync = of"));
        CHECK(!fs::exists(newer_backup));
        CHECK(no_temporaries(edited));
    }
    // Temporaries a crash left mid-write are removed at the next start; other
    // files, and temporaries in subfolders, are left alone.
    {
        const fs::path crashed = root / "crashed";
        fs::create_directories(crashed / "partition1");
        std::ofstream(crashed / ".qilin.tmp.write.123.0", std::ios::binary) << "half";
        std::ofstream(crashed / ".qilin.tmp.write.123.1", std::ios::binary) << "half";
        std::ofstream(crashed / "keep.bin", std::ios::binary) << "keep";
        std::ofstream(crashed / "partition1" / ".qilin.tmp.write.9.0", std::ios::binary) << "x";
        CHECK(remove_stale_temporaries(crashed) == 2);
        CHECK(fs::exists(crashed / "keep.bin") && fs::exists(crashed / "partition1" / ".qilin.tmp.write.9.0"));
        CHECK(!fs::exists(crashed / ".qilin.tmp.write.123.0") && remove_stale_temporaries(crashed) == 0);
        CHECK(remove_stale_temporaries(root / "no-such-folder") == 0);
    }

    // file_store: a destination that can't be replaced isn't, and leaves no temporary.
    const fs::path blocked = root / "blocked";
    fs::create_directory(blocked);
    CHECK(!atomic_write(blocked, "must fail"));
    CHECK(fs::is_directory(blocked));
    std::string unchanged = "untouched";
    CHECK(!read_file(blocked, unchanged) && unchanged == "untouched");
    CHECK(!read_file(root / "missing", unchanged) && unchanged == "untouched");
    CHECK(no_temporaries(root));
    // Copies (the save history's) stream past a chunk, keep every byte and
    // replace what was there; a failed one leaves the destination as it was.
    const fs::path source = root / qilin::native_path("source-\xc3\xa9.bin"), destination = root / "snapshot.bin";
    std::string contents(200003, '\0');
    for (size_t i = 0; i < contents.size(); ++i) contents[i] = char((i * 37 + i / 251) & 255);
    CHECK(atomic_write(source, contents));
    CHECK(atomic_copy(source, destination));
    std::string copied;
    CHECK(read_file(destination, copied) && copied == contents);
    CHECK(atomic_write(source, "new version") && atomic_copy(source, destination));
    CHECK(read_file(destination, copied) && copied == "new version");
    CHECK(!atomic_copy(root / "missing", destination));
    CHECK(read_file(destination, copied) && copied == "new version");
    CHECK(!atomic_copy(blocked, destination) && !atomic_copy(source, blocked));
    CHECK(read_file(destination, copied) && copied == "new version");
    CHECK(atomic_copy(destination, destination));  // onto itself: nothing changes
    CHECK(read_file(destination, copied) && copied == "new version");
    // One marked read-only (copied from a disc or an archive) is replaced all the same.
    fs::permissions(destination, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, ec);
    CHECK(atomic_write(destination, "over it"));
    CHECK(read_file(destination, copied) && copied == "over it");
    CHECK(atomic_write(source, "") && atomic_copy(source, destination));
    CHECK(fs::file_size(destination) == 0);
    CHECK(no_temporaries(root));
    fs::remove_all(root, ec);

    // The sticks' dead zone: within it the centre, beyond it the rest of the
    // travel stretched to the full range; none at 0.
    {
        auto zoned = [](int16_t x, int16_t y, uint32_t percent) {
            stick_dead_zone(&x, &y, percent);
            return std::array<int16_t, 2>{x, y};
        };
        CHECK((zoned(3000, -3000, 20) == std::array<int16_t, 2>{0, 0}));
        CHECK((zoned(32767, 0, 20) == std::array<int16_t, 2>{32767, 0}));
        CHECK((zoned(0, -32767, 20) == std::array<int16_t, 2>{0, -32767}));
        CHECK((zoned(16384, 0, 20) == std::array<int16_t, 2>{12288, 0}));
        CHECK((zoned(1234, -4321, 0) == std::array<int16_t, 2>{1234, -4321}));
        // A trigger's: at rest a little way in is at rest, and pressed fully is pressed fully.
        CHECK(trigger_dead_zone(40, 20) == 0 && trigger_dead_zone(255, 20) == 255 && trigger_dead_zone(255, 50) == 255);
        CHECK(trigger_dead_zone(153, 20) == 127 && trigger_dead_zone(40, 0) == 40);
        // A key steers over a while, straightens twice as fast, and goes to the other side from the middle.
        {
            SteadyTurn turn;
            (void)turn.turned(0, 200, 1000);
            CHECK(std::abs(turn.turned(32767, 200, 1050) - 8191) <= 1 && std::abs(turn.turned(32767, 200, 1100) - 16383) <= 1);
            CHECK(turn.turned(32767, 200, 1190) < 32767 && turn.turned(32767, 200, 1250) == 32767 && turn.turned(32767, 200, 9000) == 32767);
            CHECK(std::abs(turn.turned(0, 200, 9050) - 16383) <= 1 && turn.turned(-32767, 200, 9060) == 0 && turn.turned(-32767, 200, 9110) < -8000);
            CHECK(turn.turned(0, 200, 9300) == 0);
        }
        // Leaned to the right (its right side down, gravity's answer to the left) steers right; two degrees are still none.
        CHECK(tilt_steer(0, 9.8f, 35) == 0 && tilt_steer(-0.3f, 9.8f, 35) == 0 && tilt_steer(-9.0f, 9.8f, 35) == 32767 && tilt_steer(9.0f, 9.8f, 35) == -32767);
        CHECK(std::abs(tilt_steer(-9.8f * 0.31730f, 9.8f, 35) - 16383) < 40 && tilt_steer(-5, 0, 35) == 0 && tilt_steer(-5, 9.8f, 0) == 0);
        // A phone on its side: the screen's right is its bottom with its right side up, else its top.
        CHECK(phone_side(-3, true) == 3 && phone_side(-3, false) == -3);
        // The gas that stays down: on at a press, off at the next, as pressed outside a race, and let go as it ends.
        {
            Latch gas;
            CHECK(gas.held(true, false) && !gas.held(false, false));
            CHECK(!gas.held(false, true) && gas.held(true, true) && gas.held(true, true) && gas.held(false, true) && !gas.held(true, true) && !gas.held(false, true));
            CHECK(gas.held(true, true) && gas.held(false, true) && !gas.held(false, false) && !gas.held(false, true));
        }
        // A controller's Share button saves a screenshot, unless it has something else to do, or is a PS5's microphone button.
        CHECK(qilin::ui::screenshot_button(SDL_GAMEPAD_BUTTON_MISC1, SDL_GAMEPAD_TYPE_XBOXONE, false) && !qilin::ui::screenshot_button(SDL_GAMEPAD_BUTTON_MISC1, SDL_GAMEPAD_TYPE_XBOXONE, true));
        CHECK(!qilin::ui::screenshot_button(SDL_GAMEPAD_BUTTON_MISC1, SDL_GAMEPAD_TYPE_PS5, false) && !qilin::ui::screenshot_button(SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_TYPE_XBOXONE, false));
        // The mouse's buttons by name, in any case, beside the keys.
        CHECK(key_number("mouse right") == kMouseKeyBase + 2 && key_number("Space") == SDL_SCANCODE_SPACE && key_number("Mouse") == 0);
    }

    // The controllers' buttons moved (the settings menu's Controls): each
    // control reads the one it's given, sticks and triggers as buttons past a
    // quarter of the way, buttons as sticks and triggers fully; unchanged
    // with the defaults.
    {
        PadState raw;
        raw.connected = true;
        raw.analog[kPadA] = 255;
        raw.analog[kPadRightTrigger] = 40;
        raw.buttons = kPadStart;
        raw.thumbs[0] = -32768;
        raw.thumbs[1] = 12000;
        CHECK(remap_pad(raw, default_pad_map()) == raw);
        {   // A paddle in a control's place.
            PadMap paddles = default_pad_map();
            paddles[kCtlA] = kExtraPaddle2, paddles[kCtlStart] = kExtraMisc;
            PadState back{};
            back.connected = true;
            back.extras = uint8_t(1u << (kExtraPaddle2 - kExtraPaddle1) | 1u << (kExtraMisc - kExtraPaddle1));
            const PadState got = remap_pad(back, paddles);
            CHECK(got.analog[kPadA] == 255 && (got.buttons & kPadStart) && got.analog[kPadB] == 0);
        }
        PadMap map = default_pad_map();
        map[kCtlA] = kCtlB;                 // A on B (not pressed), B on A
        map[kCtlB] = kCtlA;
        map[kCtlUp] = kCtlLeftStickLeft;    // the d-pad's up on the stick pushed left
        map[kCtlDown] = kCtlRightTrigger;   // a trigger pulled too little to press a button
        map[kCtlLeftTrigger] = kCtlStart;   // the left trigger on Start
        map[kCtlStart] = kControlCount;     // Start on nothing
        map[kCtlLeftStickLeft] = kCtlLeftStickRight;
        map[kCtlLeftStickRight] = kCtlLeftStickLeft;
        const PadState moved = remap_pad(raw, map);
        CHECK(moved.connected && moved.analog[kPadA] == 0 && moved.analog[kPadB] == 255 && moved.analog[kPadLeftTrigger] == 255);
        CHECK(moved.analog[kPadRightTrigger] == 40 && moved.buttons == kPadUp);
        CHECK(moved.thumbs[0] == 32767 && moved.thumbs[1] == 12000);
        // A trigger given a button, resting at the line, doesn't chatter: pressed
        // from a quarter, held down to three sixteenths, let go below.
        PadMap on_trigger = default_pad_map();
        on_trigger[kCtlStart] = kCtlRightTrigger;
        PadState t;
        t.connected = true;
        t.analog[kPadRightTrigger] = 60;  // under a quarter (64)
        CHECK(!(remap_pad(t, on_trigger).buttons & kPadStart));
        t.analog[kPadRightTrigger] = 70;
        const uint16_t down = remap_pad(t, on_trigger).buttons;
        CHECK(down & kPadStart);
        t.analog[kPadRightTrigger] = 55;  // back under a quarter, above three sixteenths (48)
        CHECK(remap_pad(t, on_trigger, down).buttons & kPadStart);
        CHECK(!(remap_pad(t, on_trigger).buttons & kPadStart));  // (not held before: not pressed)
        t.analog[kPadRightTrigger] = 40;
        CHECK(!(remap_pad(t, on_trigger, down).buttons & kPadStart));
    }

    // The window's place (window.txt): read back, refused when it isn't one,
    // and fitted to the screens there are now.
    {
        const WindowPlace kept{{100, 80, 1280, 720}, true};
        const auto back = parse_place(place_text(kept));
        CHECK(back && *back == kept);
        CHECK(!parse_place("") && !parse_place("1 2 3 4 normal") && !parse_place("0 0 800 600 sideways"));
        const PlaceRect screens[] = {{0, 0, 1920, 1040}, {1920, 0, 2560, 1400}};
        CHECK(fit_place({100, 80, 1280, 720}, screens) == (PlaceRect{100, 80, 1280, 720}));      // whole, as it was
        CHECK(fit_place({2000, 100, 1600, 900}, screens) == (PlaceRect{2000, 100, 1600, 900}));  // on the second screen
        const PlaceRect gone = fit_place({5000, 100, 1280, 720}, screens);                      // its screen unplugged
        CHECK(gone.w == 1280 && gone.h == 720 && gone.x >= 0 && gone.x + gone.w <= 1920);
        const PlaceRect big = fit_place({0, 0, 4000, 3000}, std::span(screens, 1));              // larger than the screen
        CHECK(big.w <= 1920 && big.h <= 1040 && big.x >= 0 && big.y >= 32);
        const PlaceRect off = fit_place({-1250, 300, 1280, 720}, screens);                       // nearly off the left edge
        CHECK(off.x + off.w >= 100 && off.y == 300);
    }

    // Linux's list of input devices: the controllers in it (a "js" handler and
    // a gamepad's or joystick's first button), not keyboards or mice.
    {
        const char* list =
            "I: Bus=0003 Vendor=045e Product=028e Version=0110\n"
            "N: Name=\"Microsoft X-Box 360 pad\"\n"
            "H: Handlers=event21 js0 \n"
            "B: KEY=7cdb000000000000 0 0 0 0\n"
            "\n"
            "I: Bus=0003 Vendor=046d Product=c52b Version=0111\n"
            "N: Name=\"Logitech Keyboard\"\n"
            "H: Handlers=sysrq kbd event3 \n"
            "B: KEY=1000000000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe\n";
        const auto pads = listed_pads(list);
        CHECK(pads.size() == 1 && pads[0].name == "Microsoft X-Box 360 pad" && pads[0].event == "event21" && pads[0].vendor == 0x045e && pads[0].product == 0x028e);
        // One the account may not read, with another controller there; not the one SDL has.
        std::vector<ListedPad> two = pads;
        two.push_back({"Wireless Controller", "event9", 0x054c, 0x0ce6}), two.push_back({"Wireless Controller", "event11", 0x054c, 0x0ce6});
        const auto all = [](const std::string&) { return true; };
        CHECK(unreadable_pads(two, {{uint16_t(0x045e), uint16_t(0x028e)}}, all) == std::vector<std::string>{"Wireless Controller"});
        CHECK(unreadable_pads(two, {}, all).size() == 2 && unreadable_pads(two, {}, [](const std::string& e) { return e == "event21"; }).size() == 1);
    }

    // Rumble: set, stopped when the setting goes off, by the settings menu,
    // and when the controllers go (the player's shutdown).
    CHECK(SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS));
    Motors motors;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Road Rage test controller";
    desc.userdata = &motors;
    desc.Rumble = rumble_motors;
    const SDL_JoystickID first = SDL_AttachVirtualJoystick(&desc);
    CHECK(first && SDL_IsGamepad(first));
    {
        Input input;
        CHECK(input.start());
        {
            // The player's gamecontrollerdb.txt saved by Notepad as "Unicode" (UTF-16), or with a UTF-8 mark: read as the text it is
            // (SDL finds no layout in the one, and not the first in the other).
            const auto file = std::filesystem::temp_directory_path() / (std::to_string(std::random_device{}()) + "-qilin-gamecontrollerdb-marked.txt");
            const std::string rest = ",Marked pad,a:b1,start:b0,platform:" + std::string(SDL_GetPlatform()) + ",\r\n";
            std::string wide = "\xFF\xFE";
            for (const char ch : "03000000fe0000007e51000000000000" + rest) (wide += ch) += '\0';
            CHECK(atomic_write(file, wide) && input.add_mappings(file) == 1);
            CHECK(atomic_write(file, "\xEF\xBB\xBF" "03000000fd0000007e51000000000000" + rest) && input.add_mappings(file) == 1);
            std::error_code gone;
            std::filesystem::remove(file, gone);
        }
        input.set_keys(default_settings().keys);
        CHECK(hold_key("Space", true));
        CHECK(input.state(0).analog[kPadA] == 255);
        CHECK(hold_key("Space", false));
        input.rumble(0, 12345, 23456);
        CHECK(motors.left == 12345 && motors.right == 23456);
        // The motors run until the game changes them, as XInputSetState's do:
        // still on well after a moment (SDL ends a rumble when its time is up).
        SDL_Delay(400);
        SDL_UpdateJoysticks();
        CHECK(motors.left == 12345 && motors.right == 23456);
        input.set_rumble_strength(50);
        CHECK(motors.left == 6172 && motors.right == 11728);
        input.set_rumble_strength(0);
        CHECK(!motors.left && !motors.right);
        input.set_rumble_strength(100);
        CHECK(motors.left == 12345 && motors.right == 23456);
        input.set_rumble(false);
        CHECK(!motors.left && !motors.right);
        input.set_rumble(true);
        input.rumble(0, 23456, 12345);
        input.stop_rumble();  // the settings menu opening, a run ending
        CHECK(!motors.left && !motors.right);
        input.rumble(0, 12345, 23456);
    }
    CHECK(!motors.left && !motors.right);  // the controllers closed
    // A fifth controller, left out while all four ports are taken, takes the
    // port the one unplugged leaves, without being plugged in again.
    {
        std::array<SDL_JoystickID, 4> extra{};
        for (SDL_JoystickID& joystick : extra) joystick = SDL_AttachVirtualJoystick(&desc);
        Input input;
        CHECK(input.start() && input.connected_ports() == 15);
        auto pump = [&] {
            SDL_Event e;
            while (SDL_PollEvent(&e)) input.on_event(e);
        };
        pump();
        CHECK(SDL_DetachVirtualJoystick(first));
        pump();
        CHECK(input.connected_ports() == 15);  // the fifth took port 1
        SDL_Joystick* fifth = SDL_OpenJoystick(extra.back());
        CHECK(fifth != nullptr);
        if (fifth) {
            CHECK(SDL_SetJoystickVirtualButton(fifth, SDL_GAMEPAD_BUTTON_SOUTH, true));
            SDL_UpdateJoysticks();
            pump();
            CHECK(input.state(0).analog[kPadA] == 255);
            CHECK(input.state(1).analog[kPadA] == 0);
            // Without the window's focus the pad reads idle (still connected)
            // and its motors rest; a scripted key still counts; with the
            // focus back both work again.
            SDL_Event focus{};
            focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            input.rumble(0, 100, 200);
            CHECK(motors.left == 100 && motors.right == 200);
            input.on_event(focus);
            CHECK(!motors.left && !motors.right);
            CHECK(input.state(0).connected && input.state(0).analog[kPadA] == 0);
            input.rumble(0, 100, 200);
            CHECK(!motors.left && !motors.right);
            input.set_keys(default_settings().keys);
            CHECK(hold_key("Space", true) && input.state(0).analog[kPadA] == 255 && hold_key("Space", false));
            CHECK(input.state(0).analog[kPadA] == 0);
            focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
            input.on_event(focus);
            CHECK(input.state(0).analog[kPadA] == 255);
            // The game's rumble, kept while the motors rested, is taken up
            // again with the focus (it stayed off until the game set it
            // again); so too after the settings menu's pause, with what the
            // game asked for meanwhile.
            CHECK(motors.left == 100 && motors.right == 200);
            input.pause_rumble(true);
            CHECK(!motors.left && !motors.right);
            input.rumble(0, 300, 400);
            CHECK(!motors.left && !motors.right);
            input.pause_rumble(false);
            CHECK(motors.left == 300 && motors.right == 400);
            input.set_rumble(false);
            CHECK(!motors.left && !motors.right);
            input.set_rumble(true);
            CHECK(motors.left == 300 && motors.right == 400);
            input.rumble(0, 0, 0);
            CHECK(!motors.left && !motors.right);
            // The settings menu closed with A still down (on its Close
            // button): the game doesn't see it until it's let go and
            // pressed again; the sticks read as they are meanwhile.
            CHECK(SDL_SetJoystickVirtualAxis(fifth, SDL_GAMEPAD_AXIS_LEFTX, 32767));
            SDL_UpdateJoysticks();
            pump();
            input.hold_until_released();
            CHECK(input.state(0).connected && input.state(0).analog[kPadA] == 0 && input.state(0).thumbs[0] == 32767);
            // (A, which hangs, holds back no other.)
            CHECK(SDL_SetJoystickVirtualButton(fifth, SDL_GAMEPAD_BUTTON_EAST, true));
            SDL_UpdateJoysticks();
            pump();
            CHECK(input.state(0).analog[kPadA] == 0 && input.state(0).analog[kPadB] == 255);
            CHECK(SDL_SetJoystickVirtualButton(fifth, SDL_GAMEPAD_BUTTON_EAST, false));
            CHECK(SDL_SetJoystickVirtualButton(fifth, SDL_GAMEPAD_BUTTON_SOUTH, false));
            CHECK(SDL_SetJoystickVirtualAxis(fifth, SDL_GAMEPAD_AXIS_LEFTX, 0));
            SDL_UpdateJoysticks();
            pump();
            CHECK(input.state(0).analog[kPadA] == 0);
            CHECK(SDL_SetJoystickVirtualButton(fifth, SDL_GAMEPAD_BUTTON_SOUTH, true));
            SDL_UpdateJoysticks();
            pump();
            CHECK(input.state(0).analog[kPadA] == 255);
            SDL_CloseJoystick(fifth);
        }
        for (SDL_JoystickID joystick : extra) CHECK(SDL_DetachVirtualJoystick(joystick));
        pump();
        CHECK(input.connected_ports() == 1);  // the keyboard's alone
    }
    // A controller plugged in again takes up the rumble the game still holds
    // on port 1, which it never sees unplugged (the keyboard is there); one on
    // another port, which the game opens anew, starts at rest.
    // (First a controller that senses its lean: steered by it in a race alone, and only where the setting has it.)
    {
        SDL_VirtualJoystickDesc sensing = desc;
        const SDL_VirtualJoystickSensorDesc accel{SDL_SENSOR_ACCEL, 100.0f};
        sensing.nsensors = 1, sensing.sensors = &accel;
        const SDL_JoystickID pad = SDL_AttachVirtualJoystick(&sensing);
        Input input;
        CHECK(input.start() && input.connected_ports() == 1);
        input.set_tilt_steering(35);
        SDL_Joystick* const stick = SDL_OpenJoystick(pad);
        const float right_down[3] = {-9.0f, 3.9f, 0};
        const auto lean = [&] {
            CHECK(stick && SDL_SendJoystickVirtualSensorData(stick, SDL_SENSOR_ACCEL, SDL_GetTicksNS(), right_down, 3));
            SDL_UpdateJoysticks();
            return input.state(0).thumbs[0];
        };
        CHECK(lean() == 0);
        input.steering_wanted(true);
        CHECK(lean() == 32767);
        input.set_tilt_steering(0);
        CHECK(lean() == 0);
        input.set_gas_latch(1);
        const auto press = [&](bool down) {
            CHECK(SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, down));
            SDL_UpdateJoysticks();
            return input.state(0).analog[kPadA];
        };
        CHECK(press(true) == 255 && press(false) == 255 && press(true) == 0 && press(false) == 0 && press(true) == 255);
        input.steering_wanted(false);
        CHECK(press(false) == 0);
        SDL_CloseJoystick(stick);
        SDL_DetachVirtualJoystick(pad);
    }
    {
        std::array<SDL_JoystickID, 2> pads{SDL_AttachVirtualJoystick(&desc), SDL_AttachVirtualJoystick(&desc)};
        Input input;
        CHECK(input.start() && input.connected_ports() == 3);
        auto pump = [&] {
            SDL_Event e;
            while (SDL_PollEvent(&e)) input.on_event(e);
        };
        const auto replug = [&](uint32_t port) {
            const size_t k = input.port_of(uint32_t(pads[0])) == int(port) ? 0 : 1;
            CHECK(SDL_DetachVirtualJoystick(pads[k]));
            pump();
            motors = {};
            pads[k] = SDL_AttachVirtualJoystick(&desc);
            pump();
            CHECK(input.port_of(uint32_t(pads[k])) == int(port));
        };
        pump();
        input.rumble(0, 300, 400);
        replug(0);
        CHECK(motors.left == 300 && motors.right == 400);
        input.rumble(0, 0, 0);
        replug(0);
        CHECK(!motors.left && !motors.right);
        input.rumble(1, 500, 600);
        CHECK(motors.left == 500 && motors.right == 600);
        // Player 2's controller made player 1's: they change places, each port keeps its rumble, and there is none to change with at port 3.
        {
            const int of_first = input.port_of(uint32_t(pads[0])), of_second = input.port_of(uint32_t(pads[1]));
            const uint64_t second_was = input.connection_id(1);
            CHECK(!input.make_first(0) && !input.make_first(2) && !input.make_first(9) && input.make_first(1));
            CHECK(input.port_of(uint32_t(pads[0])) == of_second && input.port_of(uint32_t(pads[1])) == of_first && input.connection_id(1) != second_was);
            CHECK(input.make_first(1) && input.connection_id(1) == second_was);
            motors = {};
            input.rumble(1, 510, 610);
            CHECK(motors.left == 510 && motors.right == 610);
            input.rumble(1, 500, 600);
        }
        replug(1);
        CHECK(!motors.left && !motors.right);
        for (SDL_JoystickID joystick : pads) CHECK(SDL_DetachVirtualJoystick(joystick));
        pump();
    }
    // The keyboard given to player 2: that port's controller while port 1 has
    // a real one, and player 1 again without one. The rumble tried from the
    // settings menu runs under its pause, at the strength set, and ends.
    {
        const SDL_JoystickID pad = SDL_AttachVirtualJoystick(&desc);
        Input input;
        CHECK(input.start());
        input.set_keys(default_settings().keys);
        CHECK(hold_key("Space", true));
        CHECK(input.keyboard_port() == 0 && input.connected_ports() == 1 && input.state(0).analog[kPadA] == 255);
        // Two at one keyboard: the arrows are controller 2's alone, and controller 1's again without it.
        CHECK(hold_key("Left", true) && (input.state(0).buttons & kPadLeft) && !input.connection_id(1));
        input.set_second_keys(true);
        CHECK(input.connected_ports() == 3 && !(input.state(0).buttons & kPadLeft) && input.state(0).analog[kPadA] == 255);
        CHECK((input.state(1).buttons & kPadLeft) && !input.state(1).analog[kPadA] && hold_key("Right Ctrl", true) && input.state(1).analog[kPadA] == 255);
        for (const char* key : {"Right Ctrl", "Keypad 0", "/", "Keypad .", "Right Shift", ".", "Keypad Enter", "'"}) CHECK(hold_key(key, false));
        // Gentle steering: in a race the arrows turn the stick, both players'; in a menu they stay the D-pad.
        input.set_keyboard_steering(200);
        CHECK(!input.state(1).thumbs[0] && (input.state(1).buttons & kPadLeft));
        input.steering_wanted(true);
        (void)input.state(1);
        SDL_Delay(50);
        const PadState gentle = input.state(1);
        CHECK(!(gentle.buttons & kPadLeft) && gentle.thumbs[0] < 0 && gentle.thumbs[0] > -32767);
        input.set_second_keys(false);
        (void)input.state(0);
        SDL_Delay(50);
        CHECK(!(input.state(0).buttons & kPadLeft) && input.state(0).thumbs[0] < 0);
        input.steering_wanted(false), input.set_keyboard_steering(0), input.set_second_keys(true);
        // A tap shorter than the time between two of the game's looks is theirs too, once.
        {
            SDL_Event tap{};
            tap.type = SDL_EVENT_KEY_DOWN, tap.key.scancode = SDL_SCANCODE_DOWN;
            (void)input.state(1);
            SDL_Delay(30);
            input.on_event(tap);
            CHECK((input.state(1).buttons & kPadDown) && !(input.state(0).buttons & kPadDown));
            SDL_Delay(30);
            CHECK(!(input.state(1).buttons & kPadDown));
        }
        input.set_second_keys(false);
        CHECK(input.connected_ports() == 1 && (input.state(0).buttons & kPadLeft) && hold_key("Left", false));
        input.set_keyboard_port(1);
        CHECK(input.keyboard_port() == 1 && input.connected_ports() == 3);
        CHECK(input.has_controller(0) && !input.has_controller(1));
        CHECK(input.state(0).connected && input.state(0).analog[kPadA] == 0);
        CHECK(input.state(1).connected && input.state(1).analog[kPadA] == 255);
        CHECK(!input.state(2).connected && !input.connection_id(2));
        const uint64_t keyboard_id = input.connection_id(1);
        auto pump = [&] {
            SDL_Event e;
            while (SDL_PollEvent(&e)) input.on_event(e);
        };
        const SDL_JoystickID second = SDL_AttachVirtualJoystick(&desc);  // joins the keyboard on port 2
        pump();
        CHECK(input.port_of(uint32_t(second)) == 1 && input.connection_id(1) != keyboard_id && input.state(1).analog[kPadA] == 255);
        CHECK(SDL_DetachVirtualJoystick(second));
        pump();
        CHECK(input.connection_id(1) == keyboard_id);

        motors = {};
        input.rumble(0, 300, 400);
        input.pause_rumble(true);
        CHECK(!motors.left && !motors.right);
        input.set_rumble_strength(50);
        input.try_rumble();
        CHECK(motors.left == 0x6000 && motors.right == 0x6000);
        input.keep_rumbling();
        CHECK(motors.left == 0x6000);
        SDL_Delay(450);
        input.keep_rumbling();
        CHECK(!motors.left && !motors.right);
        input.try_rumble(1);  // (another's)
        CHECK(!motors.left);
        input.try_rumble(0);
        CHECK(motors.left == 0x6000 && motors.right == 0x6000);
        SDL_Delay(450);
        input.keep_rumbling();
        CHECK(!motors.left && !motors.right);
        input.pause_rumble(false);
        CHECK(motors.left == 150 && motors.right == 200);

        CHECK(SDL_DetachVirtualJoystick(pad));
        pump();
        CHECK(input.keyboard_port() == 0 && input.connected_ports() == 1);
        CHECK(input.state(0).analog[kPadA] == 255 && !input.state(1).connected);
        CHECK(hold_key("Space", false));
    }
    // A fifth controller made controller 1: the one that was waits, and takes the port the next one unplugged leaves.
    {
        std::array<SDL_JoystickID, 5> pads{};
        for (SDL_JoystickID& pad : pads) pad = SDL_AttachVirtualJoystick(&desc);
        Input input;
        CHECK(input.start() && input.connected_ports() == 15);
        uint32_t waiting = 0, was_first = 0;
        for (const SDL_JoystickID pad : pads) {
            if (input.port_of(uint32_t(pad)) < 0) waiting = uint32_t(pad);
            if (input.port_of(uint32_t(pad)) == 0) was_first = uint32_t(pad);
        }
        CHECK(waiting && was_first && !input.make_first_id(0xFFFF) && !input.make_first_id(was_first) && input.make_first_id(waiting));
        CHECK(input.port_of(waiting) == 0 && input.port_of(was_first) == -1 && input.connected_ports() == 15);
        CHECK(SDL_DetachVirtualJoystick(SDL_JoystickID(waiting)));
        SDL_Event e;
        while (SDL_PollEvent(&e)) input.on_event(e);
        CHECK(input.port_of(was_first) == 0);
        for (const SDL_JoystickID pad : pads)
            if (uint32_t(pad) != waiting) CHECK(SDL_DetachVirtualJoystick(pad));
    }
    // A controller with Nintendo's letters: by where its buttons are, or by what is on them.
    {
        const SDL_JoystickID pad = SDL_AttachVirtualJoystick(&desc);
        Input input;
        CHECK(input.start());
        SDL_Joystick* const stick = SDL_OpenJoystick(pad);
        char guid[33]{};
        SDL_GUIDToString(SDL_GetJoystickGUIDForID(pad), guid, sizeof guid);
        const auto with = [&](const char* face) { return SDL_SetGamepadMapping(pad, (std::string(guid) + ",Letters," + face + "a:b0,b:b1,x:b2,y:b3,start:b6,").c_str()); };
        const auto read = [&](int button) {
            CHECK(SDL_SetJoystickVirtualButton(stick, button, true));
            SDL_UpdateJoysticks();
            const PadState held = input.state(0);
            CHECK(SDL_SetJoystickVirtualButton(stick, button, false));
            SDL_UpdateJoysticks();
            return held.analog[kPadA] ? 'A' : held.analog[kPadB] ? 'B' : held.analog[kPadX] ? 'X' : held.analog[kPadY] ? 'Y' : '-';
        };
        CHECK(stick && with("face:bayx,") && read(0) == 'A' && read(1) == 'B' && read(2) == 'X' && read(3) == 'Y');
        input.set_face_letters(true);
        CHECK(read(0) == 'B' && read(1) == 'A' && read(2) == 'Y' && read(3) == 'X');
        CHECK(with("face:abxy,") && read(0) == 'A' && read(1) == 'B' && read(2) == 'X' && read(3) == 'Y');
        CHECK(SDL_SetGamepadMapping(pad, nullptr));
        SDL_CloseJoystick(stick);
        CHECK(SDL_DetachVirtualJoystick(pad));
    }
    // A joystick SDL has no layout for: named, and given the usual one, kept beside what the player's file has.
    {
        std::string m = joystick_mapping("0123", "Pad, USB", 6, 12, 1, std::vector<int16_t>{0, 0, -32768, 0, 0, -32768});
        CHECK(m.starts_with("0123,Pad  USB,leftx:a0,lefty:a1,lefttrigger:a2,rightx:a3,righty:a4,righttrigger:a5,a:b0,") && m.contains("back:b6,start:b7,") && m.ends_with("dpleft:h0.8,"));
        m = joystick_mapping("0", "", 4, 12, 0, std::vector<int16_t>(4));
        CHECK(m.contains("Controller") && m.contains("righty:a3,") && m.contains("lefttrigger:b6,righttrigger:b7,back:b8,start:b9,") && !m.contains("dpup"));
        SDL_VirtualJoystickDesc plain = desc;
        plain.type = SDL_JOYSTICK_TYPE_UNKNOWN, plain.naxes = 4, plain.nbuttons = 12, plain.name = "Twin USB Joystick", plain.vendor_id = 0x1234, plain.product_id = 0x4321;
        const SDL_JoystickID joystick = SDL_AttachVirtualJoystick(&plain);
        const auto file = std::filesystem::temp_directory_path() / (std::to_string(std::random_device{}()) + "-qilin-gamecontrollerdb-unknown.txt");
        Input input;
        CHECK(input.start() && !input.has_controller(0) && input.unknown_pads().size() == 1 && input.unknown_pads()[0].name == "Twin USB Joystick");
        CHECK(atomic_write(file, "# the player's own") && !input.use_unknown(0xFFFF, file) && input.use_unknown(uint32_t(joystick), file));
        CHECK(input.unknown_pads().empty() && input.port_of(uint32_t(joystick)) == 0);
        SDL_Joystick* const stick = SDL_OpenJoystick(joystick);
        CHECK(stick && SDL_SetJoystickVirtualButton(stick, 9, true));
        SDL_UpdateJoysticks();
        CHECK(input.state(0).buttons == kPadStart);
        SDL_CloseJoystick(stick);
        std::string text;
        CHECK(read_file(file, text) && text.starts_with("# the player's own\n") && text.contains("Twin USB Joystick") && text.ends_with(std::string("platform:") + SDL_GetPlatform() + ",\n"));
        CHECK(SDL_DetachVirtualJoystick(joystick));
        std::error_code gone;
        std::filesystem::remove(file, gone);
    }
    // The controller on the screen: player 1's, beside a real one and
    // whatever that one's buttons are set to; let go after the menu as the
    // others are, and idle without the focus.
    {
        const SDL_JoystickID pad = SDL_AttachVirtualJoystick(&desc);
        Input input;
        CHECK(input.start());
        PadMap map = default_pad_map();
        std::swap(map[kCtlA], map[kCtlB]);
        input.set_pad(map);
        input.set_keyboard_port(1);
        PadState touch;
        touch.analog[kPadA] = 255, touch.buttons = kPadStart, touch.thumbs[0] = -16384;
        input.set_touch(touch);
        PadState read = input.state(0);
        CHECK(read.connected && read.analog[kPadA] == 255 && !read.analog[kPadB] && read.buttons == kPadStart && read.thumbs[0] == -16384);
        CHECK(!input.state(1).analog[kPadA]);
        input.set_stick_sensitivity(50);
        CHECK(input.state(0).thumbs[0] > -8300 && input.state(0).thumbs[0] < -8100);
        input.hold_until_released();
        CHECK(!input.state(0).analog[kPadA] && !input.state(0).buttons);
        input.set_touch({});
        CHECK(input.state(0).thumbs[0] == 0);
        input.set_touch(touch);
        CHECK(input.state(0).analog[kPadA] == 255);
        SDL_Event focus{};
        focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        input.on_event(focus);
        CHECK(!input.state(0).analog[kPadA] && input.state(0).connected);
        CHECK(SDL_DetachVirtualJoystick(pad));
    }
    // The sticks' sensitivity: the centre, a full push and the direction kept.
    {
        const auto answered = [](int x, int y, uint32_t percent) {
            std::array<int16_t, 2> stick{int16_t(x), int16_t(y)};
            stick_response(&stick[0], &stick[1], percent);
            return stick;
        };
        CHECK((answered(1234, -4321, 100) == std::array<int16_t, 2>{1234, -4321}));
        for (const uint32_t percent : {50u, 80u, 150u, 200u}) {
            CHECK((answered(0, 0, percent) == std::array<int16_t, 2>{0, 0}));
            CHECK((answered(32767, 0, percent) == std::array<int16_t, 2>{32767, 0}));
            CHECK((answered(0, -32768, percent) == std::array<int16_t, 2>{0, -32768}));
            CHECK((answered(30000, 30000, percent) == std::array<int16_t, 2>{30000, 30000}));
        }
        CHECK(std::abs(answered(8192, 0, 200)[0] - 16384) < 3 && std::abs(answered(-16384, 0, 50)[0] + 8192) < 3);
        const auto slant = answered(6000, -12000, 200);
        CHECK(slant[0] > 6000 && std::abs(slant[1] + 2 * slant[0]) < 3);
    }
    {
        // Focus events still reach the keyboard when gamepad support did not start.
        Input keyboard_only;
        SDL_Event focus{};
        focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        keyboard_only.on_event(focus);
        CHECK(!keyboard_only.focused());
        focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        keyboard_only.on_event(focus);
        CHECK(keyboard_only.focused());
    }
    SDL_Quit();

    // The sound output: refused formats, a device missing at the start and
    // found again a second later; SDL's audio left as it was found.
    // (Never the computer's own sound device: the drivers named here go before
    // one named in the environment, which an ordinary hint doesn't.)
    const auto sound_driver = [](const char* name) { CHECK(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, name, SDL_HINT_OVERRIDE)); };
    sound_driver("not-a-real-driver");
    {
        AudioOut output;
        CHECK(!output.start(0, 2));
        CHECK(!output.start(48000, 4));
        CHECK(!output.start(48000, 2));  // no device to start with
        sound_driver("dummy");
        SDL_Delay(1100);
        float samples[960] = {};
        // (The device is opened on a thread of its own, the frames dropped
        // until it is there: pushed until one push is taken.)
        for (int i = 0; i < 300 && output.pushed() == 0; ++i) {
            output.push(samples, 480);
            if (!output.pushed()) SDL_Delay(10);
        }
        CHECK(output.channels() == 2 && output.pushed() == 480 && output.queued_frames() >= 0);
        // A one-second mixer catch-up retains its newest 60 ms, not the
        // earliest frames that happen to fill the old output queue first.
        const uint64_t pushed = output.pushed(), dropped = output.dropped();
        output.prepare_catch_up(48000);
        const std::vector<float> catch_up(48000 * 2, 0.25f);
        for (uint32_t at = 0; at < 48000; at += 256)
            output.push(catch_up.data() + at * 2, std::min(256u, 48000 - at));
        CHECK(output.pushed() - pushed == 2880);
        CHECK(output.dropped() - dropped >= 45120);
        // (The device plays meanwhile. Where this thread is held up between the
        // pushes it runs dry, and at the third time the cushion grows: the queue
        // is then as long as that, by design.)
        constexpr int kMostQueued = 48 * int(60 + GrownCushion::kMostGrownMs);
        CHECK(output.queued_frames() >= 0 && output.queued_frames() <= kMostQueued);
        output.prepare_catch_up(480);
        output.push(samples, 480);
        CHECK(output.pushed() - pushed == 3360);
        // Once the queue has played out, prime() puts the cushion back
        // (silence, not counted as pushed); a full queue is left alone.
        // (Looked at again where the device played on before the look.)
        int primed = 0;
        for (int tries = 0; tries < 100 && primed < 1800; ++tries) {
            SDL_Delay(tries ? 20 : 200);
            output.prime();
            primed = output.queued_frames();
        }
        CHECK(primed >= 1800 && primed <= kMostQueued);
        output.prime();
        CHECK(output.queued_frames() <= kMostQueued && output.pushed() - pushed == 3360);
    }
    CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    if (const std::vector<std::string> devices = AudioOut::playback_devices(); !devices.empty()) {
        // The settings' change of device, with nothing to be opened at that
        // moment: the device before plays on, and the chosen one is taken
        // once it can be, not at the next start.
        AudioOut output;
        CHECK(output.start(48000, 2, devices[0]) && output.settled());
        AudioOut::refuse_opens = 1000;
        output.select_device("");
        CHECK(!output.settled() && output.queued_frames() >= 0);
        float samples[960] = {};
        output.push(samples, 480);
        CHECK(output.pushed() == 480);  // still heard
        AudioOut::refuse_opens = 0;
        SDL_Delay(1100);
        for (int i = 0; i < 300 && !output.settled(); ++i) {
            output.push(samples, 48);
            SDL_Delay(10);
        }
        CHECK(output.settled() && output.queued_frames() >= 0);
    }
    CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    {
        // Two sound devices of one name are both listed, numbered in the
        // system's order; other names are left as they are.
        const std::vector<std::string> listed = AudioOut::numbered_names({"Headset", "Speakers", "Headset", "Headset"});
        CHECK(listed == std::vector<std::string>({"Headset", "Speakers", "Headset (2)", "Headset (3)"}));
        CHECK(AudioOut::numbered_names({}).empty());
    }
    // What the settings menu binds from a controller read through Windows'
    // XInput directly: each button, analog button, trigger and stick
    // direction as its own control, the stick's y positive up; a light
    // touch, a stick barely pushed, nothing.
    {
        CHECK(pressed_controls(PadState{}) == 0);
        PadState pad;
        pad.analog[kPadA] = 255;
        CHECK(pressed_controls(pad) == 1u << kCtlA);
        pad = PadState{};
        pad.analog[kPadRightTrigger] = 255;
        pad.buttons = kPadBack;
        CHECK(pressed_controls(pad) == ((1u << kCtlRightTrigger) | (1u << kCtlBack)));
        pad = PadState{};
        pad.analog[kPadWhite] = 100;  // a light touch
        pad.thumbs[0] = 12000;        // barely pushed
        CHECK(pressed_controls(pad) == 0);
        pad.thumbs[1] = 32767;   // up
        pad.thumbs[2] = -32768;  // left
        pad.thumbs[3] = -30000;  // down
        CHECK(pressed_controls(pad) == ((1u << kCtlLeftStickUp) | (1u << kCtlRightStickLeft) | (1u << kCtlRightStickDown)));
        pad = PadState{};
        pad.buttons = kPadUp | kPadRightThumb;
        pad.analog[kPadBlack] = 255;
        CHECK(pressed_controls(pad) == ((1u << kCtlUp) | (1u << kCtlRightThumb) | (1u << kCtlBlack)));
        // Off Windows, or with no XInput controller: none read directly.
        Input none;
        PadState out;
        out.connected = true;
        CHECK(!none.direct_pad(7, &out) && !none.direct_pad(0, nullptr));
    }

    // SDL opens a new default device with the old one held, for as long as that takes (a Bluetooth headset): the mixer, and
    // the game behind it, mustn't wait for it, nor take the device for stopped. (Here a second stream on the same device
    // whose mix takes 1.8 s: SDL holds the device meanwhile.)
    {
        AudioOut output;
        CHECK(output.start(48000, 2));
        const std::vector<float> silence(480 * 2);
        const auto play_for = [&](Uint64 ms) {  // the longest push
            Uint64 longest = 0;
            for (const Uint64 end = SDL_GetTicks() + ms; SDL_GetTicks() < end; SDL_DelayPrecise(10'000'000)) {
                const Uint64 from = SDL_GetTicks();
                output.push(silence.data(), 480);
                CHECK(output.queued_frames() >= 0);
                longest = std::max(longest, SDL_GetTicks() - from);
            }
            return longest;
        };
        play_for(400);
        static std::atomic<bool> held{false};
        SDL_AudioStream* other = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr, nullptr, nullptr);
        CHECK(other != nullptr);
        CHECK(SDL_SetAudioPostmixCallback(SDL_GetAudioStreamDevice(other), [](void*, const SDL_AudioSpec*, float*, int) {
            if (!held.exchange(true)) SDL_Delay(1800);
        }, nullptr));
        CHECK(SDL_ResumeAudioStreamDevice(other));
        const Uint64 longest = play_for(2100);
        const int left = output.queued_frames();
        std::printf("a device held for 1.8 s: the longest push %d ms, %d ms queued after it\n", static_cast<int>(longest), left / 48);
        CHECK(held.load() && longest <= 700);
        CHECK(left < 48 * 180);  // (what came meanwhile isn't played late: the cushion is 60 ms, a full queue four of them)
        SDL_DestroyAudioStream(other);
    }
    // A device of a low rate (a headset whose microphone is in use): what it would play mirrored
    // is taken out of the sound, the rest is as it was; any other device gets the samples as they are.
    using qilin::AudioBandLimit;
    {
        for (const int device : {16000, 24000, 32000, 40000, 44100, 48000, 96000, 192000}) {
            const auto level = [&](double hz) {
                AudioBandLimit limit;
                limit.set(48000, unsigned(device));
                CHECK(limit.idle() == (device >= 40000));
                std::vector<float> tone(2 * 24000);
                for (size_t i = 0; i < 24000; ++i) tone[2 * i] = float(0.5 * std::sin(2 * std::numbers::pi * hz * double(i) / 48000));
                std::vector<float> out = tone;
                for (size_t at = 0; at < 24000; at += 480) limit.process(out.data() + 2 * at, 480, 2);
                if (limit.idle()) CHECK(std::memcmp(out.data(), tone.data(), tone.size() * sizeof(float)) == 0);
                double sum = 0;
                for (size_t i = 12000; i < 24000; ++i) sum += double(out[2 * i]) * double(out[2 * i]);
                CHECK(out[2 * 23999 + 1] == 0.0f);
                return std::sqrt(sum / 12000) / (0.5 / std::sqrt(2.0));
            };
            CHECK(std::fabs(level(1000) - 1) < 0.01);
            CHECK(device >= 40000 || (level(device * 0.35) > 0.9 && level(device * 0.65) < 0.025));
        }
        AudioBandLimit limit;
        limit.set(48000, 16000);
        std::vector<int16_t> square(960);
        for (size_t i = 0; i < square.size(); ++i) square[i] = i / 48 % 2 ? int16_t(-32768) : int16_t(32767);
        limit.process(square.data(), square.size(), 1);  // (it swings past the range at each edge: kept within it)
        CHECK(*std::max_element(square.begin(), square.end()) == 32767 && *std::min_element(square.begin(), square.end()) == -32768);
        CHECK(square[460] > 20000 || square[460] < -20000);
    }
    // The same through the output itself, into a file (SDL's disk driver: no device needed).
    {
        const auto heard = [&](double hz, unsigned device_rate) {
            const std::filesystem::path file =
                std::filesystem::temp_directory_path() / ("qilin-sound-test-" + std::to_string(SDL_GetPerformanceCounter()) + ".raw");
            sound_driver("disk");
            SDL_SetHint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, file.string().c_str());
            AudioBandLimit::pretend_device_rate = device_rate;
            {
                AudioOut output;
                CHECK(output.start(48000, 2));
                std::vector<float> tone(960);
                size_t sent = 0;
                // (400 ms, and on a busy computer until a fifth of a second of it has been played.)
                const auto short_of_it = [&] {
                    std::error_code none;
                    const auto size = std::filesystem::file_size(file, none);
                    return none || size < 48000 / 5 * 2 * sizeof(float);
                };
                for (const Uint64 from = SDL_GetTicks(); SDL_GetTicks() - from < 400 || (short_of_it() && SDL_GetTicks() - from < 10000); SDL_Delay(5))
                    for (; sent < (SDL_GetTicks() - from) * 48 + 480; sent += 480) {
                        for (size_t i = 0; i < 480; ++i)
                            tone[2 * i] = tone[2 * i + 1] = float(0.5 * std::sin(2 * std::numbers::pi * hz * double(sent + i) / 48000));
                        output.push(tone.data(), 480);
                    }
            }
            AudioBandLimit::pretend_device_rate = 0;
            sound_driver("dummy");
            std::vector<float> played;
            {
                std::ifstream in(file, std::ios::binary);
                for (float x; in.read(reinterpret_cast<char*>(&x), sizeof x);) played.push_back(x);
            }
            std::error_code gone;
            std::filesystem::remove(file, gone);
            CHECK(played.size() > 9600);
            double sum = 0;
            for (const float x : played) sum += double(x) * double(x);
            return std::sqrt(sum / double(std::max<size_t>(played.size(), 1)));
        };
        CHECK(heard(12000, 0) > 0.15);      // (0.35, less the silence it starts with)
        CHECK(heard(1000, 16000) > 0.15);
        CHECK(heard(12000, 16000) < 0.02);
    }
    // The frame rate while a phone saves its battery, and the rate its screen is asked for (settings.hpp).
    {
        using S = Settings;
        using R = S::FrameRate;
        CHECK(S::saving_rate(R::Original, 0) == R::Original && S::saving_rate(R::Display, 0) == R::Sixty && S::saving_rate(R::Unlimited, 0) == R::Sixty);
        CHECK(S::picture_rate(R::Sixty, 0, false) == 60 && S::picture_rate(R::Display, 0, true) == 0 && S::picture_rate(R::Original, 0, true) == 120);
        CHECK(S::saving_rate(R::Limit, 40) == R::Limit && S::saving_rate(R::Limit, 90) == R::Sixty && S::picture_rate(R::Limit, 90, false) == 90);
    }
    CHECK(spares_power(true, false, false) && spares_power(false, true, true) && !spares_power(false, true, false) && !spares_power(false, false, true));
    // The window at whole multiples of the game's lines, as many as there is room for, and where it goes.
    {
        const auto sizes = whole_sizes(16.0f / 9.0f, 1.0f, 2560, 1400);
        CHECK(sizes.size() == 2 && sizes[0] == std::pair(853, 480) && sizes[1] == std::pair(1707, 960));
        CHECK(whole_sizes(4.0f / 3.0f, 2.0f, 1000, 500).size() == 2 && whole_sizes(4.0f / 3.0f, 2.0f, 1000, 500)[1] == std::pair(640, 480));
        CHECK(whole_sizes(0.0f, 1.0f, 2000, 2000).empty() && whole_sizes(1.0f, 1.0f, 300, 300).empty());
        CHECK(resized({100, 100, 640, 480}, 1280, 960, {0, 30, 1920, 1010}) == (PlaceRect{0, 30, 1280, 960}));
        CHECK(resized({1200, 500, 640, 480}, 1280, 960, {0, 30, 1920, 1010}) == (PlaceRect{640, 80, 1280, 960}));
        CHECK(resized({400, 300, 1280, 960}, 640, 480, {0, 30, 1920, 1010}) == (PlaceRect{720, 540, 640, 480}));
    }
    // When the screen may go off while the game waits (pause_rest.hpp).
    {
        constexpr uint64_t kSecond = 1'000'000'000;
        PauseRest rest;
        CHECK(!rest.may(500 * kSecond, 0, false));
        CHECK(!rest.may(600 * kSecond, 0, true) && !rest.may(659 * kSecond, 0, true) && rest.may(660 * kSecond, 0, true));
        CHECK(!rest.may(661 * kSecond, 661 * kSecond, true) && !rest.may(720 * kSecond, 661 * kSecond, true) && rest.may(721 * kSecond, 661 * kSecond, true));
        CHECK(!rest.may(722 * kSecond, 661 * kSecond, false) && !rest.may(723 * kSecond, 661 * kSecond, true));
    }
    if (failures) return 1;
    std::printf("all platform tests passed\n");
    return 0;
}
