#include "earlier_saves.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>
#include <system_error>

#include "file_store.hpp"
#include "path.hpp"

namespace qilin::platform {
namespace fs = std::filesystem;
namespace {

constexpr const char* kAskedFile = "restore-save.txt";
constexpr int kKept = 5;                // the history's copies of a file
constexpr int64_t kOneSaving = 30;      // seconds: changes this close together are one saving of the game's

fs::path history_of(const fs::path& data) { return data / "save-history" / "partition1"; }

int64_t seconds_of(fs::file_time_type t) {
    using namespace std::chrono;
    // The same file must give the same second at every call: the player's choice is found again by it at the next
    // start. (By its distance from now, each clock rounded on its own, it was one second or the next, and a copy a
    // second older than the choice was passed over.) So the distance between the two clocks' beginnings is taken
    // once, to the minute, which it is whole in on every library (clock_cast isn't in every one).
    static const minutes between = round<minutes>(system_clock::now().time_since_epoch() - duration_cast<system_clock::duration>(fs::file_time_type::clock::now().time_since_epoch()));
    return floor<seconds>(t.time_since_epoch()).count() + seconds(between).count();
}

struct Copy {
    fs::path file;
    int64_t at = 0;
};
// A file's copies, oldest first: by their numbers, which are the order they were made in whatever the clock did.
// Where it was set back, a copy from before is dated later than one made after it: it counts as made one saving
// earlier than that. (Sorted by their dates, the newest copy stood among the old ones, and an older one was given
// back for it.)
std::vector<Copy> copies_of(const fs::path& folder) {
    std::vector<Copy> found;
    for (int n = kKept; n >= 1; --n) {
        std::error_code ec;
        const fs::path file = folder / (std::to_string(n) + ".bin");
        const auto t = fs::last_write_time(file, ec);
        if (!ec) found.push_back({file, seconds_of(t)});
    }
    for (size_t k = found.size(); k-- > 1;)
        if (found[k - 1].at > found[k].at) found[k - 1].at = found[k].at - kOneSaving - 1;
    return found;
}

// The save's files with a history, by their names in it.
std::map<fs::path, std::vector<Copy>> files_of(const fs::path& save_history) {
    std::map<fs::path, std::vector<Copy>> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(save_history, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        if (!it->is_directory(entry) || it->path().filename().native().starts_with(fs::path(".").native())) {
            it.disable_recursion_pending();
            continue;
        }
        if (auto copies = copies_of(it->path()); !copies.empty()) files.emplace(it->path().lexically_relative(save_history), std::move(copies));
    }
    return files;
}

// The copy that holds the file as it was until `before`: the oldest made then
// or after. Null: it hasn't changed since. *lost: there may have been an older
// one, which the history no longer has.
const Copy* copy_at(const std::vector<Copy>& copies, int64_t before, bool* lost) {
    const auto at = std::ranges::find_if(copies, [&](const Copy& c) { return c.at >= before; });
    if (at == copies.end()) return nullptr;
    if (at == copies.begin() && copies.size() == size_t(kKept) && at->at > before + kOneSaving) *lost = true;
    return &*at;
}

std::string local_time(int64_t seconds) {
    const std::time_t t = std::time_t(seconds);
    std::tm at{};
#if defined(_WIN32)
    if (localtime_s(&at, &t) != 0) return {};
#else
    if (!localtime_r(&t, &at)) return {};
#endif
    char text[32];
    return std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &at) ? text : "";
}

// Its folder is one of the title's saves and nothing above or beside them.
bool save_folder(const std::string& folder) {
    const fs::path p = native_path(folder);
    if (p.is_absolute() || p.has_root_path() || std::distance(p.begin(), p.end()) != 3 || *p.begin() != fs::path("UDATA")) return false;
    return std::ranges::none_of(p, [](const fs::path& part) { return part == ".." || part == "." || part.empty(); });
}

}  // namespace

// "Name=..." of a save's SaveMeta.xbx, UTF-16.
std::string given_name(const fs::path& meta) {
    std::string bytes;
    if (!read_file(meta, bytes)) return {};
    std::u16string text;
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) text += char16_t(uint8_t(bytes[i]) | uint16_t(uint8_t(bytes[i + 1])) << 8);
    const size_t at = text.find(u"Name=");
    if (at == std::u16string::npos) return {};
    const size_t end = text.find_first_of(u"\r\n\0", at, 3);
    text = text.substr(at + 5, end == std::u16string::npos ? end : end - at - 5);
    std::string name;
    for (const char16_t c : text) {
        if (c < 0x20) continue;
        if (c < 0x80) name += char(c);
        else if (c < 0x800) name += char(0xC0 | c >> 6), name += char(0x80 | (c & 0x3F));
        else if (c < 0xD800 || c > 0xDFFF) name += char(0xE0 | c >> 12), name += char(0x80 | (c >> 6 & 0x3F)), name += char(0x80 | (c & 0x3F));
    }
    return name;
}

std::vector<EarlierSave> earlier_saves(const fs::path& folder_of_data) {
    std::vector<EarlierSave> found;
    std::error_code ec;
    const fs::path whole = fs::absolute(folder_of_data, ec), data = ec ? folder_of_data : long_folder(whole);  // (the history's names pass 260 characters)
    ec.clear();
    const fs::path root = history_of(data) / "UDATA";
    for (auto title = fs::directory_iterator(root, ec); !ec && title != fs::directory_iterator(); title.increment(ec)) {
        std::error_code in;
        for (auto save = fs::directory_iterator(title->path(), in); !in && save != fs::directory_iterator(); save.increment(in)) {
            std::error_code entry;
            if (!save->is_directory(entry)) continue;
            // (A file beside the saves has its history folder here too: its
            // copies are right in it, not in a folder for each of its files.)
            const auto files = files_of(save->path());
            std::vector<int64_t> moments;
            for (const auto& [name, copies] : files)
                for (const Copy& c : copies) moments.push_back(c.at);
            std::ranges::sort(moments);
            const std::string folder = "UDATA/" + utf8_path(title->path().filename()) + "/" + utf8_path(save->path().filename());
            std::string name = given_name(data / "partition1" / native_path(folder) / "SaveMeta.xbx");
            if (name.empty()) name = utf8_path(save->path().filename());
            std::vector<EarlierSave> here;
            // (From the saving's first change on: counted from the change before, savings a few seconds apart ran
            // together into one, however many, and only the state before the first of them was offered.)
            std::optional<int64_t> first;
            for (const int64_t at : moments) {
                if (first && at - *first <= kOneSaving) continue;
                first = at;
                bool lost = false;
                for (const auto& [file, copies] : files) (void)copy_at(copies, at, &lost);
                if (!lost) here.push_back({folder, name, at, local_time(at)});
            }
            found.insert(found.end(), here.rbegin(), here.rend());
        }
    }
    return found;
}

std::optional<std::vector<std::pair<fs::path, std::string>>> earlier_files(const fs::path& data, const EarlierSave& at, std::string* why) {
    std::vector<std::pair<fs::path, std::string>> result;
    if (!save_folder(at.folder)) {
        *why = "it isn't one of the game's saves";
        return std::nullopt;
    }
    const fs::path folder = native_path(at.folder);
    for (const auto& [name, copies] : files_of(history_of(data) / folder)) {
        bool lost = false;
        const Copy* const copy = copy_at(copies, at.before, &lost);
        if (lost) {
            *why = "that state isn't kept any more";
            return std::nullopt;
        }
        if (!copy) continue;
        std::string bytes;
        if (!read_file(copy->file, bytes)) {
            *why = "its copy can't be read";
            return std::nullopt;
        }
        result.emplace_back(folder / name, std::move(bytes));
    }
    if (result.empty()) {
        *why = "nothing of it has changed since";
        return std::nullopt;
    }
    return result;
}

bool ask_restore(const fs::path& data, const EarlierSave& at) {
    return atomic_write(data / kAskedFile, std::to_string(at.before) + " " + at.folder + "\n");
}

void cancel_restore(const fs::path& data) {
    std::error_code ec;
    fs::remove(data / kAskedFile, ec);
}

std::optional<EarlierSave> restore_asked(const fs::path& data) {
    std::string text;
    std::error_code ec;
    if (!fs::exists(data / kAskedFile, ec) || !read_file(data / kAskedFile, text)) return std::nullopt;
    long long before = 0;
    int read = 0;
    if (std::sscanf(text.c_str(), "%lld %n", &before, &read) != 1 || read <= 0) return std::nullopt;
    EarlierSave at;
    at.before = before;
    at.folder = text.substr(size_t(read));
    while (!at.folder.empty() && (at.folder.back() == '\n' || at.folder.back() == '\r')) at.folder.pop_back();
    if (!save_folder(at.folder)) return std::nullopt;
    at.when = local_time(before);
    return at;
}

}  // namespace qilin::platform
