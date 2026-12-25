// `qilin identify <folder> --json [--build <title>]`: what the player's game
// data is, for the downloads' launcher (tools/player-kit/launcher), as the
// contract every Qilin project's recompiler keeps (ADOPTING.md there). One
// JSON object on standard output:
//
//   {"ok": true|false, "game": "...", "title": "...", "id": "...", "version": "...", "build": "...", "checked": true|false,
//    "message": "..."}
//
// and the exit code: 0 when it is the supported build, 3 when it can be read
// but isn't (another game, another release: the message names what it is
// and what's needed), 2 when it can't be read at all (missing, not an
// extracted disc, damaged, incomplete). The message is a plain sentence for
// the player, shown as it is. `game` is the key of the supported build its
// default.xbe is (game_builds.hpp), an incomplete copy's too (2); empty for
// any other. Without --build the disc may be any of those games', which the
// Android app relies on: the message about another names them all. `build` is the release build.hpp's kBuilds
// names it as ("USA", "PAL"; empty: none, or another game), and `checked`
// whether it is Road Rage's pinned build (by default.xbe's SHA-256).
//
// Road Rage's release is chosen by game::select_build (build.hpp): the
// pinned USA build by its SHA-256; another release by its certificate
// (title ID and game region) as unchecked, named with its SHA-256,
// timestamp, title ID and regions, and exit 3 while it can't be built
// (game.hpp's kRuntimePinned isn't empty: `qilin lift` stops on it), else
// exit 0 with "checked": false. The USA certificate and timestamp with
// another SHA-256 is a changed or damaged default.xbe, refused (3). The
// other games game_builds.hpp lists are known by their pinned SHA-256 alone.
//
// Here the data is an extracted Xbox disc: a folder holding default.xbe and
// the game's own folders. The XBE's certificate names the game (its title
// ID) and its header's timestamp the build. Each game has its own folder checks;
// analysis profiles also match the exact executable by SHA-256.
// `--allow-disc-image` also permits an Xbox ISO/XISO when the caller can
// run it directly. Identification writes nothing to the disc or folder.
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "build.hpp"
#include "game_builds.hpp"

namespace qilin {

struct Identity {
    int code = 2;  // 0, 3 or 2, as above
    bool ok = false;
    std::string title, id, version, message;
    std::string game;      // the supported build's key ("hit-and-run"), its disc complete or not; empty: none
    std::string build;     // kBuilds' name of Road Rage's release it is ("USA"); empty: none
    bool checked = false;  // Road Rage's pinned build, by its SHA-256
};

// `input` is the extracted disc's folder (or its default.xbe), or with
// `allow_disc_image` a disc image too (without it, an image is named from
// its default.xbe and told to be extracted); `want` a build's title or key
// (empty: detect the build). `releases` is build.hpp's kBuilds but in the
// tests.
Identity identify(const std::filesystem::path& input, std::string_view want = {}, bool allow_disc_image = false,
                  std::span<const game::BuildDescription> releases = game::kBuilds);

// The same for an XBE's bytes, with the first of the disc's folders and files
// that isn't there (identify() looks for them; empty: all are; a file's name
// has a dot): the tests' entry
// point. `kind` is what the player chose, for the messages about another
// game or release ("extracted disc", "Xbox disc image"; empty: unsaid).
// `any_game`: no one game was asked for, so those messages name every game
// (or every release of this one) that can be built, not `build` alone.
Identity identify_xbe(std::span<const uint8_t> xbe, std::string_view missing, const SupportedBuild& build = kRoadRage,
                      std::string_view kind = {}, std::span<const game::BuildDescription> releases = game::kBuilds, bool any_game = false);

// The registered build an XBE is by its SHA-256; else the game its title ID
// names, in the release built at its timestamp or that game's first; else
// Road Rage.
const SupportedBuild& detect_build(const std::vector<uint8_t>& bytes);

std::string to_json(const Identity& identity);

struct DiscMatch {
    std::string_view game;  // a key from kGameBuilds
    std::filesystem::path path;
};

// Finds exact supported builds without extracting or modifying any disc. `known`: the build with a
// default.xbe's SHA-256, or none (the tests have a disc of their own).
std::expected<std::vector<DiscMatch>, std::string> scan_disc_library(const std::filesystem::path& folder,
                                                                     const SupportedBuild* (*known)(std::string_view sha256) = find_game_hash);
std::string library_json(std::span<const DiscMatch> discs, std::string_view message = {});

// "27 October 2001", the UTC date of an XBE timestamp.
std::string xbe_date(uint32_t timestamp);

}  // namespace qilin
