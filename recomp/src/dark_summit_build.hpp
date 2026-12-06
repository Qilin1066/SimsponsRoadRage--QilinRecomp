#pragma once

#include <cstdint>

namespace qilin::dark_summit {

inline constexpr uint32_t kOpeningScreenUpdate = 0x3DE60;

inline constexpr uint32_t kOutputDebugString = 0x1419D0;
inline constexpr uint32_t kBinkMmxProbe = 0x1A92C0;

inline constexpr uint32_t kD3dCreateDevice = 0x15D3C0;
inline constexpr uint32_t kD3dClear = 0x161B20;
inline constexpr uint32_t kD3dReset = 0x15B530;
inline constexpr uint32_t kD3dRelease = 0x15B2C0;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x15FD60;
inline constexpr uint32_t kD3dReleaseGuestResources = 0x1608C0;
inline constexpr uint32_t kD3dCopyRects = 0x15BAB0;
inline constexpr uint32_t kD3dSetTile = 0x15C500;
inline constexpr uint32_t kD3dMakeSpace = 0x15F9A0;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x15F9B0;
inline constexpr uint32_t kD3dKickOff = 0x15F550;
inline constexpr uint32_t kD3dKickOffAndWait = 0x15F9F0;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x15B300;
inline constexpr uint32_t kD3dBlockUntilVerticalBlank = 0x15B3E0;
inline constexpr uint32_t kD3dIsBusy = 0x15C430;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x15C470;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x15C4A0;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x15B380;
inline constexpr uint32_t kD3dSetGammaRamp = 0x15AFA0;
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

inline constexpr uint32_t kD3dDeviceStorageBytes = 0x2C60;
inline constexpr uint32_t kD3dHardwareApertureOffset = 0x23E8;
inline constexpr uint32_t kD3dPendingBlankReportsOffset = 0x2598;
inline constexpr uint32_t kD3dPendingBlankReportSlotBytes = 8;
inline constexpr uint32_t kD3dPrivateDataList = 0x17AD88;

}  // namespace qilin::dark_summit
