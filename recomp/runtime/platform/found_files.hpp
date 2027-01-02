// What was found in the player's mods and textures folders as the game read
// them, for the settings menu: a mod that replaces nothing, or a texture pack
// still in its archive, was told in the log alone. Any thread.
#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "path.hpp"

namespace qilin::platform {

inline bool is_archive(std::string_view name) {
    std::string lower(name);
    for (char& ch : lower)
        if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    return lower.ends_with(".zip") || lower.ends_with(".7z") || lower.ends_with(".rar");
}

// The archives lying in `folder` itself, by name.
inline std::vector<std::string> archives_in(const std::filesystem::path& folder) {
    std::vector<std::string> names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code none;
        if (std::string name = utf8_path(it->path().filename()); is_archive(name) && it->is_regular_file(none)) names.push_back(std::move(name));
    }
    std::ranges::sort(names);
    return names;
}

class FoundFiles {
public:
    struct Textures {
        bool read = false;  // the folder has been looked through
        size_t used = 0, misnamed = 0;
        std::vector<std::string> archives;
    };
    void new_mods() {
        const std::lock_guard lock(m_);
        mods_.clear();
    }
    void mod(const std::string& name, size_t files, size_t strange) {
        const std::lock_guard lock(m_);
        mods_[name] = {files, strange};
    }
    // The mod was read and the disc has none of its files.
    bool mod_does_nothing(const std::string& name) const {
        const std::lock_guard lock(m_);
        const auto at = mods_.find(name);
        return at != mods_.end() && at->second.first == at->second.second;
    }
    void textures(Textures t) {
        const std::lock_guard lock(m_);
        textures_ = std::move(t);
    }
    Textures textures() const {
        const std::lock_guard lock(m_);
        return textures_;
    }

private:
    mutable std::mutex m_;
    std::map<std::string, std::pair<size_t, size_t>> mods_;
    Textures textures_;
};
inline FoundFiles& found_files() {
    static FoundFiles f;
    return f;
}

}  // namespace qilin::platform
