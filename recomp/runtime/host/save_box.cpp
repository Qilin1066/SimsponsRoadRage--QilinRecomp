// The game's saves as a whole (see save_box.hpp).
#include "save_box.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <span>
#include <system_error>
#include <utility>

#include "file_store.hpp"
#include "file_time.hpp"
#include "path.hpp"
#include "png_read.hpp"

namespace qilin::host::save_box {
namespace fs = std::filesystem;
using platform::atomic_create;
using platform::atomic_write;
using platform::read_file;
namespace {

std::string g_title = "45410013", g_prefix = "road-rage-saves-";
constexpr std::string_view kSuffix = ".zip";
constexpr uint64_t kMost = uint64_t(256) << 20;  // all the saves together: far past what the console's could take in practice
char lower(char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch; }
std::string lower(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = lower(ch);
    return out;
}

void say(std::string* error, std::string why) {
    if (error) *error = std::move(why);
}

// ---- times
int64_t unix_time(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return 0;
    return std::chrono::floor<std::chrono::seconds>(qilin::unix_time(t)).count();
}
void set_unix_time(const fs::path& p, int64_t time) {
    if (time <= 0) return;
    std::error_code ec;
    const std::chrono::microseconds began = qilin::unix_time(fs::file_time_type{});  // (the file clock's beginning)
    fs::last_write_time(p, fs::file_time_type(std::chrono::duration_cast<fs::file_time_type::duration>(std::chrono::seconds(time) - began)), ec);
}
std::tm local(int64_t time) {
    std::tm out{};
    const std::time_t t = std::time_t(time);
#if defined(_WIN32)
    localtime_s(&out, &t);
#else
    localtime_r(&t, &out);
#endif
    return out;
}

bool is_utf8(std::string_view text) {
    for (size_t at = 0; at < text.size();) {
        const uint8_t lead = uint8_t(text[at]);
        const size_t more = lead < 0x80                   ? 0
                            : lead >= 0xC2 && lead < 0xE0 ? 1
                            : lead >= 0xE0 && lead < 0xF0 ? 2
                            : lead >= 0xF0 && lead < 0xF5 ? 3
                                                          : 9;
        if (more >= text.size() - at) return false;
        uint32_t c = more ? lead & (0x3Fu >> more) : lead;
        for (size_t k = 1; k <= more; ++k) {
            if ((uint8_t(text[at + k]) & 0xC0) != 0x80) return false;
            c = c << 6 | (uint8_t(text[at + k]) & 0x3Fu);
        }
        if ((more == 2 && c < 0x800) || (more == 3 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000))
            return false;
        at += more + 1;
    }
    return true;
}

// ---- names
// A path in the archive as the title's own ("UDATA/<title>/..."), without
// the folders above it, or "" for anything else: another title's, a file at
// the top, or a name that would leave the folder or that a host reads as
// something else than one name (a drive, a stream, a device). The title's
// folder alone ("45410013/...", as a file manager on an Xbox copies it) is
// UDATA's, where the saves are.
std::string own_name(std::string_view name) {
    if (!is_utf8(name)) return {};  // (older programs pack such names; a path made of one throws)
    std::vector<std::string> parts;
    for (size_t at = 0; at <= name.size();) {
        const size_t end = std::min(name.find_first_of("/\\", at), name.size());
        parts.emplace_back(name.substr(at, end - at));
        at = end + 1;
    }
    size_t first = parts.size();
    for (size_t k = 0; k + 2 < parts.size() && first == parts.size(); ++k)
        if (const std::string top = lower(parts[k]); (top == "udata" || top == "tdata") && lower(parts[k + 1]) == g_title) first = k;
    bool bare = false;
    for (size_t k = 0; k + 1 < parts.size() && first == parts.size(); ++k)
        if (lower(parts[k]) == g_title) first = k, bare = true;
    if (first == parts.size()) return {};
    std::string out = bare || lower(parts[first]) == "udata" ? "UDATA/" : "TDATA/";
    out += g_title;
    for (size_t k = first + (bare ? 1 : 2); k < parts.size(); ++k) {
        const std::string& part = parts[k];
        if (part.empty() || part.size() > 42 || part.find_first_not_of('.') == std::string::npos || part.back() == '.' || part.back() == ' ') return {};
        for (const char ch : part)
            if (uint8_t(ch) < 0x20 || std::string_view("<>:\"|?*").contains(ch)) return {};
        const std::string stem = lower(std::string_view(part).substr(0, part.find('.')));
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return {};
        if (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' && stem[3] <= '9') return {};
        out += '/' + part;
    }
    return out;
}

// The file `name` under `partition`, each folder and the file itself by the
// name it has there, whatever its case.
fs::path place(const fs::path& partition, std::string_view name) {
    fs::path p = partition;
    for (size_t at = 0; at <= name.size();) {
        const size_t end = std::min(name.find('/', at), name.size());
        p = existing_any_case(p / native_path(name.substr(at, end - at)));
        at = end + 1;
    }
    return p;
}

// ---- the archive
uint32_t crc32(std::string_view bytes) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t k = 0; k < 256; ++k) {
            uint32_t c = k;
            for (int bit = 0; bit < 8; ++bit) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[k] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (const char ch : bytes) c = table[(c ^ uint8_t(ch)) & 0xFF] ^ (c >> 8);
    return ~c;
}
void put16(std::string& out, uint32_t v) { out += char(v & 0xFF), out += char(v >> 8 & 0xFF); }
void put32(std::string& out, uint32_t v) { put16(out, v & 0xFFFF), put16(out, v >> 16); }
uint32_t get16(std::string_view in, size_t at) { return uint32_t(uint8_t(in[at])) | uint32_t(uint8_t(in[at + 1])) << 8; }
uint32_t get32(std::string_view in, size_t at) { return get16(in, at) | get16(in, at + 2) << 16; }

uint32_t dos_time(int64_t time) {
    const std::tm t = local(time);
    if (time <= 0 || t.tm_year < 80 || t.tm_year > 207) return 0x00210000;  // 1980-01-01
    return uint32_t(t.tm_year - 80) << 25 | uint32_t(t.tm_mon + 1) << 21 | uint32_t(t.tm_mday) << 16 | uint32_t(t.tm_hour) << 11 |
           uint32_t(t.tm_min) << 5 | uint32_t(t.tm_sec / 2);
}
int64_t from_dos_time(uint32_t v) {
    std::tm t{};
    t.tm_year = int(v >> 25) + 80, t.tm_mon = int(v >> 21 & 15) - 1, t.tm_mday = int(v >> 16 & 31);
    t.tm_hour = int(v >> 11 & 31), t.tm_min = int(v >> 5 & 63), t.tm_sec = int(v & 31) * 2;
    t.tm_isdst = -1;
    return std::max<int64_t>(0, int64_t(std::mktime(&t)));
}

// SaveMeta.xbx: UTF-16LE text, "Name=<what the player typed>" on a line.
std::string meta_name(std::string_view bytes) {
    std::u16string text;
    for (size_t k = bytes.starts_with("\xFF\xFE") ? 2 : 0; k + 1 < bytes.size(); k += 2) text += char16_t(get16(bytes, k));
    const size_t at = text.find(u"Name=");
    if (at == std::u16string::npos) return {};
    const std::u16string name = text.substr(at + 5, text.find_first_of(u"\r\n", at) - at - 5);
    std::string out;
    for (size_t k = 0; k < name.size(); ++k) {
        uint32_t cp = name[k];
        if (cp >= 0xD800 && cp < 0xDC00 && k + 1 < name.size() && name[k + 1] >= 0xDC00 && name[k + 1] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (uint32_t(name[++k]) - 0xDC00);
        else if (cp < 0x20 || (cp >= 0xD800 && cp < 0xE000)) cp = '?';
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) out += char(0xC0 | cp >> 6), out += char(0x80 | (cp & 0x3F));
        else if (cp < 0x10000) out += char(0xE0 | cp >> 12), out += char(0x80 | (cp >> 6 & 0x3F)), out += char(0x80 | (cp & 0x3F));
        else out += char(0xF0 | cp >> 18), out += char(0x80 | (cp >> 12 & 0x3F)), out += char(0x80 | (cp >> 6 & 0x3F)), out += char(0x80 | (cp & 0x3F));
    }
    return out;
}

bool same(const std::vector<File>& a, const std::vector<File>& b) {
    return std::ranges::equal(a, b, [](const File& x, const File& y) { return x.name == y.name && x.bytes == y.bytes; });
}
void sort(std::vector<File>& files) { std::ranges::sort(files, {}, &File::name); }

// (Windows: the files of the saves and the backups pass its 260 characters in a
// long data folder. For the system alone: what is shown and kept in a file is
// the path as it was given.)
fs::path long_form(const fs::path& folder) {
    std::error_code ec;
    const fs::path whole = fs::absolute(folder, ec);
    return ec ? folder : long_folder(whole);
}
bool unfinished(std::string_view name) { return name.starts_with(".qilin.tmp.write."); }  // file_store.cpp's temporaries
bool blank(std::string_view bytes) { return bytes.find_first_not_of('\0') == std::string_view::npos; }

}  // namespace

void set_title(uint32_t title_id, std::string_view name) {
    char id[16];
    std::snprintf(id, sizeof id, "%08x", title_id);
    g_title = id;
    g_prefix = std::string(name) + "-saves-";
}

bool collect(const fs::path& given, std::vector<File>& files, std::string* error) {
    const fs::path partition = long_form(given);
    files.clear();
    uint64_t total = 0;
    for (const char* top : {"UDATA", "TDATA"}) {
        const fs::path title = place(partition, std::string(top) + "/" + std::string(g_title));
        std::error_code ec;
        if (!fs::is_directory(title, ec)) continue;
        const auto failed = [&](const fs::path& at, const std::string& why) {
            say(error, utf8_path(at.filename()) + " can't be read" + (why.empty() ? "" : " (" + why + ")"));
            files.clear();
            return false;
        };
        fs::recursive_directory_iterator it(title, ec);
        for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
            std::error_code entry;
            if (!it->is_regular_file(entry) || unfinished(utf8_path(it->path().filename()))) continue;
            File f;
            f.name = own_name(std::string(top) + "/" + std::string(g_title) + "/" + utf8_path(it->path().lexically_relative(title)));
            if (f.name.empty()) continue;  // not a name the console's file system can hold: not the game's
            total += it->file_size(entry);
            if (entry || total > kMost) return failed(it->path(), entry ? entry.message() : "the saves' folder is too large");
            if (!read_file(it->path(), f.bytes)) return failed(it->path(), "");
            f.time = unix_time(it->path());
            files.push_back(std::move(f));
        }
        if (ec) return failed(title, ec.message());
    }
    sort(files);
    return true;
}

std::vector<Save> list(const std::vector<File>& files) {
    std::vector<Save> out;
    const std::string top = "UDATA/" + std::string(g_title) + "/";
    for (const File& f : files) {
        if (!f.name.starts_with(top)) continue;
        const size_t end = f.name.find('/', top.size());
        if (end == std::string::npos) continue;  // the title's own name and pictures
        const std::string folder = f.name.substr(top.size(), end - top.size());
        auto save = std::ranges::find(out, folder, &Save::folder);
        if (save == out.end()) out.push_back({folder, {}, 0, 0, "the game's own file is missing"}), save = std::prev(out.end());
        save->bytes += f.bytes.size();
        const std::string file = lower(std::string_view(f.name).substr(end + 1));
        if (file == "savemeta.xbx") save->name = meta_name(f.bytes);
        if (file != "savemeta.xbx" && file != "saveimage.xbx") {
            save->time = std::max(save->time, f.time);
            // Empty is what a stop or a lost disk cache leaves.
            save->trouble = blank(f.bytes) ? std::string(std::string_view(f.name).substr(end + 1)) + " is empty" : "";
        }
    }
    return out;
}

std::string pack(const std::vector<File>& files) {
    std::string out, directory;
    for (const File& f : files) {
        const uint32_t at = uint32_t(out.size()), crc = crc32(f.bytes), when = dos_time(f.time), size = uint32_t(f.bytes.size());
        std::string common;
        put16(common, 0x0800);  // the name is UTF-8
        put16(common, 0);       // stored
        put32(common, when);
        put32(common, crc);
        put32(common, size);
        put32(common, size);
        put16(common, uint32_t(f.name.size()));
        put16(common, 0);
        out += "PK\3\4";
        put16(out, 20);
        out += common + f.name + f.bytes;
        directory += "PK\1\2";
        put16(directory, 20);
        put16(directory, 20);
        directory += common;
        put16(directory, 0), put16(directory, 0), put16(directory, 0);
        put32(directory, 0);
        put32(directory, at);
        directory += f.name;
    }
    const uint32_t at = uint32_t(out.size());
    out += directory;
    out += "PK\5\6";
    put32(out, 0);
    put16(out, uint32_t(files.size())), put16(out, uint32_t(files.size()));
    put32(out, uint32_t(directory.size()));
    put32(out, at);
    put16(out, 0);
    return out;
}

std::optional<std::vector<File>> unpack(std::string_view in, std::string* error) {
    const auto fail = [&](const char* why) {
        say(error, why);
        return std::nullopt;
    };
    // The end record, within the last 64 KB (a comment may follow it).
    size_t end = in.size() < 22 ? std::string_view::npos : in.rfind("PK\5\6", in.size() - 22);
    if (end == std::string_view::npos || in.size() - end > 22 + 0xFFFF) return fail("it isn't a .zip file, or its end is missing");
    const uint32_t count = get16(in, end + 10);
    size_t at = get32(in, end + 16);
    std::vector<File> files;
    uint64_t total = 0;
    for (uint32_t k = 0; k < count; ++k) {
        if (at > end || end - at < 46 || in.substr(at, 4) != "PK\1\2") return fail("the .zip file is damaged");
        const uint32_t method = get16(in, at + 10), when = get32(in, at + 12), crc = get32(in, at + 16), size = get32(in, at + 24),
                       packed = get32(in, at + 20), name_size = get16(in, at + 28), extra = get16(in, at + 30), comment = get16(in, at + 32),
                       local_at = get32(in, at + 42);
        if (end - at - 46 < name_size) return fail("the .zip file is damaged");
        File f;
        f.name = own_name(in.substr(at + 46, name_size));
        at += size_t(46) + name_size + extra + comment;
        if (f.name.empty()) continue;  // a folder's entry, or not the game's
        if (method != 0 && method != 8) return fail("the .zip file is packed in a way this program doesn't know: pack it again as an ordinary .zip");
        if (local_at > in.size() || in.size() - local_at < 30 || in.substr(local_at, 4) != "PK\3\4") return fail("the .zip file is damaged");
        const size_t body = size_t(local_at) + 30 + get16(in, local_at + 26) + get16(in, local_at + 28);
        if ((!method && packed != size) || body > in.size() || in.size() - body < packed || (total += size) > kMost) return fail("the .zip file is damaged");
        if (method == 0) f.bytes = in.substr(body, size);
        else {  // (as Explorer and the Finder pack)
            std::vector<uint8_t> from(size_t(packed) + kPngPadding), to;
            std::memcpy(from.data(), in.data() + body, packed);
            if (!inflate_raw(std::span<const uint8_t>(from.data(), packed), to, size)) return fail("the .zip file is damaged");
            f.bytes.assign(to.begin(), to.end());
        }
        if (crc32(f.bytes) != crc) return fail("the .zip file is damaged: a file's checksum is wrong");
        f.time = from_dos_time(when);
        files.push_back(std::move(f));
    }
    sort(files);
    if (std::ranges::adjacent_find(files, {}, &File::name) != files.end()) return fail("the .zip file holds a file twice");
    if (files.empty()) return fail("it holds no saves of this game");
    return files;
}

std::optional<std::vector<File>> open(const fs::path& given, std::string* error) {
    const fs::path source = long_form(given);
    std::error_code ec;
    if (!fs::is_directory(source, ec)) {
        std::string bytes;
        if (!read_file(source, bytes)) {
            say(error, fs::exists(source, ec) ? "it can't be read" : "there's no such file or folder");
            return std::nullopt;
        }
        return unpack(bytes, error);
    }
    // The folder itself, or what holds or is one of the folders the saves are in.
    fs::path whole = normal_path(fs::absolute(source, ec));
    if (ec) whole = source;
    if (!whole.has_filename()) whole = whole.parent_path();  // "folder/"
    std::vector<fs::path> partitions = {whole / "partition1", whole, whole / "data" / "partition1"};
    if (const std::string name = lower(utf8_path(whole.filename())); name == "udata") partitions.push_back(whole.parent_path());
    else if (name == g_title) partitions.push_back(whole.parent_path().parent_path());
    for (const fs::path& partition : partitions) {
        std::vector<File> files;
        if (!collect(partition, files, error)) return std::nullopt;
        if (!files.empty()) return files;
    }
    say(error, "it holds no saves of this game (no UDATA/" + g_title + " folder)");
    return std::nullopt;
}

bool restore(const fs::path& given, const std::vector<File>& files, std::string* error) {
    const fs::path partition = long_form(given);
    struct Before {
        fs::path path;
        std::optional<std::string> bytes;  // none: it wasn't there
        int64_t time = 0;
    };
    std::vector<Before> done;
    std::vector<fs::path> made;  // folders, the outer ones first
    const auto undo = [&] {
        for (const Before& b : done) {
            std::error_code ec;
            if (!b.bytes) fs::remove(b.path, ec);
            else if (atomic_write(b.path, *b.bytes)) set_unix_time(b.path, b.time);
        }
        // (An empty folder is a save to the game. One with something in it stays.)
        for (auto it = made.rbegin(); it != made.rend(); ++it) {
            std::error_code ec;
            fs::remove(*it, ec);
        }
    };
    for (const File& f : files) {
        Before b;
        b.path = place(partition, f.name);
        std::error_code ec;
        const size_t before = made.size();
        for (fs::path folder = b.path.parent_path(); folder.has_relative_path() && !fs::exists(folder, ec); folder = folder.parent_path()) made.push_back(folder);
        std::reverse(made.begin() + std::ptrdiff_t(before), made.end());
        fs::create_directories(b.path.parent_path(), ec);
        if (fs::exists(b.path, ec)) {
            std::string bytes;
            if (!read_file(b.path, bytes)) {
                say(error, f.name + " can't be read, so it isn't replaced");
                undo();
                return false;
            }
            b.time = unix_time(b.path);
            b.bytes = std::move(bytes);
        }
        if (!atomic_write(b.path, f.bytes)) {
            say(error, f.name + " can't be written (a full or read-only disk?)");
            undo();
            return false;
        }
        set_unix_time(b.path, f.time);
        done.push_back(std::move(b));
    }
    return true;
}

// Whether back_up made that name itself. "… before the boss.zip" or "… - Copy.zip" is the player's: listed, never deleted.
static bool made_here(const fs::path& file) {
    const std::string name = utf8_path(file.filename());
    const std::string after = name.substr(g_prefix.size() + 15, name.size() - g_prefix.size() - 15 - kSuffix.size());
    return after.empty() || (after.size() == 3 && after[0] == '_' && after.find_first_not_of("0123456789", 1) == std::string::npos);
}

static int64_t now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
static std::string stamp(int64_t time) {  // "20261222-142530", local
    const std::tm t = local(time);
    char text[32];
    return std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &t) ? text : "";
}
// The stamp a second after that one, "" for one that is no date.
static std::string second_after(const std::string& text) {
    int year = 0, hour = 0, minute = 0, second = 0;
    unsigned month = 0, date = 0;
    if (std::sscanf(text.c_str(), "%4d%2u%2u-%2d%2d%2d", &year, &month, &date, &hour, &minute, &second) != 6) return {};
    const std::chrono::year_month_day whole{std::chrono::year(year), std::chrono::month(month), std::chrono::day(date)};
    if (!whole.ok() || hour > 23 || minute > 59 || second > 59) return {};
    const auto next = std::chrono::sys_days(whole) + std::chrono::seconds(hour * 3600 + minute * 60 + second + 1);
    const std::chrono::year_month_day on{std::chrono::floor<std::chrono::days>(next)};
    const auto left = int((next - std::chrono::sys_days(on)).count());
    if (int(on.year()) > 9999) return {};
    char out[32];
    std::snprintf(out, sizeof out, "%04d%02u%02u-%02d%02d%02d", int(on.year()), unsigned(on.month()), unsigned(on.day()), left / 3600, left / 60 % 60, left % 60);
    return out;
}

std::vector<Backup> backups(const fs::path& folder) {
    std::vector<Backup> out;
    std::error_code ec;
    for (fs::directory_iterator it(long_form(folder), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8_path(it->path().filename());
        // "road-rage-saves-20261222-142530.zip", with "_02" after the time for a second one within the second.
        if (!name.starts_with(g_prefix) || !name.ends_with(kSuffix) || name.size() < g_prefix.size() + 15 + kSuffix.size()) continue;
        const std::string t = name.substr(g_prefix.size(), 15);
        if (t[8] != '-' || std::ranges::count_if(t, [](char ch) { return ch >= '0' && ch <= '9'; }) != 14) continue;
        std::string when = t;
        // One named by a clock that ran ahead (or after such a one: back_up) is dated by when it was written.
        if (const auto written = it->last_write_time(ec); !ec && t > stamp(now() + 60))
            when = std::min(t, stamp(std::chrono::floor<std::chrono::seconds>(qilin::unix_time(written)).count()));
        ec.clear();
        out.push_back({folder / it->path().filename(), when.substr(0, 4) + "-" + when.substr(4, 2) + "-" + when.substr(6, 2) + " " + when.substr(9, 2) + ":" + when.substr(11, 2)});
    }
    std::ranges::sort(out, [](const Backup& a, const Backup& b) { return a.file.filename().native() > b.file.filename().native(); });
    return out;
}

bool back_up(const fs::path& folder, const std::vector<File>& files, size_t keep, fs::path* made, std::string* error, const fs::path& spare) {
    if (made) made->clear();
    if (list(files).empty()) return true;
    std::vector<Backup> before = backups(folder);
    std::string when = stamp(now());
    const auto has_these = [&](const Backup& b) {
        std::string bytes;
        if (!read_file(long_form(b.file), bytes)) return false;
        const auto its = unpack(bytes, nullptr);
        return its && same(*its, files);
    };
    if (!before.empty() && has_these(before.front())) return true;
    // The names give the order, and are in local time: in the hour that comes twice as summer time ends, or after a
    // clock set back, a new one named by the clock came behind the older ones, was offered as older, and went first.
    // It is named after the newest instead (which stands at its own date: backups).
    if (!before.empty())
        if (const std::string first = utf8_path(before.front().file.filename()).substr(g_prefix.size(), 15); first > when)
            if (const std::string next = second_after(first); !next.empty()) when = next;
    std::error_code ec;
    fs::create_directories(long_form(folder), ec);
    const std::string archive = pack(files);
    fs::path file;
    bool ok = false;
    // Within the second of the newest: after it by name too, whichever of the others are gone.
    const std::string stem = std::string(g_prefix) + when, newest = before.empty() ? "" : utf8_path(before.front().file.filename());
    int n = !newest.starts_with(stem) ? 1 : newest[stem.size()] == '_' ? std::atoi(newest.c_str() + stem.size() + 1) + 1 : 2;
    for (; n < 100 && !ok; ++n) {
        char again[8] = "";
        if (n > 1) std::snprintf(again, sizeof again, "_%02d", n);
        file = folder / (stem + again + std::string(kSuffix));
        if (fs::exists(long_form(file), ec)) continue;
        ok = atomic_create(long_form(file), archive);
        if (!ok) break;
    }
    if (!ok) {
        say(error, utf8_path(folder) + " can't be written to");
        return false;
    }
    if (made) *made = file;
    std::erase_if(before, [](const Backup& b) { return !made_here(b.file); });
    // `before` is newest first: `many` of them more than may stay. The last of
    // each day is the first of that day here.
    size_t many = before.size() + 1 > keep ? before.size() + 1 - keep : 0;
    std::vector<bool> gone(before.size());
    const auto drop = [&](size_t k) {
        if (!many || gone[k] || before[k].file == spare) return;
        gone[k] = true, --many;
        fs::remove(long_form(before[k].file), ec);
    };
    for (size_t k = before.size(); k-- > std::max<size_t>(1, keep * 2 / 3);)
        if (before[k].when.substr(0, 10) == before[k - 1].when.substr(0, 10)) drop(k);
    for (size_t k = before.size(); k-- > 0;) drop(k);
    return true;
}

namespace {

std::string date(int64_t time) {
    const std::tm t = local(time);
    char text[32];
    return time > 0 && std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &t) ? text : "(no date)";
}

// What is there first goes into a backup: nothing is written over that isn't kept.
bool put_back(const fs::path& data, const std::vector<File>& files, const fs::path& from, std::string* why) {
    std::vector<File> now;
    return collect(data / "partition1", now, why) && back_up(backup_folder(data), now, kKeepBackups, nullptr, why, from) &&
           restore(data / "partition1", files, why);
}

}  // namespace

int run(const Command& command, const fs::path& data) {
    using What = Command::What;
    const auto fail = [](const std::string& why) {
        std::fprintf(stderr, "qilin_run: %s\n", why.c_str());
        return 1;
    };
    std::error_code ec;
    const bool writes = command.what == What::Import || command.what == What::Restore;
    if (!fs::is_directory(data, ec)) {
        if (!writes) return fail("there are no saves: the data folder " + utf8_path(data) + " isn't there");
        fs::create_directories(data, ec);
        if (ec) return fail("the data folder " + utf8_path(data) + " can't be made: " + ec.message());
    }
    const fs::path folder = backup_folder(data);
    std::string why;
    std::vector<File> files;
    if (!writes && !collect(data / "partition1", files, &why)) return fail("the saves can't be read: " + why);
    if (command.what == What::List) {
        const auto show = [](const std::vector<File>& of, const char* indent) {
            for (const Save& s : list(of))
                std::printf("%s%s  %s  %s%s%s\n", indent, s.folder.c_str(), date(s.time).c_str(), s.name.empty() ? "(no name)" : s.name.c_str(),
                            s.trouble.empty() ? "" : "  - damaged: ", s.trouble.c_str());
        };
        std::printf("Saves in %s:\n", utf8_path(data).c_str());
        show(files, "  ");
        if (list(files).empty()) std::printf("  none\n");
        const std::vector<Backup> all = backups(folder);
        std::printf("Backups in %s (--restore-saves N puts one back):\n", utf8_path(folder).c_str());
        for (size_t k = 0; k < all.size(); ++k) {
            const auto held = open(all[k].file, &why);
            std::printf("  %zu: %s%s%s\n", k + 1, all[k].when.c_str(), held ? "" : "  - can't be used: ", held ? "" : why.c_str());
            if (held) show(*held, "       ");
        }
        if (all.empty()) std::printf("  none\n");
        return 0;
    }
    if (command.what == What::Export) {
        if (list(files).empty()) return fail("there are no saves in " + utf8_path(data));
        fs::path to = native_path(command.value);
        if (fs::is_directory(to, ec)) to /= g_prefix.substr(0, g_prefix.size() - 1) + std::string(kSuffix);
        if (fs::exists(to, ec)) return fail(utf8_path(to) + " is there already: give another name");
        if (!atomic_create(to, pack(files))) return fail(utf8_path(to) + " can't be written");
        std::printf("%zu save%s written to %s (--import-saves takes it on another computer)\n", list(files).size(), list(files).size() == 1 ? "" : "s", utf8_path(to).c_str());
        return 0;
    }
    fs::path from = native_path(command.value);
    if (command.what == What::Restore) {
        size_t n = 0;
        const std::string& v = command.value;
        if (const auto [end, error] = std::from_chars(v.data(), v.data() + v.size(), n); error == std::errc{} && end == v.data() + v.size()) {
            const std::vector<Backup> all = backups(folder);
            if (!n || n > all.size()) return fail("there's no backup " + v + ": --list-saves shows them");
            from = all[n - 1].file;
        }
    }
    const auto put = open(from, &why);
    if (!put) return fail(utf8_path(from) + " can't be used: " + why);
    if (!platform::lock_folder(data, "qilin_run.lock", 0)) return fail("the game is running: close it first");
    const bool done = put_back(data, *put, from, &why);
    platform::unlock_folder();
    if (!done) return fail("the saves are left as they were: " + why);
    std::printf("Put in place from %s:\n", utf8_path(from).c_str());
    for (const Save& s : list(*put)) std::printf("  %s  %s\n", s.folder.c_str(), s.name.c_str());
    return 0;
}

std::string back_up_at_start(const fs::path& data) {
    std::vector<File> files;
    std::string why;
    if (collect(data / "partition1", files, &why) && back_up(backup_folder(data), files, kKeepBackups, nullptr, &why)) return {};
    return why;
}

}  // namespace qilin::host::save_box
