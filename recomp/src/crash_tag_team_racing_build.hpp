#pragma once

#include <cstdint>

namespace qilin::crash_tag_team_racing {

inline constexpr uint32_t kOutputDebugString = 0x20648C;
inline constexpr uint32_t kBinkMmxProbe = 0x20CAB0;
inline constexpr uint32_t kBinkHasMmx = 0x331388;
inline constexpr uint32_t kBinkUseMmx = 0x370BF0;
inline constexpr uint32_t kPatchKernelCode = 0x11E043;
inline constexpr uint32_t kChangeKernelDescriptor = 0x121F38;

}  // namespace qilin::crash_tag_team_racing
