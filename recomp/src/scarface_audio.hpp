// DirectSound addresses for the supported Scarface XBE.
#pragma once

#include <cstdint>

namespace qilin::scarface {

inline constexpr uint32_t kAudioDefaultMixBins = 0x3663CC;
inline constexpr uint32_t kAudioCalculatePitch = 0x35E13C;
inline constexpr uint32_t kAudioDownloadEffectsImage = 0x35EC5B;
inline constexpr uint32_t kAudioSetI3dl2Listener = 0x35FCE0;
inline constexpr uint32_t kAudioCommitDeferredSettings = 0x35FAE5;
inline constexpr uint32_t kAudioSynchronizePlayback = 0x35EC82;

}  // namespace qilin::scarface
