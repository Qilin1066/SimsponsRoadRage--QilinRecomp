#pragma once

#include <array>
#include <cstdint>

// The USA/Japan release's addresses and device offsets (game_builds.hpp's
// kHitAndRunUsa), by the names hit_and_run_build.hpp gives the PAL release's.
// The game's code is the PAL release's but for small changes, linked with an
// older XDK (5455, not 5558): each address was found from the PAL one by
// aligning the two executables' instructions (docs/multi-game.md). D3D's
// device has the same fields nearer its start: 0x414 bytes nearer up to
// 0x96C (PAL's), 0x410 from 0x970.
namespace qilin::hit_and_run_usa {

inline constexpr uint32_t kXapiVerifyMedia = 0x1257EE;
inline constexpr uint32_t kXapiStartup = 0x125C2A;
inline constexpr uint32_t kXapiStartupState = 0x35BD20;
inline constexpr uint32_t kXapiSetLastError = 0x12517D;
inline constexpr uint32_t kOutputDebugString = 0x209F9E;
inline constexpr uint32_t kCameraSetFov = 0x1526C0;
inline constexpr uint32_t kCameraApply = 0x152C70;
inline constexpr uint32_t kViewBegin = 0x12FE70;
inline constexpr uint32_t kViewEnd = 0x130090;
inline constexpr uint32_t kWorldSceneVisibility = 0x0AB7A0;
// The smoke added as a damaged car, and a gag that smokes, is drawn.
inline constexpr uint32_t kCarSmoke = 0x115B80, kGagSmoke = 0x115990;
// What the game does once a frame however short the frame is (host/game_hooks.cpp).
// The game flow's update, told the frame's milliseconds; the particles' move
// and the two calls that throw sparks; a coin drawn to the player, all coins
// drawn, and their counters to the next glint; a car's knock, its engine's
// revs, its drawing; the driver's "is it reversing" and a lens flare's fade;
// a character's move through a jump; and the four that ask whether a thing
// has come to rest.
inline constexpr uint32_t kFrameUpdate = 0x044E80, kParticlesMove = 0x1155E0, kSparks = 0x114D30, kWheelSparksReturn = 0x0FC667;
inline constexpr uint32_t kCoinPull = 0x113CD0, kCoinThrown = 0x113DF0, kCoinsDrawn = 0x113F50, kCoinPullGlint = 0x2EA314, kCoinDrawnGlint = 0x2EA31C;
inline constexpr uint32_t kCarKnock = 0x0F8EF0, kEngineRevs = 0x0F8270, kCarDrawn = 0x0EE500;
inline constexpr uint32_t kReversing = 0x01C300, kLensFlareDrawn = 0x0AECE0;
// A playing sound's volume and pitch, and its fade as it starts and stops:
// its next volume, then its service as a clip or as a stream.
inline constexpr uint32_t kFixedCameraPace = 0x038370, kFixedCameraPaceReturn = 0x03969C;
inline constexpr uint32_t kSoundVolume = 0x0D0780, kClipServiced = 0x0D1000, kStreamServiced = 0x0D1180;
// How much a car skids, as the sounds of its engine and tyres ask each frame.
inline constexpr uint32_t kSkidHeard = 0x0F8650;
// A rail camera's step along its rail towards the player (its stride at +0x344),
// the cheat that makes cars jump, and the traffic hearing the player's horn.
inline constexpr uint32_t kRailStep = 0x035E50, kCheatJump = 0x0F7D60, kTrafficEvent = 0x10EB20;
// The people on the street, one added and one taken away in turn (the turn's
// byte), and the share of what a joint is past its limit by that it loses a step.
inline constexpr uint32_t kPedestrians = 0x111EE0, kPedestriansTurn = 0x2D32AC, kJointLoss = 0x2DFB20;
// A physics body's turn made from its spin and the step's length, and the
// square of the spin below which a body that isn't turning stands still.
inline constexpr uint32_t kTurnMade = 0x1C36D0, kSpinRest = 0x2DFA2C;
inline constexpr uint32_t kJumpMove = 0x01E380;
inline constexpr uint32_t kPropRest = 0x0ABA10, kCarRest = 0x0F7ED0, kCarParked = 0x0FB070, kCarFrame = 0x0FC540;
// Where the world layer's calls of the three functions above return to.
inline constexpr uint32_t kWorldViewBeginReturn = 0x0B6F27;
inline constexpr uint32_t kWorldViewEndReturn = 0x0B7009;
inline constexpr uint32_t kWorldVisibilityReturn = 0x0B6F80;
inline constexpr uint32_t kDisplayIsWidescreen = 0x16D160;
// Optional PDDI frame throttle immediately before Swap, not a game wait.
inline constexpr uint32_t kPddiVblankReturn = 0x16D57F;
// The game flow, the loading manager and the film player's owner, as PAL's.
inline constexpr uint32_t kGameFlow = 0x2E4D50, kLoadingManager = 0x2E4FAC, kPresentation = 0x2E5988;

inline constexpr uint32_t kBinkMmxProbe = 0x1FA8B0;
inline constexpr uint32_t kBinkHasMmx = 0x2E1010;
inline constexpr uint32_t kBinkUseMmx = 0x35BD30;

inline constexpr uint32_t kXMountMuA = 0x2694A5;
inline constexpr uint32_t kXUnmountMu = 0x2695D7;

inline constexpr uint32_t kXgSwizzleRect = 0x24AE2B;
inline constexpr uint32_t kXgSwizzleBox = 0x24B57C;

inline constexpr uint32_t kD3dGetAdapterModeCount = 0x22EAE0;
inline constexpr uint32_t kD3dGetDeviceCaps = 0x22EAF0;
inline constexpr uint32_t kD3dDeviceGetDeviceCaps = 0x225320;
inline constexpr uint32_t kD3dCheckDeviceFormat = 0x22EB20;
inline constexpr uint32_t kD3dSetPushBufferSize = 0x22EBA0;
inline constexpr uint32_t kD3dCreateDevice = 0x22EBC0;
inline constexpr uint32_t kD3dDeviceRelease = 0x225660;
inline constexpr uint32_t kD3dDeviceReset = 0x2258A0;
inline constexpr uint32_t kD3dDeviceShutdown = 0x225170;
inline constexpr uint32_t kD3dFreeFrameBuffers = 0x2245E0;
inline constexpr uint32_t kD3dSetTile = 0x2269E0;
inline constexpr uint32_t kD3dMakeSpace = 0x2228F0;
inline constexpr uint32_t kD3dMakeRequestedSpace = 0x222770;
inline constexpr uint32_t kD3dBlockOnResource = 0x222970;
inline constexpr uint32_t kD3dClear = 0x22A770;
inline constexpr uint32_t kD3dSwap = 0x22F6D0;
inline constexpr uint32_t kD3dKickOffAndWait = 0x222950;
inline constexpr uint32_t kD3dBlockUntilIdle = 0x2256A0;
inline constexpr uint32_t kD3dBlockUntilVerticalBlank = 0x225740;
inline constexpr uint32_t kD3dBeginVisibilityTest = 0x2268E0;
inline constexpr uint32_t kD3dEndVisibilityTest = 0x226980;
inline constexpr uint32_t kD3dGetVisibilityTestResult = 0x2256B0;
inline constexpr uint32_t kD3dDrawVertices = 0x221CA0;
inline constexpr uint32_t kD3dCopyRects = 0x225C20;
inline constexpr uint32_t kD3dDrawIndexed = 0x221D40;
inline constexpr uint32_t kD3dBegin = 0x222090;
inline constexpr uint32_t kD3dEnd = 0x2220D0;
inline constexpr uint32_t kD3dSetVertexData2f = 0x221FA0;
inline constexpr uint32_t kD3dSetVertexData4f = 0x221FE0;
inline constexpr uint32_t kD3dSetVertexData4ub = 0x222040;
inline constexpr uint32_t kD3dVertexBufferLock = 0x22D2F0;
inline constexpr uint32_t kD3dPaletteLock = 0x22D3A0;

inline constexpr uint32_t kD3dDeviceStorage = 0x232C70;
inline constexpr uint32_t kD3dGlobalDevice = 0x232C68;
inline constexpr uint32_t kD3dDeviceRefs = 0x233190;
inline constexpr uint32_t kD3dPushBufferSize = 0x234CF4;
inline constexpr uint32_t kD3dKickoffSize = 0x234CF0;
inline constexpr uint32_t kD3dDirtyFlags = 0x2327C8;
inline constexpr uint32_t kD3dFixedFunctionShader = 0x234EE8;
inline constexpr uint32_t kD3dInitialMethods = 0x224410;
inline constexpr uint32_t kD3dInitFrameBuffers = 0x224710;
inline constexpr uint32_t kD3dDefaultState = 0x224510;
inline constexpr uint32_t kD3dSetVertexShader = 0x2288A0;
inline constexpr uint32_t kD3dSetRenderTarget = 0x225950;
inline constexpr uint32_t kD3dGetGammaRamp = 0x225410;
inline constexpr uint32_t kD3dSetGammaRamp = 0x225380;
inline constexpr uint32_t kD3dGetRenderTarget = 0x225F50;
inline constexpr uint32_t kD3dGetDepthStencilSurface2 = 0x225F70;
inline constexpr uint32_t kD3dSurfaceGetDesc = 0x22AC80;
inline constexpr uint32_t kD3dCreateImageSurface = 0x22ABF0;
inline constexpr uint32_t kD3dCreateTexture = 0x22F880;
inline constexpr uint32_t kD3dTextureGetLevelDesc = 0x22F930;
inline constexpr uint32_t kD3dVolumeTextureGetLevelDesc = 0x22F9C0;
inline constexpr uint32_t kD3dResourceRelease = 0x227210;
inline constexpr uint32_t kD3dResourceReleaseInternal = 0x2272F0;
inline constexpr uint32_t kD3dSetVerticalBlankCallback = 0x225720;
inline constexpr uint32_t kPddiVerticalBlankCallback = 0x16CFF0;

inline constexpr uint32_t kD3dPrivateDataList = 0x234D0C;
// Returns from destroy, Lock2D and Lock3D into the resource functions.
inline constexpr uint32_t kD3dDestroyReturn = 0x2270D2;
inline constexpr uint32_t kD3dLock2dReturn = 0x22B476;
inline constexpr uint32_t kD3dLock3dReturn = 0x22B51A;

inline constexpr uint32_t kD3dStreams = 0x234D10;
inline constexpr uint32_t kD3dTextureStates = 0x2327D0;
inline constexpr uint32_t kD3dRenderStates = 0x2329D0;
inline constexpr uint32_t kD3dVertexConstantShadow = 0x231BB0;
inline constexpr uint32_t kD3dPassthroughNoFog = 0x230EE0;
inline constexpr uint32_t kD3dPassthroughOrtho = 0x230E30;
inline constexpr uint32_t kD3dPassthroughPerspective = 0x230D70;
inline constexpr uint32_t kD3dFogFlat = 0x230A08;
inline constexpr uint32_t kD3dFogExp = 0x2833CC;
inline constexpr uint32_t kD3dFogExp2 = 0x2833C8;

// CDevice offsets read or written during renderer startup.
inline constexpr uint32_t kD3dRefsOffset = 0x520;
inline constexpr uint32_t kD3dVertexShaderOffset = 0x37C;
inline constexpr uint32_t kD3dFrameBufferCountOffset = 0x15F0;
inline constexpr uint32_t kD3dFrameBuffersOffset = 0x15F4;
inline constexpr uint32_t kD3dAutoDepthOffset = 0x1600;
inline constexpr uint32_t kD3dGammaRampsOffset = 0x19E4;
inline constexpr uint32_t kD3dGammaPendingOffset = 0x1FE4;
inline constexpr uint32_t kD3dGammaCurrentOffset = 0x1FEC;
inline constexpr uint32_t kD3dRenderTargetOffset = 0x15E4;
inline constexpr uint32_t kD3dRenderDepthOffset = 0x15E8;
inline constexpr uint32_t kD3dViewportOffset = 0xAC0;
inline constexpr uint32_t kD3dSwapCountOffset = 0x2058;
inline constexpr uint32_t kD3dVBlankCallbackOffset = 0x1998;
inline constexpr uint32_t kD3dVBlankEventOffset = 0x199C;
inline constexpr uint32_t kD3dInitialDirtyMask = 0xFF7F7F;

// Device extent and embedded display fields checked by stock shutdown.
inline constexpr uint32_t kD3dDeviceBytes = 0x2080;
inline constexpr uint32_t kD3dDisplayApertureOffset = 0x1808;
inline constexpr uint32_t kD3dDisplayPending0Offset = 0x197C;
inline constexpr uint32_t kD3dDisplayPending1Offset = 0x1988;

// CDevice fields used by the draw path.
inline constexpr uint32_t kD3dPixelShaderOffset = 0x36C;
inline constexpr uint32_t kD3dEnabledLightsOffset = 0x394;
inline constexpr uint32_t kD3dWScaleOffset = 0x52C;
inline constexpr uint32_t kD3dZScaleOffset = 0x530;
inline constexpr uint32_t kD3dSampleScaleOffset = 0x544;
inline constexpr uint32_t kD3dTransformsOffset = 0x840;
inline constexpr uint32_t kD3dScreenOffset = 0xAD8;
inline constexpr uint32_t kD3dMaterialOffset = 0xAE0;
inline constexpr uint32_t kD3dBackMaterialOffset = 0xB24;
inline constexpr uint32_t kD3dTexturesOffset = 0xB68;
inline constexpr uint32_t kD3dPalettesOffset = 0xB78;
inline constexpr uint32_t kD3dVertexProgramOffset = 0xC88;
// The guest push buffer being recorded and the bytes already in it.
inline constexpr uint32_t kD3dGuestPushBufferOffset = 0x34C;
inline constexpr uint32_t kD3dGuestPushBytesOffset = 0x350;

inline constexpr uint32_t kXppGamepad = 0x267ED4;
inline constexpr uint32_t kXInitDevicesJump = 0x268F5C;  // jump to the public entry
inline constexpr uint32_t kXInitDevices = 0x268393;
inline constexpr uint32_t kXGetDevices = 0x268F61;
inline constexpr uint32_t kXGetDeviceChanges = 0x268F83;
inline constexpr uint32_t kXInputOpen = 0x268E32;
inline constexpr uint32_t kXInputClose = 0x268E88;
inline constexpr uint32_t kXInputGetState = 0x268E94;
inline constexpr uint32_t kXInputSetState = 0x268F07;

// DirectSound's functions the host replaces.
inline constexpr uint32_t kAudioCreate = 0x24E00F;
inline constexpr uint32_t kAudioAddRef = 0x24BA51;
inline constexpr uint32_t kAudioRelease = 0x24BA67;
inline constexpr uint32_t kAudioDownloadEffectsImage = 0x24C5BB;
inline constexpr uint32_t kAudioSetI3dl2Listener = 0x24DE49;
inline constexpr uint32_t kAudioCommitDeferredSettings = 0x24D89E;
inline constexpr uint32_t kAudioSetDistanceFactor = 0x24DD29;
inline constexpr uint32_t kAudioSetDopplerFactor = 0x24DD4D;
inline constexpr uint32_t kAudioSetRolloffFactor = 0x24DDF0;
inline constexpr uint32_t kAudioSetOrientation = 0x24DD71;
inline constexpr uint32_t kAudioSetPosition = 0x24DDBB;
inline constexpr uint32_t kAudioSetVelocity = 0x24DE14;
inline constexpr uint32_t kAudioUseFullHrtf = 0x24BAAE;
inline constexpr uint32_t kAudioDoWork = 0x24C6FA;
inline constexpr uint32_t kAudioCreateSoundBuffer = 0x24DD05;
inline constexpr uint32_t kAudioBufferAddRef = 0x24BA82;
inline constexpr uint32_t kAudioBufferRelease = 0x24BA98;
inline constexpr uint32_t kAudioBufferSetData = 0x24D4CB;
inline constexpr uint32_t kAudioBufferSetVolume = 0x24C5E2;
inline constexpr uint32_t kAudioBufferSetHeadroom = 0x24C5FE;
inline constexpr uint32_t kAudioBufferSetMixBins = 0x24CF00;
inline constexpr uint32_t kAudioBufferSetMixBinVolumes = 0x24C61A;
inline constexpr uint32_t kAudioBufferSetAllParameters = 0x24CF1C;
inline constexpr uint32_t kAudioBufferSetPosition = 0x24CF3C;
inline constexpr uint32_t kAudioBufferSetRolloffCurve = 0x24CF71;
inline constexpr uint32_t kAudioBufferSetI3dl2Source = 0x24CF95;
inline constexpr uint32_t kAudioBufferSetFrequency = 0x24CEE4;
inline constexpr uint32_t kAudioBufferPlay = 0x24C636;
inline constexpr uint32_t kAudioBufferStop = 0x24C65A;
inline constexpr uint32_t kAudioBufferGetStatus = 0x24C672;
inline constexpr uint32_t kAudioBufferGetCurrentPosition = 0x24C68E;
inline constexpr uint32_t kAudioBufferSetCurrentPosition = 0x24C6AE;
inline constexpr uint32_t kAudioBufferLock = 0x24C6CA;
inline constexpr uint32_t kAudioBufferUnlock = 0x24BA7D;

// DirectSound's own data and the functions the host calls.
inline constexpr uint32_t kAudioDefaultMixBins = 0x254BB4;
inline constexpr uint32_t kAudioMixBins3d = 0x254D14;
inline constexpr uint32_t kAudioCalculatePitch = 0x24BACD;
inline constexpr uint32_t kAudioSourceGeometry = 0x254CCC;  // the voice constructor's templates
inline constexpr uint32_t kAudioSourceI3dl2 = 0x254CA0;
inline constexpr uint32_t kAudioCalculateGeometry = 0x24D28B;
inline constexpr uint32_t kAudioCalculate3d = 0x24C19D;
inline constexpr uint32_t kAudioNeutralHrtf = 0x2674E8;
inline constexpr uint32_t kAudioHrtfLookup = 0x2502BC;
inline constexpr uint32_t kAudioHrtfDispatch = 0x267CEC;
inline constexpr std::array<uint32_t, 10> kAudioFullHrtf = {
    0x24E397, 0x24E3E0, 0x24E543, 0x24E5D9, 0x24E624,
    0x24E735, 0x24E7C5, 0x24E894, 0x24E936, 0x24E9AF,
};

}  // namespace qilin::hit_and_run_usa
