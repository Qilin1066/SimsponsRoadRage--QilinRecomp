// The game's saves as they were earlier, from the save history the runtime
// keeps (save-history/partition1/<file>/1.bin to 5.bin, host/kernel_io.cpp:
// each file's contents before each of its last five changes, dated with the
// moment of the change). The settings menu lists the moments; the one the
// player picks is put back as the game next starts, as the running game holds
// the save it loaded and would write it over.
//
// Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace qilin::platform {

struct EarlierSave {
    std::string folder;   // the save's own, under partition1: "UDATA/<title>/<save>"
    std::string name;     // as the player gave it in the game (SaveMeta.xbx), or the folder's
    int64_t before = 0;   // seconds since 1970: the save as it was until then
    std::string when;     // that, "2026-12-22 14:25" in the player's time
    bool operator==(const EarlierSave& o) const { return folder == o.folder && before == o.before; }
};
// The name a save was given in the game, from its SaveMeta.xbx, UTF-8 ("": none there).
std::string given_name(const std::filesystem::path& meta);
// Newest first within each save.
std::vector<EarlierSave> earlier_saves(const std::filesystem::path& data);

// The files of that save as they were, by their paths under partition1: those
// that have changed since. Nothing where a copy can't be read or isn't kept
// any more, with why.
std::optional<std::vector<std::pair<std::filesystem::path, std::string>>> earlier_files(const std::filesystem::path& data, const EarlierSave& at,
                                                                                         std::string* why);

// What the next start puts back: one line in restore-save.txt of the data folder.
bool ask_restore(const std::filesystem::path& data, const EarlierSave& at);
void cancel_restore(const std::filesystem::path& data);
std::optional<EarlierSave> restore_asked(const std::filesystem::path& data);

}  // namespace qilin::platform
