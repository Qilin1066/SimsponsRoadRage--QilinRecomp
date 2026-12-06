// `qilin identify <folder> --json [--build <title>]`: what the player's game
// data is, for the downloads' launcher (tools/player-kit/launcher), as the
// contract every Qilin project's recompiler keeps (ADOPTING.md there). One
// JSON object on standard output:
//
//   {"ok": true|false, "title": "...", "id": "...", "version": "...", "message": "..."}
//
// and the exit code: 0 when it is the supported build, 3 when it can be read
// but isn't (another game, another release: the message names what it is
// and what's needed), 2 when it can't be read at all (missing, not an
// extracted disc, damaged, incomplete). The message is a plain sentence for
// the player, shown as it is.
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

#include "game_builds.hpp"

namespace qilin {

struct Identity {
    int code = 2;  // 0, 3 or 2, as above
    bool ok = false;
    std::string title, id, version, message;
};

// `input` is the extracted disc's folder (or its default.xbe); `want` a
// build's title or key (empty: detect the build).
Identity identify(const std::filesystem::path& input, std::string_view want = {}, bool allow_disc_image = false);

// The same for an XBE's bytes, with the first of the disc's folders that
// isn't there (identify() looks for them; empty: all are): the tests' entry
// point.
Identity identify_xbe(std::span<const uint8_t> xbe, std::string_view missing_folder, const SupportedBuild& build = kRoadRage);

std::string to_json(const Identity& identity);

struct DiscMatch {
    std::string_view game;  // a key from kGameBuilds
    std::filesystem::path path;
};

// Finds exact supported builds without extracting or modifying any disc.
std::expected<std::vector<DiscMatch>, std::string> scan_disc_library(const std::filesystem::path& folder);
std::string library_json(std::span<const DiscMatch> discs, std::string_view message = {});

// "27 October 2001", the UTC date of an XBE timestamp.
std::string xbe_date(uint32_t timestamp);

}  // namespace qilin
