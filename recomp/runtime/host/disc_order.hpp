// The order the game opens its disc's files in, kept from run to run
// (disc-order.txt in the data folder), so that reading the disc ahead
// (kernel_io.cpp, warm_disc) begins with what the game wants first.
#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "file_store.hpp"
#include "path.hpp"

namespace qilin::host {

class DiscOrder {
public:
    // A file's name in the list: under the disc's folder, '/' between, in
    // lower case (its path has the case the game asked in).
    static std::string name(const std::filesystem::path& file, const std::filesystem::path& disc) {
        std::string s = utf8_path(file.lexically_relative(disc));
        for (char& ch : s) {
            if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
            if (ch == '\\') ch = '/';
        }
        return s;
    }
    static std::vector<std::string> read(const std::filesystem::path& list) {
        std::vector<std::string> names;
        std::string text;
        if (!platform::read_file(list, text)) return names;
        for (size_t at = 0; at < text.size() && names.size() < kMost;) {
            const size_t end = std::min(text.find('\n', at), text.size());
            if (end > at) names.push_back(text.substr(at, end - at));
            at = end + 1;
        }
        return names;
    }
    // The files as the list has them, then those it doesn't by path. Returns how many it has.
    static size_t arrange(std::vector<std::filesystem::path>& files, const std::filesystem::path& disc, const std::vector<std::string>& names) {
        std::map<std::string_view, size_t> place;
        for (const std::string& n : names) place.emplace(n, place.size());
        std::vector<std::pair<size_t, std::filesystem::path>> placed;
        placed.reserve(files.size());
        for (std::filesystem::path& f : files) {
            const auto it = place.find(name(f, disc));
            placed.emplace_back(it == place.end() ? place.size() : it->second, std::move(f));
        }
        std::ranges::sort(placed);
        for (size_t k = 0; k < files.size(); ++k) files[k] = std::move(placed[k].second);
        return size_t(std::ranges::count_if(placed, [&](const auto& p) { return p.first < place.size(); }));
    }

    // The list of this run's: empty for none.
    void begin(std::filesystem::path list) {
        const std::lock_guard hold(lock_);
        list_ = std::move(list), opened_.clear(), seen_.clear();
    }
    void opened(const std::filesystem::path& file, const std::filesystem::path& disc) {
        const std::lock_guard hold(lock_);
        if (list_.empty() || seen_.size() >= kMost) return;
        std::string n = name(file, disc);
        if (n.empty() || n.starts_with("..")) return;  // (a mod's file in the place of the disc's)
        if (seen_.insert(n).second) opened_.push_back(std::move(n));
    }
    // This run's files first, then those of earlier runs it didn't come to.
    void keep() {
        const std::lock_guard hold(lock_);
        if (list_.empty() || opened_.empty()) return;
        const std::vector<std::string> before = read(list_);
        std::vector<std::string> names = opened_;
        for (const std::string& n : before)
            if (!seen_.contains(n)) names.push_back(n);
        if (names == before) return;
        std::string text;
        for (const std::string& n : names) text += n + '\n';
        platform::atomic_write(list_, text);
    }

private:
    static constexpr size_t kMost = 20000;
    std::mutex lock_;
    std::filesystem::path list_;
    std::vector<std::string> opened_;
    std::set<std::string> seen_;
};

}  // namespace qilin::host
