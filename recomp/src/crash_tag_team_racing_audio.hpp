// DirectSound addresses for the USA Crash Tag Team Racing XBE.
#pragma once

#include <cstdint>
#include <vector>

namespace qilin::crash_tag_team_racing {

inline constexpr uint32_t kAudioDefaultMixBins = 0x2895F4;
inline constexpr uint32_t kAudioCalculatePitch = 0x280C32;
inline constexpr uint32_t kAudioDownloadEffectsImage = 0x281704;
inline constexpr uint32_t kAudioUseFullHrtf = 0x280C13;
inline constexpr uint32_t kAudioInitFullHrtf = 0x2833F3;
inline constexpr uint32_t kAudioSetI3dl2Listener = 0x282771;
inline constexpr uint32_t kAudioCommitDeferredSettings = 0x282576;
inline const std::vector<uint32_t> kLiftedAudioFunctions = {
    kAudioCalculatePitch, 0x2809C9, 0x2809EE, 0x2845FA, kAudioInitFullHrtf,
};

}  // namespace qilin::crash_tag_team_racing
