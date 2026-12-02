# Changelog

All notable changes to this project are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/). While the recompiler is being built, a minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. 1.0.0 will be the first build that plays the game. Past entries are never rewritten.

## [Unreleased]

### Added
- The settings' sound device (`[sound] device`, "Sound device" in the settings menu), from Ghoulies; a device that fails or goes away is retried each second.
- `QILIN_DUMP_SHOWN=WxH` dumps frames through the settings' SMAA and FSR, so both can be checked headless.
- **The game plays**: it boots through the Bink movies, the title screen and the front end's menus into a race, with pictures and sound (`docs/runtime.md` has a press script that reaches a race headless).
- **Direct3D** ported to this game's D3D8 (XDK 4034): state setters, resources and the device's set-up lifted from the game's own library; the device, draws, clears, copies, Swap and the GPU waits native. CopyRects into the game's multisampled (quincunx) frame buffers, packed normals, lights on vertices without normals.
- **Widescreen**: Hor+ by widening the cameras' field of view at SetFOV (projection and culling together); the race HUD and the front end keep their composition at wide shapes.
- Kernel: FileFsVolumeInformation; MmFreeContiguousMemory through the kernel windows; the scheduler gives the Xbox's priority boost when a wait is satisfied (loading had run one read per quantum).
- The game's clock (time-stamp counter and tick count) stands still under the settings menu; `--dump-every N` writes every Nth frame.
- **The analysis of this game's executable** (`docs/xbe-analysis.md`, `docs/code-analysis.md`): `.text` mapped into eight regions with evidence (the game, XAPI, Radical's libraries, the C runtime, Pure3D's Direct3D layer, the exception-handling funclets, the static initializers); Bink and XGraphics lifted by reach. The C runtime's hand-written assembly is recorded as conventions; OutputDebugStringA, Bink's MMX probe and Pure3D's debug break are native. Every function lifts (12,181), with no unknown byte in a lifted region and every jump table in lifted code proven.
- The lifter handles `bt`/`bts`/`btr`/`btc` (the C runtime's `strpbrk`); function discovery finds one- and two-instruction functions in vtables and treats `int3; ret` debug breaks as function entries.
- `qilin identify` recognises EA-019, built 27 October 2001, and asks for the `art`, `movies` and `sound` folders.
- Kernel: the performance counter, system memory, ANSI-to-Unicode strings and the return to the dashboard, as this game's XAPI 4034 reaches them. Start-up runs through XAPI to the game's first Direct3D call (`docs/runtime.md`).
- The controller library checked against XDK 4034 (the game's `XInitDevices` jump at `0x1B0F7C`).
- The settings' language sets the game's own language index (on the US disc only the loading screen's caption differs).
- **Sound**: DirectSound replaced natively for this game's DSOUND 3936 (mix-bin masks, its cursors, `Lock` and defaults); its 3D calculation, HRTF lookup and `XAudioCalculatePitch` are lifted from the game. The crosstalk bins go to this build's speakers (6 left front, 7 left back, 8 right front, 9 right back). `docs/audio.md` describes the game's sound.
- The WAV capture reports failures, writes past 2 GB and stops at 4 GB (from Ghoulies).

### Changed
- **Faster**: the common cases of the x87's `fadd`/`fsub`/`fmul`/`fdiv`/`fsqrt` are inline, and sine/cosine remember their slow path's results (same bits, less time); the lifter keeps the x87 register stack in locals wherever its depth is known at lift time (2,531 of 2,543 functions) and stores and loads only the registers each call needs. The race costs 9.6% fewer cycles a frame on the game thread (22% on the runtime side alone before the other round-3 changes); AArch64 code for the x87-heavy files is 15% smaller. Frames and the differential test are unchanged (`docs/recompiler-core.md`, "Speed").
- The game's GetTickCount reads an up-to-date millisecond, so its frame steps are even at high frame rates; `QILIN_FPS` shows the spread of those steps.
- Read-only data sections (`.rdata`, `DOLBY`) are mapped read-only, so a write there stops the run instead of putting memory out of step with the constants folded at lift time.
- `SetRenderState_EdgeAntiAlias` and `_CIfmod` are lifted, no longer native; the runtime's indirect calls use the generated hash table.
- Function discovery: declared entry points (start-up roots, lifted library functions) are always functions, and `qilin lift` fails loudly on one that is really a label; pointer tables into unaligned library code (fmod's `_trandisp`) seed functions and secondary entries.
- The lifter sends indirect calls through a generated hash table (`gen::dispatch`, about 1.3 probes a lookup) instead of a binary search, and replaces x87 operands in read-only sections by their values at lift time (5,023 operands; AArch64 code 1.4% smaller).
- The differential test derives its settings from `gen/conventions.json` (`tools/difftest/settings.py`) and runs on Windows with zig; `verify_decoder.py` runs on Windows (all 494,978 reachable instructions agree with LLVM).
- `QILIN_MSVC_MP` caps how many lifted files MSVC compiles at once (default 6).

### Fixed
- A texture stage with no texture passes the current colour through, as the original's flush does: the front end's sky and the drivers in their cars were black.
- The race's map keeps its shape at wide pictures.

## [0.1.0] - 2026-12-01

### Added
- The project, seeded from BarbieWildHorseRescue--QilinRecomp 0.17.1 (the newest original-Xbox sister, itself from GBTGhoulies--QilinRecomp): the recompiler (`qilin`: XISO, XBE, function discovery, the x86 lifter), the runtime (kernel, scheduler, the Vulkan 1.3 renderer, the mixer, SDL3 platform layer, the F1 settings menu), the player kit and its launcher, the tests and CI. Renamed for The Simpsons: Road Rage; nothing about the other game is kept: `recomp/src/game.hpp`'s tables, the code regions, the game's hooks and native functions are empty, and the native Direct3D and DirectSound still carry the other game's XDK internals until they are ported to this build (XDK 4034; DirectSound 3936).
- The supported build recorded: the USA release (EA-019, title ID 45410013, built 2001-10-27), SHA-256 `ffd49eb8…9410`.
- `xdk_symbols.inc` (315 XDK functions named by XbSymbolDatabase) and `xdk_ret_bytes.inc` (271) generated from this game's `default.xbe`.
- The documents, scripts, player kit, CI and `.recomp.json` describe this game (Radical Entertainment / Electronic Arts / Fox Interactive, 2001) and this project's state: early, the game not yet running, no download released. Barbie's validation record is gone.
