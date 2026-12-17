// The supported build's identity and the regions of its code: the part of
// game.hpp the runtime needs too (no tool headers, no std::format).
// Empty until the first analysis (docs/xbe-analysis.md).
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "game_builds.hpp"
#include "regions.hpp"

namespace qilin::game {

inline constexpr std::string_view kTitle = kRoadRage.game;

inline constexpr uint32_t kD3dReleaseGuestResources = 0x159E10;
inline constexpr uint32_t kD3dDeviceStorageBytes = 0x2C60;
inline constexpr uint32_t kD3dHardwareApertureOffset = 0x23E8;
inline constexpr uint32_t kD3dPendingBlankReportsOffset = 0x2598;
inline constexpr uint32_t kD3dPendingBlankReportSlotBytes = 8;
inline constexpr uint32_t kD3dPrivateDataList = 0x178898;

// SHA-256 of the supported default.xbe (USA), lower-case hex. Empty: not
// recorded yet. `qilin info` prints a file's; once recorded, every command
// refuses another build unless given --any-build.
// (Not constexpr: code that asks whether it is recorded must not be a
// constant condition to the compiler.)
inline const std::string kSha256{kRoadRage.sha256};

// Road Rage's releases, each a build description. A pinned one has its
// SHA-256 recorded and every fact game.hpp holds is its own, checked when it
// is lifted. An unchecked one is known by its certificate (title ID and
// game region) and, once recorded, its timestamp: `qilin lift` finds what it
// can of it by shape (shape.hpp, anchors.inc: XDK symbols and byte patterns)
// and stops naming what it couldn't find, and what the runtime still holds
// only the pinned build's address for (game.hpp, kRuntimePinned).
// The PAL release's disc hasn't been read: its title ID is assumed to be the
// USA's and its timestamp is unknown (docs/xbe-analysis.md, "Other
// releases"). The other games game_builds.hpp lists keep their own pinned
// facts (their *_build.hpp) and have no descriptions here.
struct BuildDescription {
    std::string_view name;    // "USA"
    std::string_view title;   // "The Simpsons: Road Rage (USA)"
    uint32_t title_id = 0;    // the certificate's
    uint32_t regions = 0;     // the certificate's game regions: 1 North America, 2 Japan, 4 the rest of the world
    uint32_t timestamp = 0;   // the XBE header's; 0: not recorded
    std::string_view sha256;  // empty: not pinned
    bool pinned() const { return !sha256.empty(); }
};
inline constexpr BuildDescription kBuilds[] = {
    {"USA", kRoadRage.title, kRoadRage.title_id, 1, kRoadRage.timestamp, kRoadRage.sha256},
    {"PAL", "The Simpsons: Road Rage (PAL)", kRoadRage.title_id, 4, 0, {}},
};

enum class BuildMatch { Pinned, Unchecked, None };
struct SelectedBuild {
    const BuildDescription* build = nullptr;
    BuildMatch match = BuildMatch::None;
};

// Which description an executable is: by SHA-256 first (a pinned build),
// then by title ID, region and timestamp (the timestamp only where one is
// recorded). The pinned build's certificate with another hash (a modified
// executable) is that build unchecked. `builds` is kBuilds but in the tests
// (identify's, which describe their own executables).
inline SelectedBuild select_build(std::span<const BuildDescription> builds, std::string_view sha256, uint32_t title_id, uint32_t regions,
                                  uint32_t timestamp) {
    for (const BuildDescription& b : builds)
        if (b.pinned() && sha256 == b.sha256) return {&b, BuildMatch::Pinned};
    for (const BuildDescription& b : builds)
        if (title_id == b.title_id && (regions & b.regions) && (!b.timestamp || timestamp == b.timestamp))
            return {&b, BuildMatch::Unchecked};
    return {};
}
inline SelectedBuild select_build(std::string_view sha256, uint32_t title_id, uint32_t regions, uint32_t timestamp) {
    return select_build(kBuilds, sha256, title_id, regions, timestamp);
}

// .text by region (game code, XAPI, the C runtime, middleware...).
// Evidence for each boundary: docs/code-analysis.md.
inline const std::vector<TextRegion> kTextRegions = {
    {"game", 0x11000, 0x95AD0, true},           // the game: 16-byte entries, its classes' names in its messages (VehicleDB, DBLoader)
    {"xapi", 0x95AD0, 0x9C200, false},          // XAPI: CreateEventA first, unaligned, the entry point, import stubs at its end
    {"radical", 0x9C200, 0x128740, true},       // Radical's libraries: physics, Pure3D, Scrooby, radcore, radsound, libpng, zlib
    {"libs", 0x128740, 0x137E30, false},        // the C runtime (LIBC, LIBCPMT, LIBCI's undecorator) and OutputDebugStringA
    {"pddi", 0x137E30, 0x1471A0, true},         // Pure3D's Direct3D device layer (PDDI): every Direct3D call of the code but one
    {"libs-tail", 0x1471A0, 0x147280, false},   // three C runtime string functions linked after it
    {"eh-funclets", 0x147280, 0x14C760, true},  // exception-handling funclets and handler stubs
    {"static-init", 0x14C760, 0x158EF0, true},  // static initializers and the destructors they register with atexit
};
}  // namespace qilin::game
