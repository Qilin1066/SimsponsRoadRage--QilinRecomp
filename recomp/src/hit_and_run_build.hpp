#pragma once

#include <cstdint>

namespace qilin::hit_and_run {

inline constexpr uint32_t kXapiVerifyMedia = 0x12673E;
inline constexpr uint32_t kCameraSetFov = 0x153520;
inline constexpr uint32_t kCameraApply = 0x153AB0;
inline constexpr uint32_t kViewBegin = 0x130DE0;
inline constexpr uint32_t kViewEnd = 0x131000;
inline constexpr uint32_t kWorldSceneVisibility = 0x0AC130;
inline constexpr uint32_t kDisplayIsWidescreen = 0x16E040;
// Optional PDDI frame throttle immediately before Swap, not a game wait.
inline constexpr uint32_t kPddiVblankReturn = 0x16E45F;
// The game flow (0x44FF0) and its context's number at +8, as 0x44ED0's table
// has them: 1 start-up, 3, 6 and 8 the loading screens before the
// demonstration, a bonus race and the game. The loading manager (0x4D270)
// has a request in hand while its byte at +0x73AC is set (0x4CDC0). The film
// player is at +0x54 of the object at 0x2E7748, its state at +4: 0 and 4 idle.
inline constexpr uint32_t kGameFlow = 0x2E6B10, kLoadingManager = 0x2E6D6C, kPresentation = 0x2E7748;

inline constexpr uint32_t kBinkMmxProbe = 0x1FB870;
inline constexpr uint32_t kBinkHasMmx = 0x2E2DD0;
inline constexpr uint32_t kBinkUseMmx = 0x35DAF0;

inline constexpr uint32_t kXMountMuA = 0x26ACE5;
inline constexpr uint32_t kXUnmountMu = 0x26AE17;

inline constexpr uint32_t kXgSwizzleRect = 0x24C62B;
inline constexpr uint32_t kXgSwizzleBox = 0x24CD7C;

inline constexpr uint32_t kD3dGetAdapterModeCount = 0x22FD80;
inline constexpr uint32_t kD3dGetDeviceCaps = 0x22FD90;
inline constexpr uint32_t kD3dDeviceGetDeviceCaps = 0x2265A0;
inline constexpr uint32_t kD3dCheckDeviceFormat = 0x22FDC0;
inline constexpr uint32_t kD3dSetPushBufferSize = 0x22FE40;
inline constexpr uint32_t kD3dCreateDevice = 0x22FE60;
inline constexpr uint32_t kD3dDeviceRelease = 0x2268E0;
inline constexpr uint32_t kD3dDeviceReset = 0x226B20;
inline constexpr uint32_t kD3dDeviceShutdown = 0x2263F0;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x225850;
inline constexpr uint32_t kD3dSetTile = 0x227C60;
inline constexpr uint32_t kD3dMakeSpace = 0x223B50;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x223A10;
inline constexpr uint32_t kD3dBlockOnResource = 0x223BD0;
inline constexpr uint32_t kD3dClear = 0x22B9F0;
inline constexpr uint32_t kD3dSwap = 0x230970;
inline constexpr uint32_t kD3dKickOffAndWait = 0x223BB0;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x226920;
inline constexpr uint32_t kD3dBlockUntilVerticalBlank = 0x2269C0;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x227B60;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x227C00;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x226930;
inline constexpr uint32_t kD3dDrawVertices = 0x222EC0;
inline constexpr uint32_t kD3dCopyRects = 0x226EA0;
inline constexpr uint32_t kD3dDrawIndexed = 0x222F60;
inline constexpr uint32_t kD3dBegin = 0x2232B0;
inline constexpr uint32_t kD3dEnd = 0x2232F0;
inline constexpr uint32_t kD3dSetVertexData2f = 0x2231C0;
inline constexpr uint32_t kD3dSetVertexData4f = 0x223200;
inline constexpr uint32_t kD3dSetVertexData4ub = 0x223260;
inline constexpr uint32_t kD3dVertexBufferLock = 0x22E4F0;
inline constexpr uint32_t kD3dPaletteLock = 0x22E5A0;

inline constexpr uint32_t kD3dDeviceStorage = 0x234060;
inline constexpr uint32_t kD3dGlobalDevice = 0x234058;
inline constexpr uint32_t kD3dDeviceRefs = 0x234994;
inline constexpr uint32_t kD3dPushBufferSize = 0x2364F4;
inline constexpr uint32_t kD3dKickoffSize = 0x2364F0;
inline constexpr uint32_t kD3dDirtyFlags = 0x233BB8;
inline constexpr uint32_t kD3dFixedFunctionShader = 0x2366E8;
inline constexpr uint32_t kD3dInitialMethods = 0x225670;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x225980;
inline constexpr uint32_t kD3dDefaultState = 0x225780;
inline constexpr uint32_t kD3dSetVertexShader = 0x229B20;
inline constexpr uint32_t kD3dSetRenderTarget = 0x226BD0;
inline constexpr uint32_t kD3dGetGammaRamp = 0x226690;
inline constexpr uint32_t kD3dSetGammaRamp = 0x226600;
inline constexpr uint32_t kD3dGetRenderTarget = 0x2271D0;
inline constexpr uint32_t kD3dGetDepthStencilSurface2 = 0x2271F0;
inline constexpr uint32_t kD3dSurfaceGetDesc = 0x22BF00;
inline constexpr uint32_t kD3dCreateImageSurface = 0x22BE70;
inline constexpr uint32_t kD3dCreateTexture = 0x230B20;
inline constexpr uint32_t kD3dTextureGetLevelDesc = 0x230BD0;
inline constexpr uint32_t kD3dVolumeTextureGetLevelDesc = 0x230C60;
inline constexpr uint32_t kD3dResourceRelease = 0x228490;
inline constexpr uint32_t kD3dResourceReleaseInternal = 0x228570;
inline constexpr uint32_t kD3dSetVerticalBlankCallback = 0x2269A0;
inline constexpr uint32_t kPddiVerticalBlankCallback = 0x16DED0;

inline constexpr uint32_t kD3dStreams = 0x236510;
inline constexpr uint32_t kD3dTextureStates = 0x233BC0;
inline constexpr uint32_t kD3dRenderStates = 0x233DC0;
inline constexpr uint32_t kD3dVertexConstantShadow = 0x232FA0;
inline constexpr uint32_t kD3dPassthroughNoFog = 0x232180;
inline constexpr uint32_t kD3dPassthroughOrtho = 0x2320D0;
inline constexpr uint32_t kD3dPassthroughPerspective = 0x232010;
inline constexpr uint32_t kD3dFogFlat = 0x231CA8;
inline constexpr uint32_t kD3dFogExp = 0x284DCC;
inline constexpr uint32_t kD3dFogExp2 = 0x284DC8;

// CDevice offsets read or written during renderer startup.
inline constexpr uint32_t kD3dRefsOffset = 0x934;
inline constexpr uint32_t kD3dVertexShaderOffset = 0x790;
inline constexpr uint32_t kD3dFrameBufferCountOffset = 0x1A00;
inline constexpr uint32_t kD3dFrameBuffersOffset = 0x1A04;
inline constexpr uint32_t kD3dAutoDepthOffset = 0x1A10;
inline constexpr uint32_t kD3dGammaRampsOffset = 0x1DF4;
inline constexpr uint32_t kD3dGammaCurrentOffset = 0x23FC;
inline constexpr uint32_t kD3dRenderTargetOffset = 0x19F4;
inline constexpr uint32_t kD3dRenderDepthOffset = 0x19F8;
inline constexpr uint32_t kD3dViewportOffset = 0xED0;
inline constexpr uint32_t kD3dSwapCountOffset = 0x2468;
inline constexpr uint32_t kD3dVBlankCallbackOffset = 0x1DA8;
inline constexpr uint32_t kD3dVBlankEventOffset = 0x1DAC;
inline constexpr uint32_t kD3dInitialDirtyMask = 0xFF7F7F;

// Device extent and embedded display fields checked by stock shutdown.
inline constexpr uint32_t kD3dDeviceBytes = 0x2490;
inline constexpr uint32_t kD3dDisplayApertureOffset = 0x1C18;
inline constexpr uint32_t kD3dDisplayPending0Offset = 0x1D8C;
inline constexpr uint32_t kD3dDisplayPending1Offset = 0x1D98;

// CDevice fields used by the draw path.
inline constexpr uint32_t kD3dPixelShaderOffset = 0x780;
inline constexpr uint32_t kD3dEnabledLightsOffset = 0x7A8;
inline constexpr uint32_t kD3dWScaleOffset = 0x940;
inline constexpr uint32_t kD3dZScaleOffset = 0x944;
inline constexpr uint32_t kD3dSampleScaleOffset = 0x958;
inline constexpr uint32_t kD3dTransformsOffset = 0xC50;
inline constexpr uint32_t kD3dScreenOffset = 0xEE8;
inline constexpr uint32_t kD3dMaterialOffset = 0xEF0;
inline constexpr uint32_t kD3dBackMaterialOffset = 0xF34;
inline constexpr uint32_t kD3dTexturesOffset = 0xF78;
inline constexpr uint32_t kD3dPalettesOffset = 0xF88;
inline constexpr uint32_t kD3dVertexProgramOffset = 0x1098;

}  // namespace qilin::hit_and_run
