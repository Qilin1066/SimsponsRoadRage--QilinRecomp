#pragma once

#include <array>
#include <cstdint>

// The PAL release's addresses and device offsets (game_builds.hpp's
// kHitAndRun). hit_and_run_usa_build.hpp gives the USA/Japan release's by the
// same names: a constant added here is needed there too.
namespace qilin::hit_and_run {

inline constexpr uint32_t kXapiVerifyMedia = 0x12673E;
inline constexpr uint32_t kXapiStartup = 0x126B7A;
inline constexpr uint32_t kXapiStartupState = 0x35DAE0;
inline constexpr uint32_t kXapiSetLastError = 0x1260CD;
inline constexpr uint32_t kOutputDebugString = 0x20B17E;
inline constexpr uint32_t kCameraSetFov = 0x153520;
inline constexpr uint32_t kCameraApply = 0x153AB0;
inline constexpr uint32_t kViewBegin = 0x130DE0;
inline constexpr uint32_t kViewEnd = 0x131000;
inline constexpr uint32_t kWorldSceneVisibility = 0x0AC130;
// The smoke added as a damaged car, and a gag that smokes, is drawn.
inline constexpr uint32_t kCarSmoke = 0x1169A0, kGagSmoke = 0x1167B0;
// What the game does once a frame however short the frame is (host/game_hooks.cpp).
// The game flow's update, told the frame's milliseconds; the particles' move
// and the two calls that throw sparks; a coin drawn to the player, all coins
// drawn, and their counters to the next glint; a car's knock, its engine's
// revs, its drawing; the driver's "is it reversing" and a lens flare's fade;
// a character's move through a jump; and the four that ask whether a thing
// has come to rest.
inline constexpr uint32_t kFrameUpdate = 0x045020, kParticlesMove = 0x116400, kSparks = 0x115B60, kWheelSparksReturn = 0x0FD3C7;
inline constexpr uint32_t kCoinPull = 0x114B00, kCoinThrown = 0x114C20, kCoinsDrawn = 0x114D80, kCoinPullGlint = 0x2EC0D4, kCoinDrawnGlint = 0x2EC0DC;
inline constexpr uint32_t kCarKnock = 0x0F9C50, kEngineRevs = 0x0F8FB0, kCarDrawn = 0x0EF280;
inline constexpr uint32_t kReversing = 0x01C390, kLensFlareDrawn = 0x0AF630;
// A playing sound's volume and pitch, and its fade as it starts and stops:
// its next volume, then its service as a clip or as a stream.
inline constexpr uint32_t kFixedCameraPace = 0x0384B0, kFixedCameraPaceReturn = 0x0397CC;
inline constexpr uint32_t kSoundVolume = 0x0D1180, kClipServiced = 0x0D19B0, kStreamServiced = 0x0D1B30, kSoundVolumeReturn = 0x0D1CED;
// How much a car skids, as the sounds of its engine and tyres ask each frame.
inline constexpr uint32_t kSkidHeard = 0x0F9390;
// A rail camera's step along its rail towards the player (its stride at +0x344),
// the cheat that makes cars jump, and the traffic hearing the player's horn.
inline constexpr uint32_t kRailStep = 0x035FB0, kCheatJump = 0x0F8AA0, kTrafficEvent = 0x10F930;
// The people on the street, one added and one taken away in turn (the turn's
// byte), and the share of what a joint is past its limit by that it loses a step.
inline constexpr uint32_t kPedestrians = 0x112D00, kPedestriansTurn = 0x2D506C, kJointLoss = 0x2E18E0;
// A physics body's turn made from its spin and the step's length, and the
// square of the spin below which a body that isn't turning stands still.
inline constexpr uint32_t kTurnMade = 0x1C4450, kSpinRest = 0x2E17EC;
inline constexpr uint32_t kJumpMove = 0x01E460;
inline constexpr uint32_t kPropRest = 0x0AC3A0, kCarRest = 0x0F8C10, kCarParked = 0x0FBDD0, kCarFrame = 0x0FD2A0;
// Where the world layer's calls of the three functions above return to.
inline constexpr uint32_t kWorldViewBeginReturn = 0x0B7917;
inline constexpr uint32_t kWorldViewEndReturn = 0x0B79F9;
inline constexpr uint32_t kWorldVisibilityReturn = 0x0B7970;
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

inline constexpr uint32_t kD3dPrivateDataList = 0x23650C;
// Returns from destroy, Lock2D and Lock3D into the resource functions.
inline constexpr uint32_t kD3dDestroyReturn = 0x228352;
inline constexpr uint32_t kD3dLock2dReturn = 0x22C6F6;
inline constexpr uint32_t kD3dLock3dReturn = 0x22C79A;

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
inline constexpr uint32_t kD3dGammaPendingOffset = 0x23F4;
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
// The guest push buffer being recorded and the bytes already in it.
inline constexpr uint32_t kD3dGuestPushBufferOffset = 0x760;
inline constexpr uint32_t kD3dGuestPushBytesOffset = 0x764;

inline constexpr uint32_t kXppGamepad = 0x269714;
inline constexpr uint32_t kXInitDevicesJump = 0x26A79C;  // jump to the public entry
inline constexpr uint32_t kXInitDevices = 0x269BD3;
inline constexpr uint32_t kXGetDevices = 0x26A7A1;
inline constexpr uint32_t kXGetDeviceChanges = 0x26A7C3;
inline constexpr uint32_t kXInputOpen = 0x26A672;
inline constexpr uint32_t kXInputClose = 0x26A6C8;
inline constexpr uint32_t kXInputGetState = 0x26A6D4;
inline constexpr uint32_t kXInputSetState = 0x26A747;

// DirectSound's functions the host replaces.
inline constexpr uint32_t kAudioCreate = 0x24F842;
inline constexpr uint32_t kAudioAddRef = 0x24D26B;
inline constexpr uint32_t kAudioRelease = 0x24D281;
inline constexpr uint32_t kAudioDownloadEffectsImage = 0x24DDCE;
inline constexpr uint32_t kAudioSetI3dl2Listener = 0x24F67C;
inline constexpr uint32_t kAudioCommitDeferredSettings = 0x24F0D1;
inline constexpr uint32_t kAudioSetDistanceFactor = 0x24F55C;
inline constexpr uint32_t kAudioSetDopplerFactor = 0x24F580;
inline constexpr uint32_t kAudioSetRolloffFactor = 0x24F623;
inline constexpr uint32_t kAudioSetOrientation = 0x24F5A4;
inline constexpr uint32_t kAudioSetPosition = 0x24F5EE;
inline constexpr uint32_t kAudioSetVelocity = 0x24F647;
inline constexpr uint32_t kAudioUseFullHrtf = 0x24D2C8;
inline constexpr uint32_t kAudioDoWork = 0x24DF0D;
inline constexpr uint32_t kAudioCreateSoundBuffer = 0x24F538;
inline constexpr uint32_t kAudioBufferAddRef = 0x24D29C;
inline constexpr uint32_t kAudioBufferRelease = 0x24D2B2;
inline constexpr uint32_t kAudioBufferSetData = 0x24ECDE;
inline constexpr uint32_t kAudioBufferSetVolume = 0x24DDF5;
inline constexpr uint32_t kAudioBufferSetHeadroom = 0x24DE11;
inline constexpr uint32_t kAudioBufferSetMixBins = 0x24E713;
inline constexpr uint32_t kAudioBufferSetMixBinVolumes = 0x24DE2D;
inline constexpr uint32_t kAudioBufferSetAllParameters = 0x24E72F;
inline constexpr uint32_t kAudioBufferSetPosition = 0x24E74F;
inline constexpr uint32_t kAudioBufferSetRolloffCurve = 0x24E784;
inline constexpr uint32_t kAudioBufferSetI3dl2Source = 0x24E7A8;
inline constexpr uint32_t kAudioBufferSetFrequency = 0x24E6F7;
inline constexpr uint32_t kAudioBufferPlay = 0x24DE49;
inline constexpr uint32_t kAudioBufferStop = 0x24DE6D;
inline constexpr uint32_t kAudioBufferGetStatus = 0x24DE85;
inline constexpr uint32_t kAudioBufferGetCurrentPosition = 0x24DEA1;
inline constexpr uint32_t kAudioBufferSetCurrentPosition = 0x24DEC1;
inline constexpr uint32_t kAudioBufferLock = 0x24DEDD;
inline constexpr uint32_t kAudioBufferUnlock = 0x24D297;

// DirectSound's own data and the functions the host calls.
inline constexpr uint32_t kAudioDefaultMixBins = 0x2563E4;
inline constexpr uint32_t kAudioMixBins3d = 0x256544;
inline constexpr uint32_t kAudioCalculatePitch = 0x24D2E7;
inline constexpr uint32_t kAudioSourceGeometry = 0x2564FC;  // the voice constructor's templates
inline constexpr uint32_t kAudioSourceI3dl2 = 0x2564D0;
inline constexpr uint32_t kAudioCalculateGeometry = 0x24EA9E;
inline constexpr uint32_t kAudioCalculate3d = 0x24D9B7;
inline constexpr uint32_t kAudioNeutralHrtf = 0x268D18;
inline constexpr uint32_t kAudioHrtfLookup = 0x251ADE;
inline constexpr uint32_t kAudioHrtfDispatch = 0x26951C;
inline constexpr std::array<uint32_t, 10> kAudioFullHrtf = {
    0x24FBC1, 0x24FC0A, 0x24FD6D, 0x24FE03, 0x24FE4E,
    0x24FF5F, 0x24FFEF, 0x2500BE, 0x250160, 0x2501D9,
};

}  // namespace qilin::hit_and_run
