// Radical's archives (.rcf) with some of their files replaced, for the mods
// (platform/mods.hpp): a folder named as the archive, "sound/music/music.rcf/
// Bart_E.rsp", stands for files in it.
//
// The file: "RADCORE CEMENT LIBRARY" in 32 bytes, a version, at 36 how its
// files are aligned (0: not at all) and at 44 where its directory is: how many
// files, where their names are, two words, then a hash, an offset and a size
// each, in the hashes' order. The names: how many, a word, then each with its
// length in front and a word behind.
//
// The new files go at the end of a copy, and the directory points at them:
// nothing else moves.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "path.hpp"

namespace qilin::host::rcf {

// A name's hash as the game makes it: everything below 'a' moved up by 32, so
// capitals are small letters, and digits and dots something else.
inline uint32_t name_hash(std::string_view name) {
    uint32_t h = 0;
    for (const char ch : name) {
        uint32_t c = uint8_t(ch);
        if (c < 'a') c += 32;
        h = h * 31 + c;
    }
    return h;
}

struct Entry {
    uint32_t hash, offset, size;
    uint32_t at;  // where this entry is in the archive
};
struct Directory {
    uint32_t align = 0;
    std::vector<Entry> entries;
    std::vector<std::string> names;
};

// The start of an archive up to its names' end; false for a file that isn't one.
inline bool read_directory(std::FILE* f, Directory& d) {
    const auto read = [&](uint64_t at, void* to, size_t n) { return std::fseek(f, long(at), SEEK_SET) == 0 && std::fread(to, 1, n, f) == n; };
    char magic[32];
    uint32_t head[4], dir[4];
    if (!read(0, magic, 32) || std::memcmp(magic, "RADCORE CEMENT LIBRARY", 23) || !read(36, head, 16) || head[0] > 0x10000 || head[2] > 0x1000000) return false;
    d.align = head[0];
    if (!read(head[2], dir, 16) || dir[0] > 100000 || dir[1] > 0x1000000) return false;
    std::vector<uint32_t> words(size_t(dir[0]) * 3);
    if (!words.empty() && !read(head[2] + 16, words.data(), words.size() * 4)) return false;
    d.entries.clear(), d.names.clear();
    for (uint32_t k = 0; k < dir[0]; ++k) d.entries.push_back({words[3 * k], words[3 * k + 1], words[3 * k + 2], head[2] + 16 + 12 * k});
    uint64_t at = dir[1] + 8;
    for (uint32_t k = 0; k < dir[0]; ++k) {
        uint32_t length = 0;
        char name[260];
        if (!read(at, &length, 4) || !length || length > sizeof name || !read(at + 4, name, length)) return false;
        name[length - 1] = 0;
        d.names.emplace_back(name);
        at += 8 + length;
    }
    return true;
}

// `out`: `archive` with `files` (the name inside in lower case with '/'
// between, or its last part alone; the file) in their places. `strange` takes
// the names the archive has none of. False, with why, and no `out`, where it
// can't be made; also where nothing of it would change.
inline bool merge(const std::filesystem::path& archive, const std::vector<std::pair<std::string, std::filesystem::path>>& files,
                  const std::filesystem::path& out, std::string& strange, std::string& why) {
    namespace fs = std::filesystem;
    struct Close {
        void operator()(std::FILE* f) const { std::fclose(f); }
    };
    using File = std::unique_ptr<std::FILE, Close>;
    Directory dir;
    if (File f{qilin::open_file(archive, "rb")}; !f || !read_directory(f.get(), dir)) return why = "the archive can't be read", false;
    const auto flat = [](std::string s) {
        for (char& ch : s) ch = ch == '\\' ? '/' : ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch;
        return s;
    };
    std::vector<std::pair<Entry, fs::path>> taken;
    for (const auto& [name, path] : files) {
        const Entry* entry = nullptr;
        for (const std::string& known : dir.names) {
            const std::string lower = flat(known);
            if (lower != name && !(name.find('/') == std::string::npos && lower.ends_with("/" + name))) continue;
            const auto it = std::ranges::find(dir.entries, name_hash(known), &Entry::hash);
            if (it != dir.entries.end()) entry = &*it;
            break;
        }
        if (entry) taken.emplace_back(*entry, path);
        else strange += (strange.empty() ? "" : ", ") + name;
    }
    if (taken.empty()) return why = "none of its files are replaced", false;
    fs::path part = out;
    part += ".part";
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    const auto failed = [&](std::string text) {
        std::error_code ignored;
        fs::remove(part, ignored);
        why = std::move(text);
        return false;
    };
    if (!fs::copy_file(archive, part, fs::copy_options::overwrite_existing, ec)) return failed("a copy can't be made: " + ec.message());
    fs::permissions(part, fs::perms::owner_write, fs::perm_options::add, ec);  // (a disc's files may be read-only)
    uint64_t end = fs::file_size(part, ec);
    if (ec) return failed(ec.message());
    {
        File f{qilin::open_file(part, "r+b")};
        if (!f) return failed("the copy can't be written");
        const uint64_t align = std::max(dir.align, 16u);
        std::vector<char> bytes(1 << 20);
        for (const auto& [entry, path] : taken) {
            const uint64_t size = fs::file_size(path, ec), at = (end + align - 1) / align * align;
            if (ec || at + size > 0x7FFFF000) return failed(ec ? ec.message() : "it would be larger than 2 GB");
            File from{qilin::open_file(path, "rb")};
            if (!from || std::fseek(f.get(), long(end), SEEK_SET)) return failed(qilin::utf8_path(path) + " can't be read");
            const std::vector<char> gap(size_t(at - end));
            if (!gap.empty() && std::fwrite(gap.data(), 1, gap.size(), f.get()) != gap.size()) return failed("the copy can't be written");
            uint64_t done = 0;
            for (size_t n; (n = std::fread(bytes.data(), 1, bytes.size(), from.get())) > 0; done += n)
                if (std::fwrite(bytes.data(), 1, n, f.get()) != n) return failed("the copy can't be written");
            if (done != size) return failed(qilin::utf8_path(path) + " can't be read whole");
            const uint32_t place[2] = {uint32_t(at), uint32_t(size)};
            if (std::fseek(f.get(), long(entry.at + 4), SEEK_SET) || std::fwrite(place, 4, 2, f.get()) != 2) return failed("the copy can't be written");
            end = at + size;
        }
        // (To a whole block: the game reads its archives in blocks.)
        const uint64_t whole = (end + 0x7FF) & ~uint64_t{0x7FF};
        const std::vector<char> gap(size_t(whole - end));
        if (std::fseek(f.get(), long(end), SEEK_SET) || (!gap.empty() && std::fwrite(gap.data(), 1, gap.size(), f.get()) != gap.size()) || std::fflush(f.get()))
            return failed("the copy can't be written");
    }
    fs::rename(part, out, ec);
    return ec ? failed(ec.message()) : true;
}

}  // namespace qilin::host::rcf
