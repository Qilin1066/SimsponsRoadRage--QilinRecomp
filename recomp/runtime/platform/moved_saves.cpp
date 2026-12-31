#include "moved_saves.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "file_store.hpp"
#include "path.hpp"
#include "settings.hpp"

namespace qilin::platform {
namespace fs = std::filesystem;
namespace {

constexpr const char* kDone = "saves-brought.txt";

fs::path whole(const fs::path& folder) {
    std::error_code ec;
    const fs::path absolute = fs::absolute(folder, ec);
    return ec ? folder : long_folder(absolute);  // (a save's history passes 260 characters)
}

// The saves under a partition1: UDATA/<title>/<save>, and any file beside
// those or above them.
bool saves_of(const fs::path& root, const fs::path& below, int depth, std::vector<fs::path>& found) {
    std::error_code ec;
    for (auto it = fs::directory_iterator(root / below, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const fs::path name = below / it->path().filename();
        std::error_code entry;
        const bool folder = it->is_directory(entry);
        if (entry) return false;
        if (!folder || depth == 2) found.push_back(name);
        else if (!saves_of(root, name, depth + 1, found)) return false;
    }
    return !ec;
}

// The time of the newest file in it (or its own); none where it has none.
std::optional<fs::file_time_type> newest(const fs::path& at) {
    std::error_code ec;
    if (!fs::is_directory(at, ec)) {
        const auto t = fs::last_write_time(at, ec);
        return ec ? std::nullopt : std::optional(t);
    }
    std::optional<fs::file_time_type> last;
    for (auto it = fs::recursive_directory_iterator(at, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        if (!it->is_regular_file(entry)) continue;
        if (const auto t = it->last_write_time(entry); !entry && (!last || t > *last)) last = t;
    }
    return last;
}

// Every file in it by its name there (a file itself: one, of no name). False if any can't be read.
bool files_in(const fs::path& at, std::map<fs::path, std::string>& files) {
    std::error_code ec;
    if (!fs::is_directory(at, ec)) return !ec && read_file(at, files[fs::path()]);
    for (auto it = fs::recursive_directory_iterator(at, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        if (it->is_regular_file(entry) && !read_file(it->path(), files[it->path().lexically_relative(at)])) return false;
        if (entry) return false;
    }
    return !ec;
}

// Whether `then` is `now` as it was earlier: each file that isn't the same is one of the copies its history keeps.
// Dates don't say so: a cloud's copy, brought back late, is dated the day it came.
bool earlier_state(const std::map<fs::path, std::string>& then, const std::map<fs::path, std::string>& now, const fs::path& history) {
    bool differs = false;
    for (const auto& [name, bytes] : then) {
        if (const auto at = now.find(name); at != now.end() && at->second == bytes) continue;
        differs = true;
        bool kept = false;
        std::error_code ec;
        for (auto it = fs::directory_iterator(name.empty() ? history : history / name, ec); !kept && !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::string copy;
            kept = it->path().extension() == ".bin" && read_file(it->path(), copy) && copy == bytes;
        }
        if (!kept) return false;
    }
    return differs;
}

// With the files' times: the history's copies are dated by them.
bool copy_file_dated(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    const auto t = fs::last_write_time(from, ec);
    if (ec || !atomic_copy(from, to)) return false;
    fs::last_write_time(to, t, ec);
    return !ec;
}
bool copy_dated(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (!fs::is_directory(from, ec)) return !ec && copy_file_dated(from, to);
    if (fs::create_directories(to, ec); ec) return false;
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path there = to / it->path().lexically_relative(from);
        std::error_code entry;
        if (it->is_directory(entry)) fs::create_directories(there, entry);
        else if (!copy_file_dated(it->path(), there)) return false;
        if (entry) return false;
    }
    return !ec;
}

struct Put {
    fs::path at, aside;  // aside: what was there (empty: nothing)
};

// `from` at `to`, whole or not at all: made beside it, then renamed.
bool put(const fs::path& from, const fs::path& to, const fs::path& staging, const fs::path& aside, std::vector<Put>& done) {
    std::error_code ec;
    fs::remove_all(staging, ec);
    if (!copy_dated(from, staging)) return false;
    Put p{to, {}};
    if (fs::exists(to, ec)) {
        p.aside = aside;
        for (int n = 1; fs::exists(p.aside, ec); ++n) p.aside = fs::path(aside).concat("." + std::to_string(n));
        fs::create_directories(p.aside.parent_path(), ec);
        fs::rename(to, p.aside, ec);
        if (ec) return false;
    }
    fs::create_directories(to.parent_path(), ec);
    fs::rename(staging, to, ec);
    const bool ok = !ec;
    if (!ok && !p.aside.empty()) fs::rename(p.aside, to, ec);
    if (ok) done.push_back(std::move(p));
    return ok;
}

// The settings and what else the player put there, none of which stops the game where it can't be copied.
void bring_settings(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    // A frontend may have written its few settings there before the game's first start: they hold, over the player's
    // own of all the others (the keys and buttons among them, which were at their defaults otherwise).
    std::string few, all;
    if (read_file(settings_file(to), few) && frontend_settings(few) && read_file(settings_file(from), all))
        if (const std::string both = joined_settings(all, few); !both.empty()) atomic_write(settings_file(to), both);
    for (const char* name : {"roadrage.ini", "window.txt", "gamecontrollerdb.txt", "restore-save.txt"})
        if (fs::is_regular_file(from / name, ec) && !fs::exists(to / name, ec)) copy_file_dated(from / name, to / name);
    // The player's texture packs, gigabytes perhaps: the same files under a second name. Whole or not at all (cut off
    // part way, the rest never came).
    const fs::path packs = from / "textures" / "load", there = to / "textures" / "load", coming = to / "textures" / "load-coming";
    if (!fs::is_directory(packs, ec) || fs::exists(there, ec)) return;
    fs::remove_all(coming, ec);
    for (auto it = fs::recursive_directory_iterator(packs, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        if (!it->is_regular_file(entry)) continue;
        const fs::path one = coming / it->path().lexically_relative(packs);
        fs::create_directories(one.parent_path(), entry);
        fs::create_hard_link(it->path(), one, entry);
        if (entry && !atomic_copy(it->path(), one)) ec = entry;
        if (ec) break;
    }
    if (!ec) fs::rename(coming, there, ec);
    if (ec) fs::remove_all(coming, ec);
}

}  // namespace

bool saves_brought(const fs::path& to) {
    std::error_code ec;
    return fs::is_regular_file(whole(to) / kDone, ec);
}

bool bring_saves(const fs::path& from_folder, const fs::path& to_folder, std::string* said) {
    const fs::path from = whole(from_folder), to = whole(to_folder);
    std::error_code ec;
    if (saves_brought(to)) return true;
    fs::create_directories(to, ec);
    const auto note = [&](const std::string& what) {
        return atomic_write(to / kDone, what + "\nWithout this file they are looked for again at the next start: the newer of two copies is then used, the other put in saves-before.\n");
    };
    const auto cannot = [&] {
        *said = "the saves in " + utf8_path(from_folder) + " couldn't be copied to " + utf8_path(to_folder) + ": the game goes on with them where they are";
        return false;
    };
    // (A folder that can't be looked into isn't one that isn't there: taken for none, its saves were never brought.)
    const auto there_is = fs::status(from / "partition1", ec).type();
    if (there_is != fs::file_type::directory && there_is != fs::file_type::not_found) return cannot();
    if (there_is == fs::file_type::not_found) {
        (void)note("This game's saves were looked for in " + utf8_path(from_folder.filename()) + ", where they were once kept: there were none.");
        return true;
    }
    const fs::path staging = to / "saves-coming", before = to / "saves-before";
    const auto history = fs::path("save-history") / "partition1";
    std::vector<fs::path> saves;
    std::vector<Put> done;
    bool ok = saves_of(from / "partition1", {}, 0, saves);
    size_t brought = 0, own = 0;
    for (const fs::path& save : saves) {
        if (!ok) break;
        const fs::path source = from / "partition1" / save, there = to / "partition1" / save;
        if (fs::exists(there, ec)) {
            std::map<fs::path, std::string> theirs, mine;
            if (!(ok = files_in(source, theirs) && files_in(there, mine))) break;
            const bool same = theirs == mine;
            bool keep = same;
            if (!same && !earlier_state(mine, theirs, from / history / save)) {
                const auto their_time = newest(source), my_time = newest(there);
                keep = !their_time || earlier_state(theirs, mine, to / history / save) || (my_time && *my_time >= *their_time);
            }
            if (keep) {
                // (The same save, come by another way: its earlier versions are its own.)
                if (same && fs::exists(from / history / save, ec) && !fs::exists(to / history / save, ec))
                    ok = put(from / history / save, to / history / save, staging, before / history / save, done);
                ++own;
                continue;
            }
        }
        // (Not once more where a start cut off after it brought it already.)
        std::map<fs::path, std::string> theirs, mine;
        if (fs::exists(from / history / save, ec) &&
            !(fs::exists(to / history / save, ec) && files_in(from / history / save, theirs) && files_in(to / history / save, mine) && theirs == mine))
            ok = put(from / history / save, to / history / save, staging, before / history / save, done);
        ok = ok && put(source, there, staging, before / "partition1" / save, done);
        brought += ok;
    }
    fs::remove_all(staging, ec);
    // Last, and only with every save there: cut off before it, all this is done again. Where it can't be written it
    // isn't done either: the next start would take the other game's newer saves for this one's, over its own.
    const std::string what = std::to_string(brought) + (brought == 1 ? " save" : " saves") + " copied from " + utf8_path(from_folder) +
                             " to this game's own folder" + (own ? ", " + std::to_string(own) + " kept as they were there, being the later ones" : "");
    if (ok) bring_settings(from, to);
    if (!ok || !note("This game's saves were copied here from " + utf8_path(from_folder.filename()) + ", where they were kept before. Those there are as they were.")) {
        for (size_t k = done.size(); k-- > 0;) {
            fs::remove_all(done[k].at, ec);
            if (!done[k].aside.empty()) fs::rename(done[k].aside, done[k].at, ec);
        }
        return cannot();
    }
    *said = what;
    return true;
}

}  // namespace qilin::platform
