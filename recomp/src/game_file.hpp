// The game as the owner has it: a disc image, an extracted disc's folder, or
// default.xbe itself. Runtime code too (no std::format).
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace qilin {

class Xiso;
struct XisoFile;

inline constexpr uintmax_t kMaxExecutableBytes = 64ull * 1024 * 1024;
std::expected<std::vector<uint8_t>, std::string> read_xbe_file(const std::filesystem::path& path);

// The names a disc's program goes by: default.xbe, and simpsons.xbe on Road
// Rage's E3 2001 demo, which is older than the console's rule for the name.
inline constexpr std::string_view kProgramNames[] = {"default.xbe", "simpsons.xbe"};
// Whether a file's name (whatever its case) is one of them.
bool is_program_name(std::string_view name);

// The program at a disc image's root: default.xbe, else one of the other
// names if there is a file of the early format in it. Null: there is none.
const XisoFile* find_disc_program(const Xiso& disc);

// The executable in an extracted disc, by the same rule. An empty path means
// it is absent.
std::expected<std::filesystem::path, std::string> find_extracted_xbe(const std::filesystem::path& folder);

// default.xbe's bytes, or what went wrong.
std::expected<std::vector<uint8_t>, std::string> load_game_executable(const std::string& path);
// Whether the file contains an Xbox volume descriptor.
bool is_disc_image(const std::string& path);

}  // namespace qilin
