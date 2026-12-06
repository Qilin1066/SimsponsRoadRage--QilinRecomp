// The supported build's identity and the regions of its code: the part of
// game.hpp the runtime needs too (no tool headers, no std::format).
// Empty until the first analysis (docs/xbe-analysis.md).
#pragma once

#include <cstdint>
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
