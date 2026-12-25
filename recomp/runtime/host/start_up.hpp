// What the runner does around a game's run: a start that never showed a
// picture noticed at the next one, the computer and the player's settings in
// the log, and the system's ways of asking a program to end.
#pragma once

#include <filesystem>
#include <string>

namespace qilin::platform {
struct Settings;
}

namespace qilin::host {

// A start leaves starting.txt in the data folder until the game's first
// picture or an end in order. Found there by the next start, other programs'
// Vulkan overlays are left out of the game (gfx/overlay_layers.hpp): one that
// misbehaves can keep a window black with nothing said. QILIN_VULKAN_LAYERS=off
// always leaves them out, on never. Before the window and any thread that
// reads the environment.
void begin_start(const std::filesystem::path& data);
void start_done();  // from any thread; nothing after the first call

// "computer: <system>, <processor>, ..." and, one to a line, the settings
// that aren't at their defaults (no names of the player's devices).
std::string computer_line();
void log_computer();
void log_settings(const platform::Settings& s);

// Ctrl+C, a closed console window, the session's end (Windows), SIGHUP and,
// without a window (SDL makes them its quit event), SIGINT and SIGTERM: they
// ended the process on the spot, with a save half written, the pipeline cache
// lost and a controller left rumbling. From catch_quit_requests on they are
// counted here and the run ends as with the window's close button.
void catch_quit_requests(bool window);
bool quit_asked();

// Windows: signing out, restarting and shutting down, which the system tells a
// program that has windows by a message to them and not through its console,
// and SDL doesn't take that message. A window that is never shown takes it, on
// a thread of its own: quit_asked() is then true, and the system is held until
// quit_done(), at most `limit` (it ends a program that hasn't answered after
// five seconds). A sign-out that is cancelled changes nothing. Once, after the
// game's own window is made: SDL sets the program's DPI awareness as its video
// starts, and Windows doesn't take that once the program has a window.
void watch_session_end(std::chrono::milliseconds limit = std::chrono::milliseconds(4800));
// The game's saves and settings are on the disk and it is about to end: the
// system is let go. A game that ends without it (a crash) is fine too.
void quit_done();
// That window (an HWND), or null (tests).
void* session_window();

}  // namespace qilin::host
