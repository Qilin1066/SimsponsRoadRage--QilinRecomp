// Mods: a folder each in the data folder's "mods", whose files stand in for
// the disc's of the same names and folders ("mods/My music/sound/music/
// music.rcf"). The disc isn't touched: kernel_io.cpp asks here where a disc
// name becomes a file of the host's. A folder put there is on from the next
// start; the menu switches one off by a file named off.txt in it. Of two with
// the same file the one first by name goes before. A folder named as one of the
// disc's .rcf archives has files for the inside of it (host/rcf_archive.hpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "path.hpp"

namespace qilin::platform {

struct Mod {
    std::string name;
    std::filesystem::path folder;
    bool on = true;
};

inline std::string mod_lower(std::string s) {
    for (char& ch : s)
        if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    return s;
}

inline std::filesystem::path mods_folder(const std::filesystem::path& data) { return data / "mods"; }

// Those in `folder`, by name; none where it isn't there.
inline std::vector<Mod> mods_in(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    std::vector<Mod> mods;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code none;
        std::string name = utf8_path(it->path().filename());
        if (name.starts_with('.') || !it->is_directory(none)) continue;
        const bool on = !fs::exists(it->path() / "off.txt", none);
        mods.push_back({std::move(name), it->path(), on});
    }
    std::ranges::sort(mods, {}, [](const Mod& m) { return std::pair(mod_lower(m.name), m.name); });
    return mods;
}

// From the next start on. False: the folder can't be written.
inline bool switch_mod(const Mod& mod, bool on) {
    std::error_code ec;
    const std::filesystem::path off = mod.folder / "off.txt";
    if (on) {
        std::filesystem::remove(off, ec);
        return !std::filesystem::exists(off, ec);
    }
    return bool(std::ofstream(off) << "This mod is switched off (the game's settings menu, or delete this file).\n" << std::flush);
}

// A mod unpacked into a folder in its folder ("mods/My music/My music v2/sound/...", as most archives are made) had no file the
// disc knows. Where that is so, and the names without their first folder are the disc's, they count without it.
template <typename OnDisc>
void leave_out_wrapper(std::vector<std::pair<std::string, std::filesystem::path>>* files, OnDisc&& on_disc) {
    const auto without = [](const std::string& name) { const size_t at = name.find('/'); return at == std::string::npos ? std::string() : name.substr(at + 1); };
    bool inner = false;
    for (const auto& [name, path] : *files) {
        if (on_disc(name)) return;
        const std::string rest = without(name);
        inner = inner || (!rest.empty() && on_disc(rest));
    }
    if (!inner) return;
    for (auto& [name, path] : *files)
        if (std::string rest = without(name); !rest.empty()) name = std::move(rest);
}

// The files of the mods that are on, by the disc's names: lower case, '/' between.
class ModFiles {
public:
    // `on_disc`: whether the disc has a file of a name (one inside an archive of the disc's: the archive).
    void open(const std::filesystem::path& folder, const std::function<bool(const std::string&)>& on_disc = {}) {
        namespace fs = std::filesystem;
        files_.clear();
        if (folder.empty()) return;
        for (const Mod& mod : mods_in(folder)) {
            if (!mod.on) continue;
            std::vector<std::pair<std::string, fs::path>> found;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(mod.folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code none;
                const std::string leaf = utf8_path(it->path().filename());
                if (leaf.starts_with('.')) {  // (Finder's and the like)
                    if (it->is_directory(none)) it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(none)) continue;
                std::string name = mod_lower(utf8_path(it->path().lexically_relative(mod.folder)));
                std::ranges::replace(name, '\\', '/');
                found.emplace_back(std::move(name), it->path());
            }
            if (on_disc) leave_out_wrapper(&found, on_disc);
            for (auto& [name, path] : found)
                // (The program itself was compiled from the disc's: another one wouldn't be run.)
                if (name != "default.xbe") files_.try_emplace(std::move(name), File{path, mod.name});
        }
    }
    struct File {
        std::filesystem::path path;
        std::string mod;
    };
    const File* find(const std::string& name) const {
        const auto it = files_.find(name);
        return it == files_.end() ? nullptr : &it->second;
    }
    const std::map<std::string, File>& all() const { return files_; }
    void put(const std::string& name, File file) { files_.insert_or_assign(name, std::move(file)); }

private:
    std::map<std::string, File> files_;
};

}  // namespace qilin::platform
