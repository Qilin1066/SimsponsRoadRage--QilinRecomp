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
#include "game.hpp"
#include "game_file.hpp"
#include "json.hpp"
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

// The E3 2001 demo is older than title IDs: its certificate has none, and the
// one build of that kind known here is named by its product.
std::string product_id(uint32_t title_id);
std::string product_id(const SupportedBuild& build) { return build.title_id ? product_id(build.title_id) : std::string(build.product); }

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

// (Valid JSON whatever the bytes: a file name on Linux needn't be UTF-8.)
std::string json_string(std::string_view s) {
    std::string out;
    append_json_string(out, s);
    return out;
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// "no movies folder", "no fe2.rcf": what an incomplete copy lacks.
std::string lacking(std::string_view missing) {
    return "no " + std::string(missing) + (missing.contains('.') ? "" : " folder");
}

// Whether `dir` has a file named `name` with something in it, whatever its case.
bool has_file_named(const fs::path& dir, std::string_view name) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entry_error;
        if (lower(utf8_path(it->path().filename())) == name && it->is_regular_file(entry_error) && it->file_size(entry_error) != 0 &&
            !entry_error)
            return true;
    }
    return false;
}

// Whether `dir` has a folder named `name`, whatever its case (an extraction
// may change the disc's capitals, and Linux and macOS tell them apart).
// Every entry of that name is looked at: where case counts, a file `Movies`
// beside the folder `movies` was found first and the folder reported missing.
bool has_folder_named(const fs::path& dir, std::string_view name) {
    const std::string want = lower(std::string(name));
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type_error;
        if (lower(utf8_path(it->path().filename())) == want && it->is_directory(type_error)) return true;
    }
    return false;
}

// "This is" or "This <kind> is": what the player chose, where it's known.
std::string this_is(std::string_view kind) { return kind.empty() ? std::string("This is") : std::format("This {} is", kind); }

// A disc image's default.xbe, read out of the image (nothing is extracted),
// identified against `build` (null: the build it is, else Road Rage):
// nothing when the image has no readable one.
std::optional<Identity> identify_image(const fs::path& image, const SupportedBuild* build, std::span<const game::BuildDescription> releases) {
    const auto bytes = load_game_executable(utf8_path(image));
    if (!bytes) return std::nullopt;
    Identity i = identify_xbe(*bytes, {}, build ? *build : detect_build(*bytes), "Xbox disc image", releases, !build);
    if (i.code == 2) return std::nullopt;
    return i;
}

// Why a folder with no default.xbe can't be used, as helpfully as it can
// say: a disc image in it (not yet extracted; another game's or release's
// named), or the extracted disc one folder further down. With several
// images (or folders), the one that is this game is told of, whichever
// order the folder lists them in: the right disc first, then another
// release of it, then any readable one, else the first by name.
Identity no_xbe(const fs::path& folder, const SupportedBuild* build, std::span<const game::BuildDescription> releases,
               bool allow_disc_image) {
    std::error_code ec;
    std::vector<std::pair<std::string, fs::path>> images;
    std::vector<std::string> inner;
    std::vector<std::pair<std::string, std::string>> packed;  // a file in another format, and what it is
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8_path(it->path().filename());
        std::error_code entry_ec;
        if (it->is_directory(entry_ec)) {
            const auto xbe = find_extracted_xbe(it->path());
            if (xbe && !xbe->empty()) inner.push_back(name);
        } else if (it->is_regular_file(entry_ec)) {
            const std::string ext = lower(utf8_path(it->path().extension()));
            if ((ext == ".iso" || ext == ".xiso" || ext == ".001") && Xiso::has_volume_descriptor(it->path())) {
                images.emplace_back(name, it->path());
            } else if (constexpr std::array<std::string_view, 10> kPacked{".iso", ".xiso", ".zip", ".7z", ".rar", ".gz", ".cso", ".ciso", ".cci", ".chd"};
                       std::ranges::contains(kPacked, ext) && Xiso::first_part(it->path()) == it->path()) {
                if (std::string what = Xiso::other_format(it->path()); !what.empty()) packed.emplace_back(name, std::move(what));
            }
        }
    }
    std::ranges::sort(inner);
    std::ranges::sort(images, {}, [](const auto& image) -> const std::string& { return image.first; });
    if (inner.size() == 1)
        return answer(2, std::format("There's no default.xbe in this folder, but the folder {} inside it has one: choose that folder.", inner[0]));
    if (!inner.empty()) {
        std::string names;
        for (size_t k = 0; k < inner.size(); ++k) names += (k ? (k + 1 == inner.size() ? " and " : ", ") : "") + inner[k];
        return answer(2, std::format("There's no default.xbe in this folder, but the folders {} inside it each have one: choose the one "
                                     "that holds this game.",
                                     names));
    }
    if (!images.empty()) {
        // Each image's default.xbe, ranked: 0 the right disc, 1 this game
        // (another release), 2 another game, 3 unreadable.
        size_t best = 0;
        int best_rank = 4;
        std::optional<Identity> best_found;
        const std::string this_game = build ? product_id(*build) : std::string();
        for (size_t k = 0; k < images.size() && best_rank > 0; ++k) {
            auto found = identify_image(images[k].second, build, releases);
            const int rank = !found ? 3 : found->code == 0 ? 0 : !this_game.empty() && found->id == this_game ? 1 : 2;
            if (rank < best_rank) {
                best = k;
                best_rank = rank;
                best_found = std::move(found);
            }
        }
        const std::string others =
            images.size() > 1 ? std::format(" (and {} other disc image{})", images.size() - 1, images.size() > 2 ? "s" : "") : "";
        const std::string holds = std::format("This folder holds the disc image {}{}, not the extracted disc.", images[best].first, others);
        if (best_found) {
            if (best_found->code == 3) {
                best_found->message = holds + " " + best_found->message;
                return *best_found;
            }
            // Where the image itself can be chosen (the Windows launcher
            // reads it), that's what to do: no other tool needed.
            const bool choose_image = allow_disc_image && best_found->code == 0;
            best_found->code = 2;
            best_found->ok = false;
            best_found->message = choose_image ? std::format("{} It is {}, the right disc: choose the disc image {} itself.", holds,
                                                             best_found->title, images[best].first)
                                               : std::format("{} It is {}. {}", holds, best_found->title, kExtract);
            return *best_found;
        }
        return answer(2, std::format("{} {}", holds, kExtract));
    }
    // A folder of the extracted disc (its art, say): the one above is the disc's.
    if (const fs::path whole = normal_path(fs::absolute(folder, ec)); !ec) {
        const fs::path above = (whole.has_filename() ? whole : whole.parent_path()).parent_path();
        const auto xbe = above.empty() || above == whole ? std::expected<fs::path, std::string>{} : find_extracted_xbe(above);
        if (xbe && !xbe->empty())
            return answer(2, std::format("There's no default.xbe in this folder, but the folder it is in has one: choose that folder, {}.",
                                         utf8_path(above)));
    }
    if (!packed.empty()) {
        const auto& [name, what] = std::ranges::min(packed);
        return answer(2, std::format("There's no default.xbe in this folder. The file {} in it is {}.", name, what));
    }
    return answer(2, "There's no default.xbe in this folder. " + std::string(kExtract));
}

// The supported builds, or one game's (`title_id` not 0): "A, B and C".
std::string buildable(uint32_t title_id) {
    std::vector<std::string_view> titles;
    for (const SupportedBuild* b : kGameBuilds)
        if (!title_id || b->title_id == title_id) titles.push_back(b->title);
    std::string out;
    for (size_t k = 0; k < titles.size(); ++k) out += std::string(k ? (k + 1 == titles.size() ? " and " : ", ") : "") + std::string(titles[k]);
    return out;
}

// "the PAL and USA, Japan releases": those of one game that can be built, by what follows its name in their titles.
std::string supported_releases(const SupportedBuild& build) {
    std::vector<std::string> names;
    for (const SupportedBuild* b : kGameBuilds) {
        if (b->title_id != build.title_id || b->game != build.game) continue;
        std::string_view name = b->title;
        if (const size_t at = name.rfind('('); at != std::string_view::npos && name.ends_with(')')) name = name.substr(at + 1, name.size() - at - 2);
        names.emplace_back(name);
    }
    std::string out;
    for (size_t k = 0; k < names.size(); ++k) out += (k ? (k + 1 == names.size() ? " and " : ", ") : "") + names[k];
    return "the " + out + (names.size() > 1 ? " releases" : " release");
}

std::string describe(const SupportedBuild& b) { return std::format("{}, {} (built {})", b.title, b.product, xbe_date(b.timestamp)); }

// "the USA release": what the pinned description is, for the messages
// about the others.
std::string pinned_release(std::span<const game::BuildDescription> releases) {
    for (const game::BuildDescription& b : releases)
        if (b.pinned()) return std::format("the {} release", b.name);
    return "no release";
}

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

Identity identify_xbe(std::span<const uint8_t> bytes, std::string_view missing, const SupportedBuild& build, std::string_view kind,
                      std::span<const game::BuildDescription> releases, bool any_game) {
    const std::string wanted = any_game ? std::format(" This download supports {} of {} ({}).", supported_releases(build), build.game, build.product)
                                        : " This download is for " + describe(build) + ".";
    auto xbe = Xbe::parse(bytes);
    if (!xbe) {
        if (is_alpha_xbe(bytes))  // (another of those discs, or this one damaged: the reader says which part it can't follow)
            return answer(2, std::format("{} a program of an early Xbox development kit that this port can't read ({}): it is damaged, or a "
                                         "build this port doesn't know.{}",
                                         this_is(kind), xbe.error(), wanted));
        // (An image read whole: the disc wasn't extracted, so saying so would mislead.)
        if (kind == "Xbox disc image")
            return answer(2, "This Xbox disc image's default.xbe isn't a readable Xbox program: the image is damaged or incomplete. Make a "
                             "new copy of your disc.");
        return answer(2, "Its default.xbe isn't a readable Xbox program: the disc may not have been extracted completely. " + std::string(kExtract));
    }
    const XbeCertificate& cert = xbe->cert;
    Identity i = answer(0, "");
    // (A program with no title ID is the build of its date, or no game known here.)
    const bool this_title = cert.title_id == build.title_id && (cert.title_id || xbe->timestamp == build.timestamp);
    i.id = cert.title_id ? product_id(cert.title_id) : this_title ? product_id(build) : std::string("no title ID");
    i.version = std::to_string(cert.version);
    const std::string region = region_text(cert.region);
    const std::string name = cert.title_name.empty() ? "an Xbox game" : cert.title_name;
    i.title = cert.title_name.empty() ? std::string() : region.empty() ? cert.title_name : cert.title_name + " (" + region + ")";
    if (!this_title) {
        i.code = 3;
        i.ok = false;
        if (any_game) {
            i.message = std::format("{} {} ({}, version {}), not a game that can be built here. Those are {}.", this_is(kind), name,
                                    region.empty() ? i.id : region + ", " + i.id, i.version, buildable(0));
            return i;
        }
        // Another build of the same game, which its name alone wouldn't tell apart (Road Rage and its E3 2001 demo).
        for (const SupportedBuild* other : kGameBuilds) {
            if (other->game != build.game || other->title_id != cert.title_id || (!cert.title_id && other->timestamp != xbe->timestamp)) continue;
            const bool same_time = other->timestamp == xbe->timestamp;
            i.message = std::format("{} {}{}, not {}.{}", this_is(kind), same_time ? other->title : other->game,
                                    same_time || region.empty() ? std::string() : " (" + region + ")", build.title, wanted);
            return i;
        }
        i.message = std::format("{} {} ({}, version {}), not {}.{}", this_is(kind), name, region.empty() ? i.id : region + ", " + i.id, i.version,
                                build.game, wanted);
        return i;
    }
    if (build.key == kRoadRage.key) {
        // Road Rage's release (build.hpp): the pinned one by its SHA-256,
        // another by its certificate, unchecked. (The other games: their
        // pinned build alone, below.)
        const std::string hash = sha256_hex(bytes);
        const game::SelectedBuild selected = game::select_build(releases, hash, cert.title_id, cert.region, xbe->timestamp);
        const std::string facts = std::format("SHA-256 {}, timestamp {} (built {}), title ID {:08X}, regions {}{}", hash, xbe->timestamp,
                                              xbe_date(xbe->timestamp), cert.title_id, cert.region, region.empty() ? "" : " (" + region + ")");
        if (selected.match == game::BuildMatch::None) {
            i.code = 3;
            i.ok = false;
            i.message = std::format("{} {} ({}{}), but a release this port doesn't know: its default.xbe was built {}, version {} ({}). Please "
                                    "report it with its SHA-256.{}",
                                    this_is(kind), build.game, region.empty() ? std::string() : region + ", ", i.id, xbe_date(xbe->timestamp),
                                    i.version, facts, wanted);
            return i;
        }
        const game::BuildDescription& release = *selected.build;
        i.build = std::string(release.name);
        if (selected.match == game::BuildMatch::Unchecked && release.pinned()) {
            // The pinned build's certificate (and timestamp, where recorded), not its bytes.
            i.code = 3;
            i.ok = false;
            i.message = std::format("{} {} by its certificate, but its default.xbe isn't the one this port was checked against: its SHA-256 "
                                    "is {}, not {}. It has been changed (patched) or damaged: extract it from your disc again.{}",
                                    this_is(kind), release.title, hash, release.sha256, wanted);
            return i;
        }
        i.title = std::string(release.title);
        if (selected.match == game::BuildMatch::Unchecked) {
            // Another release, known by its certificate: built only once
            // nothing the runtime needs is held for the pinned build alone.
            const bool buildable = game::kRuntimePinned.empty();
            i.code = buildable ? 0 : 3;
            i.ok = buildable;
            const std::string what = std::format("{} {}, {} version {}: a release this port knows by its certificate ({}); it officially "
                                                 "supports {}.",
                                                 this_is(kind), release.title, i.id, i.version, facts, pinned_release(releases));
            if (!buildable) {
                i.message = what + " It can't be built yet: the game still needs some things this port knows only at the USA release's "
                                   "addresses (`qilin lift` lists them, and anything it can't find in it). Please report it with its SHA-256." +
                            wanted;
                return i;
            }
            if (!missing.empty()) {
                i.code = 2;
                i.ok = false;
                i.message = std::format("{} The folder has {} beside it: extract the whole disc, not just default.xbe, and choose the "
                                        "folder that holds both.",
                                        what, lacking(missing));
                return i;
            }
            i.message = what + " It isn't officially supported: anything this port can't find in it stops the build with a message. Please report "
                               "how it goes, with its SHA-256.";
            return i;
        }
        i.checked = true;
    } else {
        if (xbe->timestamp != build.timestamp) {
            i.code = 3;
            i.ok = false;
            i.message = std::format("{} {} ({}{}), but another release of it: its default.xbe was built {}, version {}.{}", this_is(kind), build.game,
                                    region.empty() ? std::string() : region + ", ", i.id, xbe_date(xbe->timestamp), i.version, wanted);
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
    }
    i.title = std::string(build.title);
    i.game = std::string(build.key);
    if (!missing.empty()) {
        i.code = 2;
        i.ok = false;
        i.message = missing.contains('.')
                        ? std::format("This default.xbe is the right one, {}, but the folder has no {} beside it: extract the whole disc, "
                                      "not just default.xbe, and choose the folder that holds both.",
                                      build.title, missing)
                        : std::format("This default.xbe is the right one, {}, but the folder has no {} folder beside it: extract the whole "
                                      "disc, not just default.xbe, and choose the folder that holds both.",
                                      build.title, missing);
        return i;
    }
    i.message = std::format("This is {}, {} (built {}): {}.", build.title, i.id, xbe_date(xbe->timestamp),
                            build.playable ? "the right disc" : "recognised for analysis");
    return i;
}

const SupportedBuild& detect_build(const std::vector<uint8_t>& bytes) {
    if (const SupportedBuild* build = find_game_hash(sha256_hex(bytes))) return *build;
    if (const auto xbe = Xbe::parse(bytes)) {
        // Releases of one game share its title ID: the one built at that time, else the game's first.
        for (const SupportedBuild* candidate : kGameBuilds)
            if (candidate->title_id == xbe->cert.title_id && candidate->timestamp == xbe->timestamp) return *candidate;
        for (const SupportedBuild* candidate : kGameBuilds)
            if (candidate->title_id && candidate->title_id == xbe->cert.title_id) return *candidate;
    }
    return kRoadRage;
}

// The first of the disc's folders, then of its files, that isn't there.
template <class HasFolder, class HasFile>
std::string_view missing_part(const SupportedBuild& build, HasFolder has_folder, HasFile has_file) {
    for (const std::string_view needed : build.disc_folders)
        if (!needed.empty() && !has_folder(needed)) return needed;
    for (const std::string_view needed : build.disc_files)
        if (!needed.empty() && !has_file(needed)) return needed;
    return {};
}

std::string_view missing_disc_part(const SupportedBuild& build, const fs::path& folder) {
    return missing_part(build, [&](std::string_view needed) { return has_folder_named(folder, needed); },
                        [&](std::string_view needed) { return has_file_named(folder, needed); });
}

std::string_view missing_disc_part(const SupportedBuild& build, const Xiso& disc) {
    return missing_part(
        build,
        [&](std::string_view needed) {
            const auto* entry = disc.find(needed);
            return entry && entry->directory;
        },
        [&](std::string_view needed) {
            const auto* entry = disc.find(needed);
            return entry && !entry->directory && entry->size;
        });
}

Identity identify(const fs::path& chosen, std::string_view want, bool allow_disc_image, std::span<const game::BuildDescription> releases) {
    const SupportedBuild* build = want.empty() ? nullptr : find_game_build(want);
    const bool any_game = !build;
    if (!want.empty() && !build) return answer(2, "This recompiler knows no build called " + std::string(want) + ".");
    const fs::path input = Xiso::first_part(chosen);  // (any part of a split image names it)
    std::error_code ec;
    const fs::file_status status = fs::status(input, ec);
    if (ec || !fs::exists(status)) return answer(2, "Can't find " + utf8_path(input) + ": the folder may have been moved, renamed or removed.");

    fs::path folder, xbe_path;
    if (fs::is_directory(status)) {
        folder = input;
        const auto executable = find_extracted_xbe(folder);
        if (!executable) return answer(2, executable.error());
        if (executable->empty()) return no_xbe(folder, build, releases, allow_disc_image);
        xbe_path = *executable;
    } else {
        // A file: default.xbe itself (its folder is the disc's), else the
        // disc image, or something that isn't an Xbox disc at all.
        if (!is_program_name(utf8_path(input.filename()))) {
            if (allow_disc_image) {
                const auto disc = Xiso::open(utf8_path(input));
                if (!disc) return answer(2, "Can't open this Xbox disc image: " + disc.error());
                const auto* executable = find_disc_program(*disc);
                if (!executable || executable->directory) return answer(2, "This Xbox disc image has no default.xbe at its root.");
                if (executable->size > kMaxExecutableBytes) return answer(2, "This disc's default.xbe exceeds 64 MB.");
                const auto bytes = disc->read(*executable);
                if (!bytes) return answer(2, "Can't read default.xbe from the disc image: " + bytes.error());
                if (!build) build = &detect_build(*bytes);
                Identity result = identify_xbe(*bytes, {}, *build, "Xbox disc image", releases, any_game);
                if (!result.ok) return result;
                if (const auto missing = missing_disc_part(*build, *disc); !missing.empty()) {
                    Identity incomplete = answer(
                        2, missing.contains('.')
                               ? std::format("This disc image's default.xbe is the right one, {}, but the image has no {}: it isn't the whole disc.",
                                             result.title, missing)
                               : std::format("This disc image's default.xbe is the right one, {}, but the image has no {} folder: it isn't the "
                                             "whole disc.",
                                             result.title, missing));
                    incomplete.game = result.game;
                    return incomplete;
                }
                return result;
            }
            if (Xiso::has_volume_descriptor(input)) {
                const std::string extract = "extract it first (with extract-xiso or xdvdfs, for example), then choose the folder that holds default.xbe.";
                if (auto found = identify_image(input, build, releases)) {
                    if (found->code == 3) return *found;
                    found->code = 2;
                    found->ok = false;
                    found->message = std::format("This is the disc image of {}, not a folder: {}", found->title, extract);
                    return *found;
                }
                return answer(2, "This is the disc image, not a folder: " + extract);
            }
            if (const std::string what = Xiso::other_format(input); !what.empty())
                return answer(2, std::format("This file is {}.", what));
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

    return identify_xbe(bytes, missing_disc_part(*build, folder), *build, "extracted disc", releases, any_game);
}

namespace {

// No supported default.xbe fills even the original console's 64 MiB RAM.
// Avoid asking an unrelated or damaged image for an oversized executable.
constexpr std::uintmax_t kMaxScannedXbe = 64ull * 1024 * 1024;

// Windows opens nothing past 260 characters by a path's usual name. The scan names every folder so that any length
// works (path.hpp's long_folder), and gives what it found by the usual name where that is short enough.
fs::path usual_name(const fs::path& path) {
#if defined(_WIN32)
    constexpr std::wstring_view kAnyLength = L"\\\\?\\", kNetwork = L"\\\\?\\UNC\\";
    const std::wstring& text = path.native();
    if (text.size() < 240 + kAnyLength.size()) {
        if (text.starts_with(kNetwork)) return fs::path(L"\\\\" + text.substr(kNetwork.size()));
        if (text.starts_with(kAnyLength) && text.size() > 6 && text[5] == L':') return fs::path(text.substr(kAnyLength.size()));
    }
#endif
    return path;
}

using KnownBuild = const SupportedBuild* (*)(std::string_view sha256);

const SupportedBuild* match_extracted_disc(const fs::path& executable, KnownBuild known) {
    const auto bytes = read_xbe_file(executable);
    if (!bytes) return nullptr;
    const SupportedBuild* build = known(sha256_hex(*bytes));
    return build && missing_disc_part(*build, executable.parent_path()).empty() ? build : nullptr;
}

const SupportedBuild* match_disc_image(const fs::path& path, KnownBuild known) {
    const auto disc = Xiso::open(utf8_path(path));
    if (!disc) return nullptr;
    const auto* executable = find_disc_program(*disc);
    if (!executable || executable->directory || !executable->size || executable->size > kMaxScannedXbe) return nullptr;
    const auto bytes = disc->read(*executable);
    if (!bytes) return nullptr;
    const SupportedBuild* build = known(sha256_hex(*bytes));
    return build && missing_disc_part(*build, *disc).empty() ? build : nullptr;
}

}  // namespace

std::expected<std::vector<DiscMatch>, std::string> scan_disc_library(const fs::path& folder, KnownBuild known) {
    std::error_code ec;
    const fs::path root = fs::canonical(long_folder(folder), ec);  // (canonical gives the usual name)
    if (ec || !fs::is_directory(long_folder(root), ec)) return std::unexpected("Can't open the disc library folder " + utf8_path(folder) + ".");
    std::vector<DiscMatch> matches;
    std::vector<fs::path> pending{long_folder(root)};
    std::set<fs::path> visited;
    while (!pending.empty()) {
        const fs::path dir = fs::canonical(pending.back(), ec);
        pending.pop_back();
        if (ec) continue;
        const fs::path relative = dir.lexically_relative(root);
        if (relative.empty() || *relative.begin() == ".." || !visited.insert(dir).second) continue;

        std::vector<fs::path> subdirs;
        const fs::directory_iterator end;
        const fs::path open = long_folder(dir);
        fs::directory_iterator entry(open, ec);
        if (ec && dir == root) return std::unexpected("Can't read the disc library folder " + utf8_path(root) + ": " + ec.message());
        bool has_executable = false;
        for (; !ec && entry != end; entry.increment(ec)) {
            const fs::path& path = entry->path();
            std::error_code type_error;
            const auto type = entry->symlink_status(type_error);
            if (type_error) continue;
            if (fs::is_directory(type)) {
                subdirs.push_back(path);
            } else if (fs::is_regular_file(type)) {
                if (is_program_name(utf8_path(path.filename()))) {
                    has_executable = true;
                } else {
                    const std::string ext = lower(utf8_path(path.extension()));
                    if ((ext == ".iso" || ext == ".xiso" || ext == ".001") && Xiso::has_volume_descriptor(path))
                        if (const auto* build = match_disc_image(path, known)) matches.push_back({build->key, usual_name(path)});
                }
            }
        }
        if (has_executable && !ec) {
            const auto executable = find_extracted_xbe(open);
            if (executable && !executable->empty()) {
                if (const auto* build = match_extracted_disc(*executable, known)) {
                    matches.push_back({build->key, usual_name(open)});
                    continue;
                }
            }
        }
        pending.insert(pending.end(), subdirs.begin(), subdirs.end());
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
    return std::string("{\"ok\": ") + (i.ok ? "true" : "false") + ", \"game\": " + json_string(i.game) + ", \"title\": " + json_string(i.title) + ", \"id\": " + json_string(i.id) +
           ", \"version\": " + json_string(i.version) + ", \"build\": " + json_string(i.build) + ", \"checked\": " + (i.checked ? "true" : "false") +
           ", \"message\": " + json_string(i.message) + "}\n";
}

}  // namespace qilin
