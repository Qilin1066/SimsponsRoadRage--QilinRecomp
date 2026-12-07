// `qilin identify` (identify.hpp), as GBTGhoulies--QilinRecomp's, with this
// game's build and folders, and a disc image told apart from other files.
#include "identify.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <system_error>
#include <vector>

#include "path.hpp"
#include "game_file.hpp"
#include "sha256.hpp"
#include "xbe.hpp"
#include "xiso.hpp"

namespace qilin {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kExtract =
    "Extract the whole disc image (with extract-xiso or xdvdfs, for example) and choose the folder that holds default.xbe.";

Identity answer(int code, std::string message) {
    Identity i;
    i.code = code;
    i.ok = code == 0;
    i.message = std::move(message);
    return i;
}

// "EA-019": the title ID as the box and the certificate show it.
std::string product_id(uint32_t title_id) {
    const char a = char(title_id >> 24), b = char((title_id >> 16) & 0xFF);
    if (std::isupper(static_cast<unsigned char>(a)) && std::isupper(static_cast<unsigned char>(b)))
        return std::format("{}{}-{:03}", a, b, title_id & 0xFFFF);
    return std::format("{:08X}", title_id);
}

// The certificate's game regions, in words: "USA", "Japan", "Europe".
std::string region_text(uint32_t region) {
    std::string out;
    auto add = [&](std::string_view s) {
        if (!out.empty()) out += ", ";
        out += s;
    };
    if (region & 1) add("USA");
    if (region & 2) add("Japan");
    if (region & 4) add("Europe");
    return out;
}

std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (u < 0x20) {
            out += std::format("\\u{:04x}", unsigned(u));
        } else {
            out += c;  // UTF-8 as it is
        }
    }
    return out + "\"";
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// The entry of `dir` named `name`, whatever its case (an extraction may
// change the disc's capitals, and Linux and macOS tell them apart).
std::optional<fs::directory_entry> find_entry(const fs::path& dir, std::string_view name) {
    const std::string want = lower(std::string(name));
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (lower(utf8_path(it->path().filename())) == want) return *it;
    return std::nullopt;
}

// Whether `file` is an Xbox disc image (its file system reads).
bool is_xiso(const fs::path& file) { return Xiso::open(utf8_path(file)).has_value(); }

// Why a folder with no default.xbe can't be used, as helpfully as it can
// say: a disc image in it (not yet extracted), or the extracted disc one
// folder further down.
std::string no_xbe(const fs::path& folder) {
    std::error_code ec;
    std::optional<std::string> image, inner;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8_path(it->path().filename());
        std::error_code entry_ec;
        if (it->is_directory(entry_ec)) {
            if (!inner) {
                const auto xbe = find_entry(it->path(), "default.xbe");
                if (xbe && xbe->is_regular_file(entry_ec)) inner = name;
            }
        } else if (!image && it->is_regular_file(entry_ec)) {
            const std::string ext = lower(utf8_path(it->path().extension()));
            if ((ext == ".iso" || ext == ".xiso") && is_xiso(it->path())) image = name;
        }
    }
    if (inner) return std::format("There's no default.xbe in this folder, but the folder {} inside it has one: choose that folder.", *inner);
    if (image)
        return std::format("This folder holds the disc image {}, not the extracted disc. {}", *image, kExtract);
    return "There's no default.xbe in this folder. " + std::string(kExtract);
}

std::string describe(const SupportedBuild& b) { return std::format("{}, {} (built {})", b.title, b.product, xbe_date(b.timestamp)); }

}  // namespace

std::string xbe_date(uint32_t timestamp) {
    // Days since 1970-01-01 to a civil date (Howard Hinnant's algorithm).
    const int64_t z = int64_t(timestamp / 86400) + 719468;
    const int64_t era = z / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    static constexpr std::array<std::string_view, 12> kMonths = {"January", "February", "March",     "April",   "May",      "June",
                                                                 "July",    "August",   "September", "October", "November", "December"};
    return std::format("{} {} {}", day, kMonths[size_t(month - 1)], year);
}

Identity identify_xbe(std::span<const uint8_t> bytes, std::string_view missing_folder, const SupportedBuild& build) {
    const std::string wanted = " This download is for " + describe(build) + ".";
    auto xbe = Xbe::parse(bytes);
    if (!xbe)
        return answer(2, "Its default.xbe isn't a readable Xbox program: the disc may not have been extracted completely. " + std::string(kExtract));
    const XbeCertificate& cert = xbe->cert;
    Identity i = answer(0, "");
    i.id = product_id(cert.title_id);
    i.version = std::to_string(cert.version);
    const std::string region = region_text(cert.region);
    const std::string name = cert.title_name.empty() ? "an Xbox game" : cert.title_name;
    i.title = cert.title_name.empty() ? std::string() : region.empty() ? cert.title_name : cert.title_name + " (" + region + ")";
    if (cert.title_id != build.title_id) {
        i.code = 3;
        i.ok = false;
        i.message = std::format("This is {} ({}), not {}.{}", name, region.empty() ? i.id : region + ", " + i.id, build.game, wanted);
        return i;
    }
    if (xbe->timestamp != build.timestamp) {
        i.code = 3;
        i.ok = false;
        i.message = std::format("This is {}{}, but another release of it: its default.xbe was built {}, version {}.{}", build.game,
                                region.empty() ? std::string() : " (" + region + ")", xbe_date(xbe->timestamp), i.version, wanted);
        return i;
    }
    const std::string hash = build.playable ? std::string() : sha256_hex(bytes);
    if (!build.playable && !build.matches_hash(hash)) {
        i.code = 3;
        i.ok = false;
        i.message = std::format(
            "This default.xbe has the expected title ID and build date, but its SHA-256 differs from the recorded build of {}. "
            "The product code {} / title ID {:08X} identifies the game, not the exact executable. "
            "Expected SHA-256: {}. Found SHA-256: {}. "
            "Use the original, unmodified default.xbe from your disc. If it still fails, include these hashes in your issue report.",
            build.title, build.product, build.title_id, build.sha256, hash);
        return i;
    }
    i.title = std::string(build.title);
    if (!missing_folder.empty()) {
        i.code = 2;
        i.ok = false;
        i.message = std::format("This default.xbe is the right one, {}, but the folder has no {} folder beside it: extract the whole disc, not "
                                "just default.xbe, and choose the folder that holds both.",
                                build.title, missing_folder);
        return i;
    }
    i.message = std::format("This is {}, {} (built {}): {}.", build.title, i.id, xbe_date(xbe->timestamp),
                            build.playable ? "the right disc" : "recognised for analysis");
    return i;
}

const SupportedBuild& detect_build(const std::vector<uint8_t>& bytes) {
    if (const SupportedBuild* build = find_game_hash(sha256_hex(bytes))) return *build;
    if (const auto xbe = Xbe::parse(bytes))
        for (const SupportedBuild* candidate : kGameBuilds)
            if (candidate->title_id == xbe->cert.title_id) return *candidate;
    return kRoadRage;
}

template <class HasFolder>
std::string_view missing_folder(const SupportedBuild& build, HasFolder has_folder) {
    for (const std::string_view needed : build.disc_folders)
        if (!needed.empty() && !has_folder(needed)) return needed;
    return {};
}

std::string_view missing_disc_folder(const SupportedBuild& build, const fs::path& folder) {
    return missing_folder(build, [&](std::string_view needed) {
        std::error_code ec;
        const auto entry = find_entry(folder, needed);
        return entry && entry->is_directory(ec);
    });
}

std::string_view missing_disc_folder(const SupportedBuild& build, const Xiso& disc) {
    return missing_folder(build, [&](std::string_view needed) {
        const auto* entry = disc.find(needed);
        return entry && entry->directory;
    });
}

Identity identify(const fs::path& input, std::string_view want, bool allow_disc_image) {
    const SupportedBuild* build = want.empty() ? nullptr : find_game_build(want);
    if (!want.empty() && !build) return answer(2, "This recompiler knows no build called " + std::string(want) + ".");
    std::error_code ec;
    const fs::file_status status = fs::status(input, ec);
    if (ec || !fs::exists(status)) return answer(2, "Can't find " + utf8_path(input) + ": the folder may have been moved, renamed or removed.");

    fs::path folder, xbe_path;
    if (fs::is_directory(status)) {
        folder = input;
        // Whatever its case, as `qilin lift` and the runtime find it.
        const auto entry = find_entry(folder, "default.xbe");
        if (!entry || !entry->is_regular_file(ec)) return answer(2, no_xbe(folder));
        xbe_path = entry->path();
    } else {
        // A file: default.xbe itself (its folder is the disc's), else the
        // disc image, or something that isn't an Xbox disc at all.
        if (lower(utf8_path(input.filename())) != "default.xbe") {
            if (allow_disc_image) {
                const auto disc = Xiso::open(utf8_path(input));
                if (!disc) return answer(2, "Can't open this Xbox disc image: " + disc.error());
                const auto* executable = disc->find("default.xbe");
                if (!executable || executable->directory) return answer(2, "This Xbox disc image has no default.xbe at its root.");
                if (executable->size > kMaxExecutableBytes) return answer(2, "This disc's default.xbe exceeds 64 MB.");
                const auto bytes = disc->read(*executable);
                if (!bytes) return answer(2, "Can't read default.xbe from the disc image: " + bytes.error());
                if (!build) build = &detect_build(*bytes);
                Identity result = identify_xbe(*bytes, {}, *build);
                if (!result.ok) return result;
                if (const auto missing = missing_disc_folder(*build, *disc); !missing.empty())
                    return answer(2, std::format("This is the right build, but the disc image has no {} folder.", missing));
                return result;
            }
            if (is_xiso(input))
                return answer(2, "This is the disc image, not a folder: extract it first (with extract-xiso or xdvdfs, for example), "
                                 "then choose the folder that holds default.xbe.");
            return answer(2, "This is a file, not a folder. Choose the folder you extracted your disc into, the one holding default.xbe.");
        }
        xbe_path = input;
        folder = input.parent_path();
        if (folder.empty()) folder = ".";
    }

    const auto read = read_xbe_file(xbe_path);
    if (!read) return answer(2, "Can't read this folder's default.xbe: " + read.error());
    const auto& bytes = *read;
    if (!build) build = &detect_build(bytes);

    return identify_xbe(bytes, missing_disc_folder(*build, folder), *build);
}

namespace {

// No supported default.xbe fills even the original console's 64 MiB RAM.
// Avoid asking an unrelated or damaged image for an oversized executable.
constexpr std::uintmax_t kMaxScannedXbe = 64ull * 1024 * 1024;

const SupportedBuild* match_extracted_disc(const fs::path& executable) {
    std::error_code ec;
    const auto size = fs::file_size(executable, ec);
    if (ec || !size || size > kMaxScannedXbe) return nullptr;
    std::ifstream file(executable, std::ios::binary);
    if (!file) return nullptr;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())) ||
        file.peek() != std::char_traits<char>::eof()) return nullptr;
    const SupportedBuild* build = find_game_hash(sha256_hex(bytes));
    return build && missing_disc_folder(*build, executable.parent_path()).empty() ? build : nullptr;
}

const SupportedBuild* match_disc_image(const fs::path& path) {
    const auto disc = Xiso::open(utf8_path(path));
    if (!disc) return nullptr;
    const auto* executable = disc->find("default.xbe");
    if (!executable || executable->directory || !executable->size || executable->size > kMaxScannedXbe) return nullptr;
    const auto bytes = disc->read(*executable);
    if (!bytes) return nullptr;
    const SupportedBuild* build = find_game_hash(sha256_hex(*bytes));
    return build && missing_disc_folder(*build, *disc).empty() ? build : nullptr;
}

}  // namespace

std::expected<std::vector<DiscMatch>, std::string> scan_disc_library(const fs::path& folder) {
    std::error_code ec;
    const fs::path root = fs::canonical(folder, ec);
    if (ec || !fs::is_directory(root, ec)) return std::unexpected("Can't open the disc library folder " + utf8_path(folder) + ".");
    std::vector<DiscMatch> matches;
    std::vector<fs::path> pending{root};
    std::set<fs::path> visited;
    while (!pending.empty()) {
        const fs::path dir = fs::canonical(pending.back(), ec);
        pending.pop_back();
        if (ec) continue;
        const fs::path relative = dir.lexically_relative(root);
        if (relative.empty() || *relative.begin() == ".." || !visited.insert(dir).second) continue;

        std::vector<fs::path> subdirs;
        const fs::directory_iterator end;
        fs::directory_iterator entry(dir, ec);
        if (ec && dir == root) return std::unexpected("Can't read the disc library folder " + utf8_path(root) + ": " + ec.message());
        bool extracted = false;
        for (; !ec && entry != end; entry.increment(ec)) {
            const fs::path& path = entry->path();
            std::error_code type_error;
            const auto type = entry->symlink_status(type_error);
            if (type_error) continue;
            if (fs::is_directory(type)) {
                subdirs.push_back(path);
            } else if (fs::is_regular_file(type)) {
                if (lower(utf8_path(path.filename())) == "default.xbe") {
                    if (!extracted) {
                        if (const auto* build = match_extracted_disc(path)) {
                            matches.push_back({build->key, dir});
                            extracted = true;
                        }
                    }
                } else {
                    const std::string ext = lower(utf8_path(path.extension()));
                    if (ext == ".iso" || ext == ".xiso")
                        if (const auto* build = match_disc_image(path)) matches.push_back({build->key, path});
                }
            }
        }
        if (!extracted) pending.insert(pending.end(), subdirs.begin(), subdirs.end());
    }
    std::ranges::sort(matches, [](const DiscMatch& a, const DiscMatch& b) {
        return a.game == b.game ? a.path < b.path : a.game < b.game;
    });
    return matches;
}

std::string library_json(std::span<const DiscMatch> discs, std::string_view message) {
    std::string out = "{\"discs\":[";
    bool comma = false;
    for (const auto& disc : discs) {
        if (comma) out += ',';
        comma = true;
        out += "{\"game\":" + json_string(disc.game) + ",\"path\":" + json_string(utf8_path(disc.path)) + '}';
    }
    return out + "],\"message\":" + json_string(message) + "}\n";
}

std::string to_json(const Identity& i) {
    return std::string("{\"ok\": ") + (i.ok ? "true" : "false") + ", \"title\": " + json_string(i.title) + ", \"id\": " + json_string(i.id) +
           ", \"version\": " + json_string(i.version) + ", \"message\": " + json_string(i.message) + "}\n";
}

}  // namespace qilin
