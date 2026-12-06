#pragma once

#include <cstdint>

namespace qilin::scarface {

inline constexpr uint32_t kBinkMmxProbe = 0x310070;
inline constexpr uint32_t kBinkHasMmx = 0x4679B8;
inline constexpr uint32_t kBinkUseMmx = 0x4CA308;

inline constexpr uint32_t kSwitchToFiber = 0x3094E8;
inline constexpr uint32_t kDeleteFiber = 0x3094D5;
inline constexpr uint32_t kFiberStart = 0x309404;
inline constexpr uint32_t kXapiTlsIndex = 0x4929CC;

inline constexpr uint32_t kD3dCreateDevice = 0x3294A0;
inline constexpr uint32_t kD3dReset = 0x329BD0;
inline constexpr uint32_t kD3dRelease = 0x329920;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x32FF90;
inline constexpr uint32_t kD3dReleaseGuestResources = 0x330B30;
inline constexpr uint32_t kD3dSetTile = 0x32AD10;
inline constexpr uint32_t kD3dMakeSpace = 0x332170;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x332180;
inline constexpr uint32_t kD3dBlockOnResource = 0x3321F0;
inline constexpr uint32_t kD3dSwap = 0x32BE70;
inline constexpr uint32_t kD3dClear = 0x32C130;
inline constexpr uint32_t kD3dDrawVertices = 0x32F220;
inline constexpr uint32_t kD3dDrawVerticesUp = 0x32F0B0;
inline constexpr uint32_t kD3dDrawIndexed = 0x32F2C0;
inline constexpr uint32_t kD3dCopyRects = 0x329F50;
inline constexpr uint32_t kD3dVertexBufferLock = 0x32FBE0;
inline constexpr uint32_t kD3dPaletteLock = 0x32FC90;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x329960;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x32AC10;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x32ACB0;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x329970;
inline constexpr uint32_t kD3dSetVerticalBlankCallback = 0x3299E0;
inline constexpr uint32_t kD3dBlockUntilVerticalBlank = 0x329A00;
inline constexpr uint32_t kD3dVerticalBlankCallbackOffset = 0x1DB8;
inline constexpr uint32_t kPddiVerticalBlankCallback = 0x29A9B0;

inline constexpr uint32_t kD3dInitialMethods = 0x32FDB0;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x3300C0;
inline constexpr uint32_t kD3dSetVertexShader = 0x32EBF0;
inline constexpr uint32_t kD3dSetRenderTarget = 0x329C80;
inline constexpr uint32_t kD3dDefaultState = 0x32FEC0;
inline constexpr uint32_t kD3dGetGammaRamp = 0x329700;
inline constexpr uint32_t kD3dSetGammaRamp = 0x329670;
inline constexpr uint32_t kD3dGetRenderTarget = 0x32A280;
inline constexpr uint32_t kD3dSurfaceGetDesc = 0x32EFE0;

inline constexpr uint32_t kD3dDeviceStorage = 0x33AB20;
inline constexpr uint32_t kD3dDeviceStorageBytes = 0x24A0;
inline constexpr uint32_t kD3dDevicePointer = 0x33AB18;
inline constexpr uint32_t kD3dDirtyFlags = 0x33A678;
inline constexpr uint32_t kD3dFixedFunctionShader = 0x33D198;
inline constexpr uint32_t kD3dStreams = 0x33CFC0;
inline constexpr uint32_t kD3dTextureStates = 0x33A680;
inline constexpr uint32_t kD3dRenderStates = 0x33A880;
inline constexpr uint32_t kD3dVertexConstantShadow = 0x339A60;
inline constexpr uint32_t kD3dSetVertexConstant1 = 0x32E5F0;
inline constexpr uint32_t kD3dSetVertexConstantN = 0x32E6F0;
inline constexpr uint32_t kD3dPassthroughNoFog = 0x338AE8;
inline constexpr uint32_t kD3dPassthroughOrtho = 0x338A38;
inline constexpr uint32_t kD3dPassthroughPerspective = 0x338978;
inline constexpr uint32_t kD3dFogFlat = 0x339818;
inline constexpr uint32_t kD3dFogExp = 0x3E3670;
inline constexpr uint32_t kD3dFogExp2 = 0x3E366C;

// Offsets in this XDK's CDevice, relative to kD3dDeviceStorage.
inline constexpr uint32_t kD3dIndexBaseOffset = 0x1C;
inline constexpr uint32_t kD3dVertexBaseOffset = 0x20;
inline constexpr uint32_t kD3dPixelShaderOffset = 0x784;
inline constexpr uint32_t kD3dPixelShaderCombinerOffset = 0x788;
inline constexpr uint32_t kD3dVertexShaderOffset = 0x794;
inline constexpr uint32_t kD3dVertexShaderHandleOffset = 0x798;
inline constexpr uint32_t kD3dVertexShaderProgramOffset = 0x79C;
inline constexpr uint32_t kD3dIndexBufferOffset = 0x7A0;
inline constexpr uint32_t kD3dLightRecordsOffset = 0x7A4;
// Eight light record pointers and a packed two-bit type per slot. A record's
// +0x8C holds its slot index (or -1), so it isn't a linked-list pointer.
inline constexpr uint32_t kD3dEnabledLightsOffset = 0x7AC;
inline constexpr uint32_t kD3dEnabledLightTypesOffset = 0x7CC;
inline constexpr uint32_t kD3dReferencesOffset = 0x938;
inline constexpr uint32_t kD3dWScaleOffset = 0x944;
inline constexpr uint32_t kD3dZScaleOffset = 0x948;
inline constexpr uint32_t kD3dSampleScaleOffset = 0x95C;
inline constexpr uint32_t kD3dTransformsOffset = 0xC60;
inline constexpr uint32_t kD3dViewportOffset = 0xEE0;
inline constexpr uint32_t kD3dScreenOffset = 0xEF8;
inline constexpr uint32_t kD3dMaterialOffset = 0xF00;
inline constexpr uint32_t kD3dBackMaterialOffset = 0xF44;
inline constexpr uint32_t kD3dTexturesOffset = 0xF88;
inline constexpr uint32_t kD3dPalettesOffset = 0xF98;
inline constexpr uint32_t kD3dVertexProgramOffset = 0x10A8;
inline constexpr uint32_t kD3dRenderTargetOffset = 0x1A04;
inline constexpr uint32_t kD3dDepthTargetOffset = 0x1A08;
inline constexpr uint32_t kD3dFrameBufferCountOffset = 0x1A10;
inline constexpr uint32_t kD3dFrameBuffersOffset = 0x1A14;
inline constexpr uint32_t kD3dAutoDepthOffset = 0x1A20;
inline constexpr uint32_t kD3dHardwareApertureOffset = 0x1C28;
inline constexpr uint32_t kD3dPendingBlankReportsOffset = 0x1D9C;
inline constexpr uint32_t kD3dPendingBlankReportSlotBytes = 0x0C;
inline constexpr uint32_t kD3dGammaRampsOffset = 0x1E04;
inline constexpr uint32_t kD3dGammaPendingOffset = 0x2404;
inline constexpr uint32_t kD3dGammaCurrentOffset = 0x240C;
inline constexpr uint32_t kD3dSwapCountOffset = 0x2478;

}  // namespace qilin::scarface
