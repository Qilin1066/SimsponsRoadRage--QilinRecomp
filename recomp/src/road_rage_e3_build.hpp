#pragma once

#include <cstdint>

// The Simpsons: Road Rage, the demo shown at E3 2001: addresses in the exact
// executable game_builds.hpp names, linked with XDK 3521 (May 2001), the
// alpha kit's. How each was found: docs/xbe-analysis.md, "The E3 2001 demo".
namespace qilin::road_rage_e3 {

inline constexpr uint32_t kOutputDebugString = 0x44F848;
inline constexpr uint32_t kLocalFree = 0x4537BE;
inline constexpr uint32_t kDebugBreak = 0x4886A0;  // Pure3D's: int3
// Pure3D's cameras (runtime/host/aspect.cpp), whose fields are the release's.
inline constexpr uint32_t kCameraSetFov = 0x486870;
inline constexpr uint32_t kCameraBoundsVisibility = 0x486AB0, kCameraPointVisibility = 0x486BB0, kCameraApply = 0x486C70;

// Where the game is, a bit of its main loop's object (0x5769F8, +0x24, set at
// 0x402780): 1 starting, 4 the front end, 8 its results, 0x3F0 a race, as in
// the release (runtime/host/d3d.cpp, kRoadRageContext).
inline constexpr uint32_t kContext = 0x576A1C;

// DirectSound: the one function, and the method tables of its two objects.
inline constexpr uint32_t kDirectSoundCreate = 0x4FD9E0;
inline constexpr uint32_t kDirectSoundMethods = 0x550908, kSoundBufferMethods = 0x550A20;

// Direct3D 8, XDK 3521.
inline constexpr uint32_t kD3dCreateDevice = 0x515FA0;
inline constexpr uint32_t kD3dSetGammaRamp = 0x5160C0;
inline constexpr uint32_t kD3dRelease = 0x516400;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x5164D0;
inline constexpr uint32_t kD3dReset = 0x516650;
inline constexpr uint32_t kD3dSetRenderTarget = 0x5166F0;
inline constexpr uint32_t kD3dCopyRects = 0x516960;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x5172A0;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x5172D0;
inline constexpr uint32_t kD3dSetTile = 0x517330;
inline constexpr uint32_t kD3dPresent = 0x517C00;           // Present's four arguments, as the PC's Direct3D has it
inline constexpr uint32_t kD3dInternalRelease = 0x517EF0;   // the device's own reference to a resource
inline constexpr uint32_t kD3dClear = 0x519080;
inline constexpr uint32_t kD3dSetVertexShader = 0x519E40;
inline constexpr uint32_t kD3dVertexBufferLock = 0x51A0A0;
inline constexpr uint32_t kD3dDrawVertices = 0x51A330;
inline constexpr uint32_t kD3dDrawIndexed = 0x51A3D0;
inline constexpr uint32_t kD3dDrawRectPatch = 0x51B8D0;
inline constexpr uint32_t kD3dDeletePatch = 0x51C030;
inline constexpr uint32_t kD3dInitialMethods = 0x51CCA0;
inline constexpr uint32_t kD3dDefaultState = 0x51CE20;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x51CEE0;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x51CFA0;
inline constexpr uint32_t kD3dKickOff = 0x520460;
inline constexpr uint32_t kD3dSetFence = 0x520530;
inline constexpr uint32_t kD3dBlockOnTime = 0x5205A0;       // one argument here: the time
inline constexpr uint32_t kD3dMakeSpace = 0x5207E0;         // CDevice's: this in ecx, the room's address in eax
inline constexpr uint32_t kD3dKickOffAndWait = 0x520970;
inline constexpr uint32_t kD3dBlockOnResource = 0x520980;
inline constexpr uint32_t kD3dDestroyReturn = 0x517DF2, kD3dLock2dReturn = 0x52125E;  // BlockOnResource's callers

// Direct3D's data.
inline constexpr uint32_t kD3dDeviceStorage = 0x57BE00;
inline constexpr uint32_t kD3dDirtyFlags = kD3dDeviceStorage + 8;  // (a global in the later kits)
inline constexpr uint32_t kD3dDeviceMade = kD3dDeviceStorage + 0x58;
inline constexpr uint32_t kD3dGlobalDevice = 0x57E510, kD3dGlobalDeviceCopy = 0x57E514;
inline constexpr uint32_t kD3dPrivateDataList = 0x57E518;
inline constexpr uint32_t kD3dTextureStates = 0x57E5A8;
inline constexpr uint32_t kD3dRenderStates = 0x57E7A8;
inline constexpr uint32_t kD3dStreams = 0x57E9D0;
inline constexpr uint32_t kD3dFixedFunctionShader = 0x57EA90;
inline constexpr uint32_t kD3dKickoffSize = 0x5810D8, kD3dPushBufferSize = 0x5810DC;
inline constexpr uint32_t kD3dFogFlat = 0x552200, kD3dFogExp = 0x5521FC, kD3dFogExp2 = 0x5521F8;
inline constexpr uint32_t kD3dPassthroughNoFog = 0x533158, kD3dPassthroughOrtho = 0x533078, kD3dPassthroughPerspective = 0x532F98;
inline constexpr uint32_t kD3dPassthroughWords = 0x38;  // each of the three

// The device object (0x2710 bytes).
inline constexpr uint32_t kD3dDeviceBytes = 0x2710;
inline constexpr uint32_t kD3dFlagsOffset = 0x0C;
inline constexpr uint32_t kD3dRefsOffset = 0x58;
inline constexpr uint32_t kD3dRenderTargetOffset = 0x5C, kD3dRenderDepthOffset = 0x60;
inline constexpr uint32_t kD3dPixelShaderOffset = 0x64;
inline constexpr uint32_t kD3dVertexShaderOffset = 0xB4;
inline constexpr uint32_t kD3dIndexBaseOffset = 0xBC, kD3dIndexBufferOffset = 0xC0;
inline constexpr uint32_t kD3dLightsOffset = 0xC4, kD3dEnabledLightsOffset = 0xCC;
inline constexpr uint32_t kD3dWScaleOffset = 0x138, kD3dZScaleOffset = 0x140, kD3dSampleScaleOffset = 0x148;
inline constexpr uint32_t kD3dTransformsOffset = 0x490;
inline constexpr uint32_t kD3dViewportOffset = 0x710;
inline constexpr uint32_t kD3dMaterialOffset = 0x728, kD3dBackMaterialOffset = 0x76C;
inline constexpr uint32_t kD3dTexturesOffset = 0x7B0, kD3dPalettesOffset = 0x7C0;
inline constexpr uint32_t kD3dVertexConstantsOffset = 0x8D0, kD3dVertexProgramOffset = 0x14D0;
inline constexpr uint32_t kD3dFrameBufferCountOffset = 0x1D5C;
inline constexpr uint32_t kD3dFrameBuffersOffset = 0x1D60, kD3dSurfaceBytes = 0x18;  // the surfaces themselves, back buffer first
inline constexpr uint32_t kD3dAutoDepthDataOffset = 0x1DA8, kD3dAutoDepthOffset = 0x1DAC;
inline constexpr uint32_t kD3dHardwareApertureOffset = 0x1E90;
inline constexpr uint32_t kD3dPendingBlankReportsOffset = 0x2068, kD3dPendingBlankReportSlotBytes = 12;
inline constexpr uint32_t kD3dGammaRampsOffset = 0x20D0, kD3dGammaPendingOffset = 0x26D0, kD3dGammaCurrentOffset = 0x26D8;
inline constexpr uint32_t kD3dSwapCountOffset = 0x26F0;

// A vertex shader object's attributes: {stream, offset, format} each 16 bytes.
// Twenty: a fixed-function format's texture coordinate sets are kept in the
// last four, and the state flush puts them in 9 to 12 by D3DTSS_TEXCOORDINDEX.
inline constexpr uint32_t kD3dShaderSlots = 0x28, kD3dShaderSets = 16;
inline constexpr uint32_t kD3dShaderSetCount = 0x0C;     // how many of those sets the format has
inline constexpr uint32_t kD3dShaderProgram = 0x4;       // the flags' bit: the object has a program

}  // namespace qilin::road_rage_e3
