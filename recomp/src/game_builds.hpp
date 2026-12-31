#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace qilin {

// Each entry describes one original Xbox executable. A build can be
// recognised for analysis before its game-specific runtime is ready.
struct SupportedBuild {
    std::string_view title;    // the player kit's `build` value
    std::string_view game;
    std::string_view product;
    uint32_t title_id;
    uint32_t timestamp;
    std::string_view key;
    std::string_view sha256;
    bool playable;
    std::array<std::string_view, 3> disc_folders;
    std::string_view alternate_sha256{};  // an explicitly verified variant of the same build
    // Files at the disc's root beside default.xbe, where the project has
    // recorded them (docs/xbe-analysis.md): a copy missing one is incomplete.
    std::array<std::string_view, 8> disc_files{};

    constexpr bool matches_hash(std::string_view hash) const {
        return !hash.empty() && (hash == sha256 || (!alternate_sha256.empty() && hash == alternate_sha256));
    }
};

inline constexpr SupportedBuild kRoadRage{
    "The Simpsons: Road Rage (USA)", "The Simpsons: Road Rage", "EA-019", 0x45410013u, 1004156422u,
    "roadrage", "ffd49eb830977e2dad636792626e31da44718b68385ee3cf22d0c73e9b459410", true, {"art", "movies", "sound"}, {},
    {"always.rcf", "fe1.rcf", "fe2.rcf", "fe3.rcf", "ingame.rcf", "loading.rcf", "nis.rcf", "stechng.rcf"},
};

// The demo shown at E3 2001, half a year before the release: an alpha
// development kit's executable (xbe.cpp, parse_alpha), called simpsons.xbe,
// with loose files where the release has archives. Its certificate has no
// title ID, so only the timestamp and the hash tell it.
inline constexpr SupportedBuild kRoadRageE3{
    "The Simpsons: Road Rage (E3 2001 demo)", "The Simpsons: Road Rage", "E3 2001", 0x00000000u, 989661404u,
    "roadrage-e3", "875fdd3a918263bec480ed9cf8d6a677377b2acfce9b927077f0834767f9ac6b", false, {"art", "config", "sound"}, {},
    {"ctrlxbox.ini", "traffic.cfg", "trip.cfg"},
};

inline constexpr SupportedBuild kCrashTagTeamRacing{
    "Crash Tag Team Racing (USA)", "Crash Tag Team Racing", "VU-065", 0x56550041u, 1124407854u,
    "crash-tag-team-racing", "5d3959120fbe079e12e0fdcb9afbaddcc9284af2a9102dd474bf6d6fa46c8578", false, {"art", "common", "sound"},
};
inline constexpr SupportedBuild kDarkSummit{
    "Dark Summit (USA)", "Dark Summit", "TQ-004", 0x54510004u, 1004062595u,
    "dark-summit", "3950b85036ca13338ff3aabcf62f337b866b9995feba0f201a2a7853640a91f3", false, {"movies"},
};
inline constexpr SupportedBuild kScarface{
    "Scarface: The World Is Yours (USA, Europe)", "Scarface: The World Is Yours", "VU-063", 0x5655003Fu, 1154658598u,
    "scarface", "dbcf8a3df01f94b879a4a3e642a9f6c3ab5027cc31bdb0229f10e0c6d140b0d6", false, {"img"},
};
inline constexpr SupportedBuild kHitAndRun{
    "The Simpsons: Hit & Run (PAL)", "The Simpsons: Hit & Run", "VU-021", 0x56550015u, 1062548680u,
    "hit-and-run", "b9b4da3aae7cb642906e334eb49ac6a13e54927c17c6f427431feb10b1a219f4", false, {"art", "scripts", "sound"},
    // The original research copy has the media-check branch at file offset 0x116976
    // changed from 0x7D to 0xEB. Keep existing installs working, but prefer retail.
    "7fdc528054d78dc47bf67b435563cf3f9b91f841074a872b6ee9bb3c7d7117e9",
};
// The same game under the same title ID, another executable. The copy at hand
// has the media-check branch at file offset 0x115A26 changed from 0x7D to
// 0xEB; the first hash is that copy with the byte put back, which makes its
// .text match the SHA-1 the XBE records for it (docs/multi-game.md).
inline constexpr SupportedBuild kHitAndRunUsa{
    "The Simpsons: Hit & Run (USA, Japan)", "The Simpsons: Hit & Run", "VU-021", 0x56550015u, 1059018292u,
    "hit-and-run-usa", "8524f4c650cb29f75286ae997fc83c06113ce6564ed5f58ed98f56ae5674e130", false, {"art", "scripts", "sound"},
    "8f24bd1694298f45ae0929e32a007f6ac3eb65043f575af5cc72753ef0337ab2",
};

// Whether a build is a release of Hit & Run: they share the host's code, the
// settings and the data folder.
inline constexpr bool is_hit_and_run(const SupportedBuild& build) { return build.title_id == kHitAndRun.title_id; }

inline constexpr std::array kGameBuilds{
    &kRoadRage,
    &kRoadRageE3,
    // The title and region labels describe the copies used to establish the profiles.
    &kCrashTagTeamRacing,
    &kDarkSummit,
    &kScarface,
    &kHitAndRun,
    &kHitAndRunUsa,
};

inline const SupportedBuild* find_game_build(std::string_view key) {
    for (const auto* build : kGameBuilds)
        if (key == build->key || key == build->title) return build;
    return nullptr;
}

inline const SupportedBuild* find_game_hash(std::string_view sha256) {
    for (const auto* build : kGameBuilds)
        if (build->matches_hash(sha256)) return build;
    return nullptr;
}

}  // namespace qilin
