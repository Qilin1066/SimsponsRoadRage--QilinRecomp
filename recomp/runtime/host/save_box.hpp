// The game's saves as a whole: copies of all of them in one file (a .zip,
// which any computer opens), made at each start and on request, and put
// back from one: an older state, or another computer's. From GBTGhoulies'
// platform/saves.*; here for whichever game runs, and ordinary (deflated)
// .zip files are read too.
//
// The saves are the title's folders on the console's E: drive,
// partition1/UDATA/<title> (a folder for each save, with its SaveMeta.xbx
// naming it) and partition1/TDATA/<title>. They are signed with a key that is
// the same in every copy of the runtime (docs/runtime.md, XcHMAC), so one
// computer's load on another. Beside this, the runtime keeps the last five
// states of each single file (save-history, kernel_io.cpp).
//
// Runtime code: no std::format.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qilin::host::save_box {

// Whose saves, by the title ID, and what a backup's name begins with
// ("road-rage"). Before anything else here; Road Rage's without it.
void set_title(uint32_t title_id, std::string_view name);

struct File {
    std::string name;   // "UDATA/45410013/<save>/A.SAV", UTF-8
    std::string bytes;
    int64_t time = 0;   // last written, seconds since 1970
};

// One save of the player's, from its folder's files.
struct Save {
    std::string folder, name;  // "000000000041"; the name given in the game, UTF-8 ("" if it can't be read)
    uint64_t bytes = 0;
    int64_t time = 0;
    std::string trouble;  // why the game won't load it, if that shows from outside ("" if nothing does)
};

// The title's files under `partition` (the folder UDATA and TDATA are in),
// sorted by name. False, with why, if one is there but can't be read: a copy
// without it would pass for whole.
bool collect(const std::filesystem::path& partition, std::vector<File>& files, std::string* error);
std::vector<Save> list(const std::vector<File>& files);

// The files as a .zip (stored, not compressed: a few dozen kilobytes) and
// back. Only names of the title's own folders are taken, whatever else and
// whatever folder above them the archive holds; nothing for one that holds
// none, or is damaged (every file's checksum is tested).
std::string pack(const std::vector<File>& files);
std::optional<std::vector<File>> unpack(std::string_view archive, std::string* error);
// The saves in a .zip, or in a folder: another data folder, or a partition1,
// UDATA or title folder copied from one or from a console.
std::optional<std::vector<File>> open(const std::filesystem::path& source, std::string* error);

// The files put in place under `partition`, over the ones of the same names;
// saves it doesn't hold stay as they are. All or none: if one can't be
// written, those already written go back to what they were.
bool restore(const std::filesystem::path& partition, const std::vector<File>& files, std::string* error);

// ---- The backups: "road-rage-saves-<date>-<time>.zip" in a folder.
struct Backup {
    std::filesystem::path file;
    std::string when;  // "2026-12-22 14:25"
};
std::vector<Backup> backups(const std::filesystem::path& folder);  // newest first
// A backup of `files` unless there are no saves in them or the newest one
// holds the same (then *made is empty and it is true). Past `keep` some go,
// never `spare`: of the days before the newest two thirds of `keep`, all but
// each day's last, then the oldest.
bool back_up(const std::filesystem::path& folder, const std::vector<File>& files, size_t keep, std::filesystem::path* made, std::string* error,
             const std::filesystem::path& spare = {});
inline constexpr size_t kKeepBackups = 30;
inline std::filesystem::path backup_folder(const std::filesystem::path& data) { return data / "save-backups"; }

// ---- The runner's own commands, done without the game or a window:
// --list-saves, --export-saves FILE, --import-saves FILE, --restore-saves N.
// The process's exit code; what went wrong is the last line on standard error.
struct Command {
    enum class What { None, List, Export, Import, Restore } what = What::None;
    std::string value;
};
int run(const Command& command, const std::filesystem::path& data);
// As the game starts, before it looks at its saves: a backup of all of them,
// where they differ from the newest. What to tell if that failed ("": nothing).
std::string back_up_at_start(const std::filesystem::path& data);

}  // namespace qilin::host::save_box
