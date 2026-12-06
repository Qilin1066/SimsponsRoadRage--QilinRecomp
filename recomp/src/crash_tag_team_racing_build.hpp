#pragma once

#include <cstdint>

namespace qilin::crash_tag_team_racing {

inline constexpr uint32_t kOutputDebugString = 0x20648C;
inline constexpr uint32_t kBinkMmxProbe = 0x20CAB0;
inline constexpr uint32_t kBinkHasMmx = 0x331388;
inline constexpr uint32_t kBinkUseMmx = 0x370BF0;
inline constexpr uint32_t kPatchKernelCode = 0x11E043;
inline constexpr uint32_t kChangeKernelDescriptor = 0x121F38;
inline constexpr uint32_t kSwitchToFiber = 0x2063EA;
inline constexpr uint32_t kDeleteFiber = 0x2063D7;
inline constexpr uint32_t kFiberStart = 0x206306;
inline constexpr uint32_t kXapiTlsIndex = 0x34F2A0;
inline constexpr uint32_t kMountMemoryUnit = 0x2B3125;
inline constexpr uint32_t kUnmountMemoryUnit = 0x2B3257;

inline constexpr uint32_t kXgIsSwizzledFormat = 0x268634;
inline constexpr uint32_t kXgSwizzleRect = 0x268A73;
inline constexpr uint32_t kXgSwizzleBox = 0x2691C4;
inline constexpr uint32_t kXgBufferGetPointer = 0x2605FC;
inline constexpr uint32_t kXgBufferGetSize = 0x260606;
inline constexpr uint32_t kXgBufferRelease = 0x26414D;
inline constexpr uint32_t kXgAssembleShader = 0x268190;

inline constexpr uint32_t kD3dCreateDevice = 0x24C940;
inline constexpr uint32_t kD3dReset = 0x24CFE0;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x253540;
inline constexpr uint32_t kD3dRelease = 0x24CD30;
inline constexpr uint32_t kD3dDeviceRefCount = 0x938;
inline constexpr uint32_t kD3dDestroyDevice = 0x2540E0;
inline constexpr uint32_t kD3dFreeNativePushBuffer = 0x254D30;
inline constexpr uint32_t kD3dDisplayQueuePending = 0x2560D0;
inline constexpr uint32_t kD3dDisplayStateOffset = 0x1C28;
inline constexpr uint32_t kD3dDeviceBytes = 0x24A0;
inline constexpr uint32_t kD3dSetTile = 0x24E120;
inline constexpr uint32_t kD3dMakeSpace = 0x255420;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x255430;
inline constexpr uint32_t kD3dBlockOnResource = 0x2554A0;
inline constexpr uint32_t kD3dVertexBufferLock = 0x24FA80;
inline constexpr uint32_t kD3dPaletteLock = 0x24FB30;
inline constexpr uint32_t kD3dSwap = 0x24F280;
inline constexpr uint32_t kD3dClear = 0x252620;
inline constexpr uint32_t kD3dDrawVertices = 0x24FD60;
inline constexpr uint32_t kD3dDrawVerticesUp = 0x24FBF0;
inline constexpr uint32_t kD3dDrawIndexed = 0x24FE00;
inline constexpr uint32_t kD3dCopyRects = 0x24D360;
inline constexpr uint32_t kD3dSetGammaRamp = 0x24CA50;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x24CD70;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x24E020;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x24E0C0;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x24CD80;
inline constexpr uint32_t kD3dBlockUntilVerticalBlank = 0x24CE10;
inline constexpr uint32_t kD3dSetLight = 0x24D900;
inline constexpr uint32_t kD3dLightEnable = 0x24DBC0;

inline constexpr uint32_t kD3dInitialMethods = 0x253360;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x253670;
inline constexpr uint32_t kD3dSetVertexShader = 0x250DA0;
inline constexpr uint32_t kD3dSetRenderTarget = 0x24D090;
inline constexpr uint32_t kD3dDefaultState = 0x253470;
inline constexpr uint32_t kD3dGetGammaRamp = 0x24CAE0;
inline constexpr uint32_t kD3dGetRenderTarget = 0x24D690;
inline constexpr uint32_t kD3dSurfaceGetDesc = 0x24F6B0;
inline constexpr uint32_t kD3dGetViewport = 0x24CC60;
inline constexpr uint32_t kD3dSetVerticalBlankCallback = 0x24CDF0;
inline constexpr uint32_t kD3dVerticalBlankCallbackOffset = 0x1DB8;
inline constexpr uint32_t kPddiVerticalBlankCallback = 0x19C6C0;

// Crash uses the same CDevice and render-state layouts as Scarface, with
// different globals, state tables, and microcode locations in the image.
inline constexpr uint32_t kD3dDeviceStorage = 0x25E0C0;
inline constexpr uint32_t kD3dDevicePointer = 0x25E0B8;
inline constexpr uint32_t kD3dPushBufferSize = 0x260564;
inline constexpr uint32_t kD3dKickoffSize = 0x260560;
inline constexpr uint32_t kD3dDeviceMade = 0x25E9F8;
inline constexpr uint32_t kD3dDirtyFlags = 0x25DC18;
inline constexpr uint32_t kD3dFixedFunctionShader = 0x25CEE0;
inline constexpr uint32_t kD3dStreams = 0x25CD08;
inline constexpr uint32_t kD3dTextureStates = 0x25DC20;
inline constexpr uint32_t kD3dRenderStates = 0x25DE20;
inline constexpr uint32_t kD3dVertexConstantShadow = 0x25D000;
inline constexpr uint32_t kD3dPassthroughNoFog = 0x25BD08;
inline constexpr uint32_t kD3dPassthroughOrtho = 0x25BC58;
inline constexpr uint32_t kD3dPassthroughPerspective = 0x25BB98;
inline constexpr uint32_t kD3dFogFlat = 0x25CAC8;
inline constexpr uint32_t kD3dFogExp = 0x2EBA30;
inline constexpr uint32_t kD3dFogExp2 = 0x2EBA2C;

}  // namespace qilin::crash_tag_team_racing
