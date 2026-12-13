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
// `text` as the whole of `destination`, through the checked replacement.
bool atomic_write(const std::filesystem::path& destination, std::string_view text);
// Publish a complete new file only if no entry already exists at the destination.
bool atomic_create(const std::filesystem::path& destination, std::string_view text);
// Publish after the emitter, file sync and close all succeed.
bool atomic_create(const std::filesystem::path& destination, const std::function<bool(std::FILE*)>& emit);
// A regular file copied over `destination` in 64 KB pieces (never held whole
// in memory), through the same checked replacement; a file onto itself is
// left as it is.
bool atomic_copy(const std::filesystem::path& source, const std::filesystem::path& destination);
}  // namespace qilin::platform
