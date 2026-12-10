// A capture (F9, as in GBTGhoulies--QilinRecomp): the next kFrames frames
// as the draw trace gives them, with every detail, the frames themselves and
// what each render target a draw samples holds, packed into one .tar in the
// data folder's captures/. It's how a picture fault on a GPU this was never
// run on is seen: the player presses F9 while it shows and sends the file.
//
// This holds the capture's files and its bookkeeping; Direct3D (host/d3d.cpp)
// decides what goes in: it starts one at the Swap after F9 (ui::Menu::
// take_capture), sends its trace lines here while one runs, writes the frames
// into dir(), and ends it at the Swap after the last (the menu shows the
// message end_if_done returns).
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>

namespace qilin::gfx::capture {

constexpr uint32_t kFrames = 12;
// Rendered targets written out per capture at most (each once for each state it's sampled in).
constexpr uint32_t kMaxTargetFiles = 400;

// A capture is being made: its trace file is open.
bool active();
// Starts one in `data_folder`/captures/<date-time>/ with `header` as the
// trace's first line, for the frames from swap `first` to first + kFrames - 1.
// False (and said on stdout) if the folder or the file can't be made. With
// `with_output`, the program's output so far is copied in when it ends: the
// files stdout and stderr go to (the launcher's run.log and run-errors.log;
// nothing for a console or a pipe), the last 16 MB of each.
bool begin(const std::filesystem::path& data_folder, uint32_t first, const std::string& header, bool with_output = false);
// The folder its files go in, and the last swap it takes.
const std::filesystem::path& dir();
uint32_t until();
// A trace line while one runs (false, and nothing done, otherwise). A draw
// or clear line (`draw ...`, `clear ...` with ` rt=ADDRESS`) counts as a
// change of that render target.
bool line(const std::string& text);
// Text added to the trace as it is (a draw's details).
void write(const std::string& text);
// Whether render target `address` should be written out now: once for each
// state it's in (draws and clears into it since), up to kMaxTargetFiles.
bool want_target(uint32_t address);
// At a Swap: once swap `swap` is past the last frame, the trace is closed,
// the frames still being compressed are written, and the folder is packed
// into <folder>.tar; the message for the player (also printed) is returned.
std::optional<std::string> end_if_done(uint32_t swap);
// A capture unfinished: its trace closed, its folder left (said on stderr). Done at exit by itself.
void abandon();

// The files of `folder` packed into `folder`.tar (ustar, nothing compressed)
// and the folder removed. False if the archive can't be written (the folder is kept then).
bool pack(const std::filesystem::path& folder);

}  // namespace qilin::gfx::capture
