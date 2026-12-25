// Files the runtime keeps for the player (the settings, the Vulkan pipeline
// cache, the save history), written so a failure never costs the file there
// before: the new contents go to a unique temporary file beside it, every
// write, the flush, the sync to disk and the close are checked, and only
// then is it renamed over the old one (replacing it on Windows too). A
// failure removes the temporary and leaves the destination as it was; a
// crash or a power cut leaves the old file or the new one, never a part.
// From GBTGhoulies--QilinRecomp (0.44.0, 0.46.0).
#pragma once
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace qilin::platform {
// All of a regular file; false (and `bytes` untouched) if it can't be read.
bool read_file(const std::filesystem::path& path, std::string& bytes);
// The same, waiting up to half a second while another program (a sync client, a backup, a virus scanner) holds the
// file without sharing it, as the writes here do: for a file read once, where a failure lasts the whole run.
bool read_file_waiting(const std::filesystem::path& path, std::string& bytes);
#if !defined(_WIN32)
// An open file's bytes on the drive itself; false if the system refused.
bool sync_descriptor(int fd);
#endif
// `text` as the whole of `destination`, through the checked replacement.
bool atomic_write(const std::filesystem::path& destination, std::string_view text);
// Publish a complete new file only if no entry already exists at the destination.
bool atomic_create(const std::filesystem::path& destination, std::string_view text);
// `text` kept beside `file`, in a file of its own named after it with `suffix`,
// then `suffix`.1 and on: none that is there is written over, and one that has
// the same bytes already is it. Its path; empty where it can't be kept.
std::filesystem::path keep_aside(const std::filesystem::path& file, const char* suffix, std::string_view text);
// Publish after the emitter, file sync and close all succeed.
bool atomic_create(const std::filesystem::path& destination, const std::function<bool(std::FILE*)>& emit);
// A regular file copied over `destination` in 64 KB pieces (never held whole
// in memory), through the same checked replacement; a file onto itself is
// left as it is.
bool atomic_copy(const std::filesystem::path& source, const std::filesystem::path& destination);
// The data folder held by this process to its end, through the lock file
// `name` in it: false while another process holds it, once wait_ms have
// passed (time for a copy that is closing to finish). Two copies of the game
// on one folder would write each other's saves and settings over. A lock
// that can't be made at all (a read-only folder) doesn't stop the game:
// true, with *error saying why.
bool lock_folder(const std::filesystem::path& folder, const char* name, unsigned wait_ms, std::string* error = nullptr);
// Lets go of the folders lock_folder took (for tests: the game holds its lock to its end).
// On Windows the lock file is deleted when let go, or when the process ends however it ends.
void unlock_folder();
// The temporaries atomic_write and the others left in `folder` (not in its
// subfolders) by a run that crashed or lost power while writing: removed,
// their count returned. Only while holding the folder's lock (lock_folder),
// when no other process can be writing one.
size_t remove_stale_temporaries(const std::filesystem::path& folder);
}  // namespace qilin::platform
