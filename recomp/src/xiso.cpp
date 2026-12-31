#include "xiso.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <map>
#include <set>
#include <stdexcept>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "path.hpp"
#include "strf.hpp"

namespace qilin {

namespace {

namespace fs = std::filesystem;

constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";  // 20 bytes
constexpr size_t kMagicLen = 20;
constexpr uint32_t kVolumeSector = 32;
// Where the game partition starts: an image of the partition alone, then
// full-disc dumps of an original Xbox disc and of the later disc layouts.
constexpr uint64_t kPartitionOffsets[] = {0, 0x18300000ull, 0x0FD90000ull, 0x02080000ull};
constexpr uint8_t kAttrDirectory = 0x10;
constexpr int kMaxDepth = 64;
constexpr size_t kMaxEntries = 1u << 20;
constexpr char kCutShort[] = ": it is cut short, only ";

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

bool extract_name_ok(std::string_view name) {
    if (name.empty() || name.back() == '.' || name.back() == ' ' ||
        name.find_first_of("<>:\"/\\|?*") != std::string_view::npos ||
        std::ranges::any_of(name, [](unsigned char c) { return c < 32; }))
        return false;
    std::string device(name.substr(0, name.find('.')));
    while (device.ends_with(' ')) device.pop_back();
    std::ranges::transform(device, device.begin(), lower);
    if (device == "con" || device == "prn" || device == "aux" || device == "nul" ||
        device == "conin$" || device == "conout$")
        return false;
    if (device.starts_with("com") || device.starts_with("lpt")) {
        const std::string_view digit = std::string_view(device).substr(3);
        if ((digit.size() == 1 && digit[0] >= '1' && digit[0] <= '9') ||
            digit == "\xC2\xB9" || digit == "\xC2\xB2" || digit == "\xC2\xB3")
            return false;
    }
    return true;
}

std::expected<fs::path, std::string> extraction_path(std::string_view path) {
    fs::path relative;
    for (;;) {
        const auto slash = path.find('/');
        const std::string_view name = path.substr(0, slash);
        if (!extract_name_ok(name)) return std::unexpected("the disc contains a name that cannot be extracted safely");
        try {
            const fs::path component = native_path(name);
            if (component.has_root_path() || component.has_parent_path())
                return std::unexpected("the disc contains a path that is not relative to the extraction folder");
            relative /= component;
        } catch (const std::system_error& e) {  // (filesystem_error is one; MSVC throws the plain one for bytes that aren't UTF-8)
            return std::unexpected("cannot convert a disc file name: " + e.code().message());
        } catch (const std::runtime_error&) {  // (libc++, which the downloads have, throws this)
            return std::unexpected("cannot convert a disc file name");
        }
        if (slash == std::string_view::npos) return relative;
        path.remove_prefix(slash + 1);
    }
}

std::string path_error(const char* action, const fs::path& path, const std::error_code& error) {
    return std::string(action) + " " + utf8_path(path) + ": " + error.message();
}

std::expected<fs::file_status, std::string> extraction_status(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory) return fs::file_status(fs::file_type::not_found);
    if (ec) return std::unexpected(path_error("cannot inspect", path, ec));
    if (fs::is_symlink(status)) return std::unexpected("refusing to extract through the link " + utf8_path(path));
#if defined(_WIN32)
    if (fs::exists(status)) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const std::error_code error(GetLastError(), std::system_category());
            return std::unexpected(path_error("cannot inspect", path, error));
        }
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return std::unexpected("refusing to extract through the reparse point " + utf8_path(path));
    }
#endif
    return status;
}

std::expected<void, std::string> extraction_directory(const fs::path& root, const fs::path& relative) {
    fs::path dir = root;
    for (const auto& part : relative) {
        dir /= part;
        const auto status = extraction_status(dir);
        if (!status) return std::unexpected(status.error());
        if (fs::is_directory(*status)) continue;
        if (fs::exists(*status)) return std::unexpected("the extraction destination is not a directory: " + utf8_path(dir));
        std::error_code ec;
        if (!fs::create_directory(dir, ec)) {
            if (ec) return std::unexpected(path_error("cannot create", dir, ec));
            return std::unexpected("the extraction directory changed while opening it: " + utf8_path(dir));
        }
    }
    return {};
}

// A staging folder an extraction that was stopped (the window closed, a power
// cut) left in the output folder: only its payload in it, untouched for an
// hour, so not one another extraction is writing.
void remove_abandoned_stage(const fs::path& stage) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(stage, ec)) || ec) return;
    for (fs::directory_iterator it(stage, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() != "payload") return;
    if (ec) return;
    const fs::path payload = stage / "payload";
    const bool has_payload = fs::is_regular_file(fs::symlink_status(payload, ec));
    const auto written = fs::last_write_time(has_payload ? payload : stage, ec);
    if (ec || fs::file_time_type::clock::now() - written < std::chrono::hours(1)) return;
    if (has_payload) fs::remove(payload, ec);
    fs::remove(stage, ec);
}

// A file replaces its final destination only after both the image read and
// the output close have succeeded. The staging directory is created exclusively,
// one for the whole extraction, under a name the disc doesn't use.
std::expected<fs::path, std::string> extraction_stage(const Xiso& disc, const fs::path& parent) {
    for (unsigned n = 0; n < 256; ++n) {
        const std::string name = ".qilin-extract-" + std::to_string(n);
        if (disc.find(name)) continue;
        const fs::path stage = parent / name;
        remove_abandoned_stage(stage);
        std::error_code ec;
        if (fs::create_directory(stage, ec)) return stage;
        if (ec && ec != std::errc::file_exists) return std::unexpected(path_error("cannot create", stage, ec));
    }
    return std::unexpected("cannot make a temporary extraction directory in " + utf8_path(parent));
}

}  // namespace

namespace {

bool read_image(std::ifstream& file, uint64_t offset, std::span<uint8_t> out) {
    file.clear();
    file.seekg(std::streamoff(offset));
    return bool(file.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size())));
}

std::streamoff image_size(std::ifstream& file) {
    file.seekg(0, std::ios::end);
    return file.tellg();
}

// "4.7 GB", "300 MB", "12 bytes".
std::string size_text(uint64_t bytes) {
    if (bytes >= 1000000000) return strf("%.1f GB", double(bytes) / 1e9);
    if (bytes >= 1000000) return strf("%.0f MB", double(bytes) / 1e6);
    return strf("%llu bytes", static_cast<unsigned long long>(bytes));
}

// What an image that has no Xbox volume is, by the signatures of the formats
// players' files come in; empty when none fits.
std::string format_of(const Xiso::ReadFn& read, uint64_t size) {
    if (size == 0) return "an empty file: copy or make the image again";
    uint8_t head[32] = {};
    if (!read(0, std::span(head).first(size_t(std::min<uint64_t>(size, sizeof head))))) return {};
    const auto starts = [&](std::string_view magic, size_t at = 0) { return std::memcmp(head + at, magic.data(), magic.size()) == 0; };
    constexpr std::string_view unpack = ": unpack it, then choose the disc image or the folder that was in it";
    if (starts("PK\x03\x04")) return "a zip archive" + std::string(unpack);
    if (starts("7z\xBC\xAF\x27\x1C")) return "a 7z archive" + std::string(unpack);
    if (starts("Rar!\x1A\x07")) return "a RAR archive" + std::string(unpack);
    if (starts("\x1F\x8B")) return "a gzip archive" + std::string(unpack);
    constexpr std::string_view convert = ": turn it back into a plain .iso first, with the tool that made it";
    if (starts("CISO")) return "a compressed disc image (CSO)" + std::string(convert);
    if (starts("CCIM")) return "a compressed disc image (CCI)" + std::string(convert);
    if (starts("MComprHD")) return "a compressed disc image (CHD)" + std::string(convert);
    if (starts("XBEH") || starts(std::string_view("XE\0\0", 4))) return "an Xbox program, not a disc: choose the extracted disc's folder, the one that holds default.xbe";
    if (starts("\xC2\x33\x9F\x3D", 0x1C)) return "a GameCube disc image: this needs the Xbox release's disc";
    if (starts("\x5D\x1C\x9E\xA3", 0x18)) return "a Wii disc image: this needs the Xbox release's disc";
    // An ISO 9660 volume: another console's or a PC's disc, or the video part
    // every Xbox disc opens with, which is all an ordinary DVD drive reads.
    uint8_t volume[Xiso::kSector];
    constexpr uint64_t kIsoVolume = 16 * uint64_t(Xiso::kSector);
    if (kIsoVolume + sizeof volume <= size && read(kIsoVolume, volume) && std::memcmp(volume + 1, "CD001", 5) == 0) {
        if (std::memcmp(volume + 8, "PLAYSTATION", 11) == 0) return "a PlayStation disc image: this needs the Xbox release's disc";
        return "an ordinary CD or DVD image, without an Xbox game partition. Copied from an Xbox disc, it is only the short video every "
               "Xbox disc starts with: most PC drives can't read further, so the copy has to be made with an Xbox or a drive that can";
    }
    return {};
}

std::expected<uint64_t, std::string> find_volume_descriptor(
    const Xiso::ReadFn& read, uint64_t size, std::span<uint8_t, Xiso::kSector> vd) {
    constexpr uint32_t kSector = Xiso::kSector;
    std::string problem;
    for (uint64_t part : kPartitionOffsets) {
        const uint64_t at = part + uint64_t(kVolumeSector) * kSector;
        if (at + kSector > size) continue;
        if (!read(at, vd)) {
            if (problem.empty()) problem = strf("cannot read the volume descriptor at %#llx", static_cast<unsigned long long>(at));
            continue;
        }
        if (std::memcmp(vd.data(), kMagic, kMagicLen) != 0) continue;
        if (std::memcmp(vd.data() + kSector - kMagicLen, kMagic, kMagicLen) != 0) {
            problem = strf("the volume descriptor at %#llx has no closing signature", static_cast<unsigned long long>(at));
            continue;
        }
        return part;
    }
    if (!problem.empty()) return std::unexpected(std::move(problem) + ". The image is damaged or cut short: make a new copy of your disc.");
    if (const std::string other = format_of(read, size); !other.empty()) return std::unexpected("not an Xbox disc image but " + other);
    return std::unexpected(std::string("not an Xbox disc image: no volume descriptor (\"") + kMagic + "\") where one should be");
}

// A split image's part: what comes before and after its number in its file
// name, and the number's digits (none: the name isn't a part's).
struct PartName {
    std::string before, after;
    size_t digits = 0;
    unsigned number = 0;
    fs::path at(const fs::path& folder, unsigned n) const {
        std::string text = std::to_string(n);
        if (text.size() < digits) text.insert(0, digits - text.size(), '0');
        return existing_any_case(folder / native_path(before + text + after));
    }
};
PartName part_name(const fs::path& path) {
    PartName part;
    std::string name = utf8_path(path.filename());
    std::string low = name;
    std::ranges::transform(low, low.begin(), lower);
    for (const std::string_view ext : {".iso", ".xiso"}) {
        if (!low.ends_with(ext)) continue;
        part.after = name.substr(name.size() - ext.size());
        name.resize(name.size() - ext.size());
        break;
    }
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return {};
    const std::string digits = name.substr(dot + 1);
    // NAME.1.iso, or NAME.001 (NAME.iso.001).
    if (digits.empty() || digits.size() > 3 || (part.after.empty() && digits.size() != 3) ||
        digits.find_first_not_of("0123456789") != std::string::npos)
        return {};
    part.before = name.substr(0, dot + 1);
    part.digits = digits.size();
    part.number = unsigned(std::stoul(digits));
    return part.number ? part : PartName{};
}

// The files an image is in, in order: the path itself, and when it is a split
// image's first part those that follow it. One that starts a volume of its
// own isn't a part ("Game v1.1.iso" beside "Game v1.2.iso"). `next` is the
// name the part after the last one would have.
std::vector<fs::path> image_parts(const fs::path& first, std::string& next) {
    std::vector<fs::path> parts{first};
    const PartName name = part_name(first);
    if (name.number != 1) return parts;
    for (unsigned n = 2; n < 1000; ++n) {
        const fs::path part = name.at(first.parent_path(), n);
        std::error_code ec;
        if (!fs::is_regular_file(part, ec) || Xiso::has_volume_descriptor(part)) {
            next = utf8_path(part.filename());
            break;
        }
        parts.push_back(part);
    }
    return parts;
}

}  // namespace

fs::path Xiso::first_part(const fs::path& path) {
    const PartName name = part_name(path);
    if (name.number < 2 || has_volume_descriptor(path)) return path;
    const fs::path first = name.at(path.parent_path(), 1);
    return has_volume_descriptor(first) ? first : path;
}

std::string Xiso::other_format(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};
    std::ifstream file(path, std::ios::binary);
    const std::streamoff size = image_size(file);
    if (size < 0) return {};
    return format_of([&file](uint64_t offset, std::span<uint8_t> out) { return read_image(file, offset, out); }, uint64_t(size));
}

bool Xiso::has_volume_descriptor(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    std::ifstream file(path, std::ios::binary);
    const std::streamoff size = image_size(file);
    if (size < 0) return false;
    uint8_t vd[kSector];
    return find_volume_descriptor([&file](uint64_t offset, std::span<uint8_t> out) {
        return read_image(file, offset, out);
    }, uint64_t(size), vd).has_value();
}

std::expected<Xiso, std::string> Xiso::open(const std::string& path) {
    struct Part {
        std::ifstream file;
        uint64_t start = 0, size = 0;
    };
    struct FileReader {
        std::vector<Part> parts;
        std::mutex mutex;
    };
    const fs::path name = first_part(existing_any_case(native_path(path)));
    std::error_code ec;
    if (fs::is_directory(name, ec))
        return std::unexpected("not a readable regular file but a folder: give the disc image itself: " + path);
    if (!fs::is_regular_file(name, ec)) return std::unexpected("not a readable regular file: " + path);
    auto reader = std::make_shared<FileReader>();
    std::string next_part;
    uint64_t total = 0;
    for (const fs::path& part : image_parts(name, next_part)) {
        Part& p = reader->parts.emplace_back();
        p.file.open(part, std::ios::binary);
        if (!p.file) return std::unexpected("cannot open " + utf8_path(part));
        const std::streamoff size = image_size(p.file);
        if (size < 0) return std::unexpected("cannot read the size of " + utf8_path(part));
        p.start = total;
        p.size = uint64_t(size);
        total += p.size;
    }
    auto disc = open([reader](uint64_t offset, std::span<uint8_t> out) {
        std::lock_guard lock(reader->mutex);
        for (Part& p : reader->parts) {
            if (out.empty()) return true;
            if (offset >= p.start + p.size) continue;
            const size_t n = size_t(std::min<uint64_t>(out.size(), p.start + p.size - offset));
            if (!read_image(p.file, offset - p.start, out.first(n))) return false;
            offset += n;
            out = out.subspan(n);
        }
        return out.empty();
    }, total);
    // The first part of a split image, without all the others.
    if (!disc && !next_part.empty() && disc.error().contains(kCutShort))
        return std::unexpected(disc.error() + ". If it is split into parts, " + next_part + " isn't beside the others");
    return disc;
}

std::expected<Xiso, std::string> Xiso::open(ReadFn read, uint64_t size) {
    if (!read) return std::unexpected("no disc reader supplied");
    uint8_t vd[kSector];
    auto partition = find_volume_descriptor(read, size, vd);
    if (!partition) return std::unexpected(std::move(partition.error()));
    Xiso x;
    x.partition_ = *partition;
    x.size_ = size;
    x.read_ = std::move(read);
    const uint32_t root_sector = rd32(vd + 20), root_size = rd32(vd + 24);
    if (root_size != 0) {  // an empty disc has no root directory table
        if (auto r = x.walk(root_sector, root_size, "", 0); !r) return std::unexpected(r.error());
    }
    return x;
}

// A table or a file past the image's end: a copy or a dump that stopped
// early, unless it is further than any disc reaches (a damaged entry).
std::string Xiso::outside(const std::string& what, uint32_t sector, uint32_t size) const {
    constexpr uint64_t kLargestDisc = 9000000000ull;  // a dual-layer DVD, rounded up
    const uint64_t end = partition_ + uint64_t(sector) * kSector + size;
    std::string out = what + strf(" (sector %u, %u bytes) is outside the image", sector, size);
    if (end > kLargestDisc) return out + ": the image is damaged, so copy or make it again";
    return out + kCutShort + size_text(size_) + " of at least " + size_text(end) + " are there. Copy or make it again";
}

std::expected<void, std::string> Xiso::walk(uint32_t sector, uint32_t size, const std::string& prefix, int depth) {
    const std::string where = prefix.empty() ? std::string("the root directory") : "directory " + prefix;
    if (depth > kMaxDepth) return std::unexpected(where + " is nested too deeply (a loop?)");
    const uint64_t at = partition_ + uint64_t(sector) * kSector;
    if (at + size > size_) return std::unexpected(outside(where, sector, size));
    if (size > (64u << 20)) return std::unexpected(where + strf(" is %u bytes, larger than any disc's: the image is damaged", size));
    if (!active_directories_.insert(at).second) return std::unexpected(where + ": directory cycle");
    struct ActiveDirectory {
        std::set<uint64_t>& active;
        uint64_t offset;
        ~ActiveDirectory() { active.erase(offset); }
    } active{active_directories_, at};
    std::vector<uint8_t> dir(size);
    if (!read_(at, dir)) return std::unexpected("cannot read " + where);

    // In-order walk of the tree, without recursion; `seen` catches loops.
    struct Entry {
        std::string name;
        uint32_t sector, size;
        bool directory;
    };
    std::vector<Entry> entries;
    std::set<uint32_t> seen;
    std::map<uint32_t, uint32_t> records;
    std::vector<uint32_t> stack;  // entry offsets whose left subtree is being walked
    uint32_t cur = 0;
    bool descend = true;
    auto check = [&](uint32_t off) -> std::expected<void, std::string> {
        if (uint64_t(off) + 14 > size) return std::unexpected(where + strf(": an entry at %#x is past its end", off));
        const uint8_t len = dir[off + 13];
        if (len == 0 || uint64_t(off) + 14 + len > size) return std::unexpected(where + strf(": the entry at %#x has a bad name length", off));
        return {};
    };
    // A directory table that is empty, or whose first entry is padding, has no entries.
    if (size >= 2 && rd16(dir.data()) == 0xFFFF) return {};
    if (size < 14) return std::unexpected(where + ": truncated directory table");
    while (true) {
        if (descend) {
            if (auto c = check(cur); !c) return c;
            if (!seen.insert(cur).second) return std::unexpected(where + strf(": its tree loops at %#x", cur));
            const uint32_t record_end = cur + 14 + dir[cur + 13];
            const auto next = records.lower_bound(cur);
            if ((next != records.end() && next->first < record_end) ||
                (next != records.begin() && std::prev(next)->second > cur))
                return std::unexpected(where + ": overlapping directory entries");
            records.emplace(cur, record_end);
            if (++entry_count_ > kMaxEntries) return std::unexpected("the disc has too many entries");
            if (seen.size() > kMaxEntries) return std::unexpected(where + " has too many entries");
            const uint32_t left = rd16(&dir[cur]);
            stack.push_back(cur);
            if (left != 0 && left != 0xFFFF) {
                cur = left * 4;
                continue;
            }
        }
        if (stack.empty()) break;
        cur = stack.back();
        stack.pop_back();
        const uint8_t* e = &dir[cur];
        entries.push_back({std::string(reinterpret_cast<const char*>(e + 14), e[13]), rd32(e + 4), rd32(e + 8), (e[12] & kAttrDirectory) != 0});
        const uint32_t right = rd16(e + 2);
        if (right != 0 && right != 0xFFFF) {
            cur = right * 4;
            descend = true;
        } else {
            descend = false;
        }
    }
    std::set<std::string> names;
    for (const Entry& e : entries) {
        if (std::ranges::any_of(e.name, [](unsigned char c) { return c < 32; }))
            return std::unexpected(where + ": control character in a file name");
        std::string key = e.name;
        std::ranges::transform(key, key.begin(), lower);
        if (!names.insert(key).second) return std::unexpected(where + ": duplicate file name " + e.name);
        if (e.name.find('/') != std::string::npos || e.name.find('\\') != std::string::npos || e.name == "." || e.name == "..")
            return std::unexpected(where + ": an entry's name is not a plain file name");
        const std::string path = prefix.empty() ? e.name : prefix + "/" + e.name;
        const uint64_t off = partition_ + uint64_t(e.sector) * kSector;
        if (e.size != 0 && off + e.size > size_) return std::unexpected(outside(path, e.sector, e.size));
        // Empty entries occupy no sectors and can carry an unused sector pointer.
        files_.push_back({path, e.size ? off : std::min(off, size_), e.size, e.directory});
        if (e.directory && e.size != 0)
            if (auto r = walk(e.sector, e.size, path, depth + 1); !r) return r;
    }
    return {};
}

const XisoFile* Xiso::find(std::string_view path) const {
    for (const XisoFile& f : files_)
        if (same_name(f.path, path)) return &f;
    return nullptr;
}

std::expected<std::vector<uint8_t>, std::string> Xiso::read(const XisoFile& f) const {
    if (f.directory) return std::unexpected(f.path + " is a directory");
    if (f.offset > size_ || f.size > size_ - f.offset) return std::unexpected(f.path + " extends outside the disc image");
    if (f.size && !read_) return std::unexpected("no disc reader supplied");
    std::vector<uint8_t> out(f.size);
    if (!out.empty() && !read_(f.offset, out)) return std::unexpected("cannot read " + f.path);
    return out;
}

std::expected<void, std::string> Xiso::copy(const XisoFile& f, std::ostream& out, std::span<uint8_t> buffer) const {
    if (f.directory) return std::unexpected(f.path + " is a directory");
    if (f.offset > size_ || f.size > size_ - f.offset)
        return std::unexpected(f.path + " extends outside the disc image");
    if (f.size && !read_) return std::unexpected("no disc reader supplied");
    if (f.size && buffer.empty()) return std::unexpected("no buffer available to copy " + f.path);
    for (uint64_t pos = 0; pos < f.size;) {
        const auto chunk = buffer.first(size_t(std::min<uint64_t>(buffer.size(), f.size - pos)));
        if (!read_(f.offset + pos, chunk)) return std::unexpected("cannot read " + f.path);
        out.write(reinterpret_cast<const char*>(chunk.data()), std::streamsize(chunk.size()));
        if (!out) return std::unexpected("cannot write " + f.path);
        pos += chunk.size();
    }
    return {};
}

std::expected<XisoExtraction, std::string> extract_xiso(const Xiso& disc, const fs::path& image, const fs::path& root,
                                                       std::string_view only) {
    std::string want(only);
    std::ranges::replace(want, '\\', '/');
    while (want.ends_with('/')) want.pop_back();
    // From the disc's root, as `qilin disc` lists it: "/bundles" is "bundles".
    while (want.starts_with('/')) want.erase(0, 1);
    const bool all = want.empty();

    struct Entry {
        const XisoFile* file;
        fs::path relative;
    };
    std::vector<Entry> entries;
    for (const auto& file : disc.files()) {
        const std::string_view name(file.path);
        const bool below = name.size() > want.size() && name[want.size()] == '/' && same_name(name.substr(0, want.size()), want);
        if (!all && !below && !same_name(name, want)) continue;
        auto relative = extraction_path(name);
        if (!relative) return std::unexpected(relative.error());
        entries.push_back({&file, std::move(*relative)});
    }
    if (entries.empty() && !all) return std::unexpected("nothing on the disc is named " + want);

    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) return std::unexpected(path_error("cannot create", root, ec));
    if (const auto status = extraction_status(root); !status) return std::unexpected(status.error());
    fs::path output_root = fs::canonical(root, ec);
    if (ec) return std::unexpected(path_error("cannot open", root, ec));
#if defined(_WIN32)
    // Given as \\?\C:\... (the launcher does so for a folder deep inside others), whose files may
    // lie past Windows' 260 characters: canonical can take that off, and it is put back.
    const bool any_length = root.native().starts_with(L"\\\\?\\");
    if (any_length && !output_root.native().starts_with(L"\\\\?\\"))
        output_root = output_root.native().starts_with(L"\\\\") ? fs::path(L"\\\\?\\UNC\\" + output_root.native().substr(2))
                                                              : fs::path(L"\\\\?\\" + output_root.native());
#endif
    // The root's program last (xiso.hpp): default.xbe, or the E3 2001 demo's.
    std::ranges::stable_partition(entries, [](const Entry& e) {
        return !same_name(e.file->path, "default.xbe") && !same_name(e.file->path, "simpsons.xbe");
    });
    // Before anything is written: names Windows can't make in that folder,
    // and the room the files need beyond what they replace.
    uint64_t needed = 0;
    for (const auto& [file, relative] : entries) {
        const fs::path dest = output_root / relative;
#if defined(_WIN32)
        if (!any_length && dest.native().size() >= (file->directory ? MAX_PATH - 12 : MAX_PATH))
            return std::unexpected("the path would be too long for Windows (" + utf8_path(dest) + "): choose a folder with a shorter path");
#endif
        if (file->directory) continue;
        std::error_code size_error;
        const uint64_t old = fs::is_regular_file(fs::symlink_status(dest, size_error)) ? uint64_t(fs::file_size(dest, size_error)) : 0;
        if (size_error || old < file->size) needed += file->size - (size_error ? 0 : old);
    }
    if (const auto space = fs::space(output_root, ec); !ec && space.capacity != 0 && space.available < needed)
        return std::unexpected("not enough room in " + utf8_path(output_root) + ": the files need " + size_text(needed) + " more, and " +
                               size_text(space.available) + " are free. Free some, or choose a folder on another drive");
    ec.clear();
    const auto stage = extraction_stage(disc, output_root);
    if (!stage) return std::unexpected(stage.error());
    struct StagedFile {
        fs::path directory, file;
        ~StagedFile() {
            std::error_code error;
            fs::remove(file, error);
            fs::remove(directory, error);
        }
    } staged{*stage, *stage / "payload"};
    std::vector<uint8_t> buffer(1u << 20);
    XisoExtraction result;
    for (const auto& [file, relative] : entries) {
        const auto made = extraction_directory(output_root, file->directory ? relative : relative.parent_path());
        if (!made) return std::unexpected(made.error());
        if (file->directory) continue;
        const fs::path dest = output_root / relative;
        const auto status = extraction_status(dest);
        if (!status) return std::unexpected(status.error());
        if (fs::exists(*status)) {
            if (!fs::is_regular_file(*status)) return std::unexpected("the extraction destination is not a file: " + utf8_path(dest));
            if (fs::equivalent(dest, image, ec)) return std::unexpected("refusing to overwrite the source disc image: " + utf8_path(dest));
            if (ec) return std::unexpected(path_error("cannot check", dest, ec));
        }
        std::ofstream stream(staged.file, std::ios::binary);
        if (!stream) return std::unexpected("cannot open a temporary output file for " + utf8_path(dest));
        if (const auto copied = disc.copy(*file, stream, buffer); !copied) return std::unexpected(copied.error());
        stream.close();
        if (!stream) return std::unexpected("cannot finish writing " + utf8_path(dest));
        fs::rename(staged.file, dest, ec);
        if (ec) return std::unexpected(path_error("cannot replace", dest, ec));
        ++result.files;
        result.bytes += file->size;
    }
    return result;
}

}  // namespace qilin
