#pragma once

#include <cstdint>

namespace qilin::dark_summit {

inline constexpr uint32_t kOutputDebugString = 0x1419D0;

inline constexpr uint32_t kD3dCreateDevice = 0x15D3C0;
inline constexpr uint32_t kD3dClear = 0x161B20;
inline constexpr uint32_t kD3dSetTile = 0x15C500;
inline constexpr uint32_t kD3dMakeSpace = 0x15F9A0;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x15F9B0;
inline constexpr uint32_t kD3dKickOff = 0x15F550;
inline constexpr uint32_t kD3dKickOffAndWait = 0x15F9F0;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x15B300;
inline constexpr uint32_t kD3dIsBusy = 0x15C430;
inline constexpr uint32_t kD3dBlockOnTime = 0x15F6F0;
inline constexpr uint32_t kD3dVertexBufferLock = 0x166980;
inline constexpr uint32_t kD3dSwap = 0x1693C0;
inline constexpr uint32_t kD3dSetFlickerFilter = 0x15B410;
inline constexpr uint32_t kD3dSetSoftDisplayFilter = 0x15B430;
inline constexpr uint32_t kD3dBlockOnResource = 0x15FA10;
inline constexpr uint32_t kD3dDrawVertices = 0x166A50;
inline constexpr uint32_t kD3dDrawIndexed = 0x166AF0;

inline constexpr uint32_t kD3dInitialMethods = 0x15FBC0;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x15FE80;
inline constexpr uint32_t kD3dDefaultState = 0x15FCA0;
inline constexpr uint32_t kD3dSetVertexShader = 0x15D1C0;
inline constexpr uint32_t kD3dSetRenderTarget = 0x15B5E0;

}  // namespace qilin::dark_summit
