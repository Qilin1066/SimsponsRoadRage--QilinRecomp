// Road Rage's saved games, and those of a real Xbox among them.
//
// A save (A.SAV, 512 bytes) is a signature of 20 bytes, then the game's own
// data: 0x9C bytes of scores and settings (0x15220 fills it, 0x15170 takes it
// back) or 0x6C of Mission Mode's progress (0x150E0, 0x15060), and zeros. The
// signature is XAPI's over those 492 bytes and 20 more of zeros, by the
// kernel's XboxSignatureKey: a secret of the console's, zeros in this runtime
// (kernel_crypto.cpp). So a save copied from an Xbox was "damaged" here,
// whole as it was. What the game keeps in a save has a narrow form, though:
// one that has it in every field, zeros to the end and a signature of some
// kind was written by the game, and is taken. Anything else is damaged.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

#include "crypto.hpp"

namespace qilin::host::console_save {

inline constexpr size_t kSignature = 20, kData = 0x200;  // what is signed
using Signature = std::array<uint8_t, kSignature>;

inline uint32_t word(std::span<const uint8_t> d, size_t at) {
    uint32_t v;
    std::memcpy(&v, d.data() + at, 4);
    return v;
}
inline bool zeros(std::span<const uint8_t> d) {
    return std::ranges::all_of(d, [](uint8_t b) { return b == 0; });
}
// Up to three initials and the zero after them.
inline bool initials(std::span<const uint8_t> d) {
    size_t n = 0;
    while (n < 4 && d[n]) ++n;
    return n < 4 && std::ranges::all_of(d.first(n), [](uint8_t c) { return c >= 0x20 && c < 0x7F; });
}

// Scores and settings: ten initials, ten scores from the highest down, the
// language's number, and nothing past the two controllers' choices.
inline bool scores(std::span<const uint8_t> d) {
    if (d.size() < 0x9C || !zeros(d.subspan(0x9C))) return false;
    for (size_t k = 0; k < 10; ++k) {
        const uint32_t score = word(d, 0x28 + 4 * k);
        if (!initials(d.subspan(4 * k, 4)) || score > 100'000'000 || (k && score > word(d, 0x24 + 4 * k))) return false;
    }
    return word(d, 0x50) < 7 && d[0x60] <= 1;
}
// Mission Mode: the player's initials, which of the 17 drivers are there, how
// many of the six starting places, and how many of the ten missions are won.
inline bool progress(std::span<const uint8_t> d) {
    if (d.size() < 0x6C || !zeros(d.subspan(0x6C)) || !initials(d.subspan(4, 4))) return false;
    if (!std::ranges::all_of(d.subspan(8, 17), [](uint8_t b) { return b <= 1; })) return false;
    const uint32_t places = word(d, 0x1C);
    return places >= 1 && places <= 6 && word(d, 0x20) <= 10;
}

enum class Kind { Own, Console, Damaged };

// What a save is, by its signature as read and its data (kData bytes).
// `own` gets the signature this runtime would give it.
inline Kind judge(const Signature& read, std::span<const uint8_t> data, Signature* own) {
    static constexpr uint8_t key[16] = {};
    *own = hmac_sha1(key, sizeof key, data.data(), data.size());
    if (*own == read) return Kind::Own;
    return !zeros(read) && (scores(data) || progress(data)) ? Kind::Console : Kind::Damaged;
}

}  // namespace qilin::host::console_save
