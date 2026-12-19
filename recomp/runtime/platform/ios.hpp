// iPadOS and iOS (QILIN_IOS builds only): what the system needs that the
// desktops don't, as Toy Commander's host layer (ToyCommander--QilinRecomp's
// host/include/qilin/host/ios.hpp) has it. docs/platforms.md has the design
// ("The iPad").
//
// Runtime code: no std::format.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace qilin::platform::ios {

// First thing in main: SDL's hints for a full-screen game (landscape, the
// home indicator hidden and the screen's edges kept for the game), SDL's
// video (for messages before the window opens), the data folder made, and
// the log (stdout and stderr) moved into it as log.txt, unless
// QILIN_LOG=console; then the message a stop left last time, if any.
void start(std::string_view title, const std::filesystem::path& data);

// QILIN_IOS_SELFTEST=1 (CI, in the Simulator): the start-up runs as far as
// it can without the game, logging instead of showing messages, then opens
// the window and draws with MoltenVK (self_test_display, run.cpp).
bool self_test();

// The app's Documents folder: what the Files app shows as On My iPad, <the
// game's name>. The disc folder goes there.
std::filesystem::path documents();

// The extracted disc folders in Documents: each folder there (not the data
// folder, qilin, nor a name starting with a dot) that holds a default.xbe,
// whatever its case. Sorted.
std::vector<std::filesystem::path> disc_folders();

// A message with one button, waited for. In the self test: logged only.
void tell(const char* title, const char* text);
// A message with two buttons: true for `yes`. In the self test: logged, false.
bool ask(const char* title, const char* text, const char* yes, const char* no);
// For a stop (rt::trap): what stopped the game, shown before the app ends.
// On another thread than the main one, which is where most of the game
// runs, it can't be shown (the main thread is waiting for the stopped one):
// it is kept in the data folder (last-stop.txt) and shown at the next start.
void show_fatal(const char* message);
// The same keeping, for a fault handler (guest_ram.cpp): nothing but open,
// write and close.
void keep_stop(const char* message, size_t length);

// The main thread's stack is 1 MB on iOS, too little for lifted code, which
// nests as deeply as the guest's calls: runs body(arg) on a stack of `bytes`
// of its own, still on the main thread (UIKit's and SDL's), and returns what
// it returns. body must not throw.
int run_on_big_stack(int (*body)(void*), void* arg, size_t bytes);

// The self test's diagnosis (CI's Simulator keeps no crash report): a fatal
// signal or exit() logs what ended the program, with a backtrace.
void log_endings();

}  // namespace qilin::platform::ios
