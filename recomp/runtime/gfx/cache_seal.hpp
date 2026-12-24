// The pipeline cache's file with a seal before the driver's data: a mark, the
// length and a hash. A file cut short or changed on the disk still had a sound
// header, and went to the driver, which can crash on it at every start. A file
// without the mark is an earlier version's and read as it is.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace qilin::gfx {

inline constexpr std::string_view kCacheSeal = "QILSEAL1";
inline constexpr size_t kCacheSealBytes = 32;

// Eight bytes at a time (a cache can be tens of megabytes), each step
// undoable, so no one changed byte goes unseen.
inline uint64_t cache_seal_hash(std::string_view bytes) {
    uint64_t h = 0x9E3779B97F4A7C15u ^ bytes.size();
    for (size_t at = 0; at < bytes.size(); at += 8) {
        uint64_t word = 0;
        std::memcpy(&word, bytes.data() + at, bytes.size() - at < 8 ? bytes.size() - at : 8);
        h = (h ^ word) * 0x9FB21C651E98DF25u;
        h ^= h >> 32;
    }
    return h;
}

// What goes before `bytes`: the mark, the length, the hash, eight zeros. In
// this computer's byte order: the file is only ever this computer's.
inline std::array<char, kCacheSealBytes> cache_seal(std::string_view bytes) {
    std::array<char, kCacheSealBytes> seal{};
    const uint64_t numbers[2] = {bytes.size(), cache_seal_hash(bytes)};
    std::memcpy(seal.data(), kCacheSeal.data(), kCacheSeal.size());
    std::memcpy(seal.data() + kCacheSeal.size(), numbers, sizeof numbers);
    return seal;
}

// The data in a file's bytes; none where the seal says they aren't whole.
inline std::optional<std::string_view> unsealed_cache(std::string_view file) {
    if (!file.starts_with(kCacheSeal)) return file;
    if (file.size() < kCacheSealBytes) return std::nullopt;
    uint64_t numbers[2];
    std::memcpy(numbers, file.data() + kCacheSeal.size(), sizeof numbers);
    const std::string_view bytes = file.substr(kCacheSealBytes);
    if (numbers[0] != bytes.size() || numbers[1] != cache_seal_hash(bytes)) return std::nullopt;
    return bytes;
}

}  // namespace qilin::gfx
