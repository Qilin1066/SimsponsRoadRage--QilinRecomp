# The runtime

What runs beside the lifted code. The design is the sister projects' (GBTGhoulies--QilinRecomp's `docs/runtime.md` is the long record: the scheduler's rules, the heap, the file system, each kernel function's behaviour and how it was checked; BarbieWildHorseRescue--QilinRecomp's is the one this was seeded from); this file says what is here, what was changed for this game, and what is still open.

## What is here
| Part | Files | State |
|---|---|---|
| The replacement registry: native functions at guest addresses; anything lifted code calls that has none stops the runtime, named, with its caller | `host/host.*`, `call_guest.cpp` | as the sisters' |
| Guest RAM: one shared-memory object mapped at 0 and at the kernel's two windows onto it, in a 4 GB reservation, and its first 64 KB again at 4 GB, where a register + displacement that wraps on the x86 lands (so it reaches the same bytes); lifted code accesses it unchecked, and a fault names the guest address (`-DQILIN_CHECKED_MEMORY=ON` bounds-checks every access instead, for bring-up) | `host/guest_ram.cpp` | as the sisters' |
| The kernel: memory (virtual, contiguous, system, pool), critical sections, timers and DPCs, the performance counter, console settings, sections loaded on demand, strings, SHA-1 and HMAC, the return to the dashboard | `host/kernel.cpp`, `kernel_crypto.cpp` | the sisters' exports and the ones this game added (below); anything else it calls stops the runtime, named |
| The scheduler: guest threads on host threads with the Xbox's single-processor rules, waits, events, mutants, DPCs | `host/sched.*` | as the sisters' |
| The I/O manager: `\Device\CdRom0` over the extracted disc (read-only, names matched without regard to case), the hard disk's partitions as folders of the data folder, symbolic links | `host/kernel_io.cpp` | as the sisters' |
| The controller library (XPP) | `host/xinput.cpp` | the sisters', checked against this game's XDK 4034 build (below) |
| The game's own native functions and hooks | `host/game_native.cpp`, `host/game_hooks.cpp` | this game's (below) |
| `qilin_run` | `host/run.cpp` | calls the XBE's lifted entry point (below) |
| The renderer, the audio engine, the window, input, sound output, the settings menu (`roadrage.ini` in `%LOCALAPPDATA%\qilin\roadrage` on Windows, the platform's per-user data folder elsewhere) | `gfx/`, `audio/`, `platform/`, `ui/` | the sisters', with this game's name |

Direct3D (`host/d3d.cpp`, `docs/graphics.md`) and DirectSound (`host/dsound.cpp`, `docs/audio.md`) are being ported to this game's XDK 4034 / DirectSound 3936.

## `qilin_run` starts at the entry point
`qilin_run` does only what the console's kernel does before a title runs (RAM with the image in it, the sections not marked preload held back for `XeLoadSection`, the thunk table, the first thread with its stack, TLS block and information block) and then calls the XBE's **entry point** (`0x9836F`, XAPI's `mainCRTStartup`), lifted like the rest of the code. XAPI's start-up creates the title's main thread (`mainXapiStartup`, `0x98300`: `XapiInitProcess`, the C runtime's initialisers, then the game's `main` at `0x146C0`) through `PsCreateSystemThreadEx`, which the scheduler provides, so no address of the game is needed to start it. The entry point's own thread then gives the processor up for good, waking every 10 ms for the host's housekeeping (it is the host's first thread, the one a window's events belong to on macOS). `QILIN_EXIT_AFTER_ENTRY=1` ends the process when the entry point returns, for the test programs.

Every section of this XBE is preloaded except `$$XTIMAGE` and `$$XSIMAGE` (the title and save images), which stay held back for `XeLoadSection`.

Threads created through `PsCreateSystemThreadEx` release their guest stack and TLS reservation after their guest routine returns or an explicit `PsTerminateSystemThread` unwinds it. The scheduler then signals the retained thread object; existing handles remain valid for waits and closing. This cleanup is shared by the five game profiles.

A thread also tracks the mutexes it owns. On exit it drops all recursion levels, clears ownership, and marks each mutex abandoned before reevaluating waits. The first waiter acquires the mutex and receives `STATUS_ABANDONED_WAIT_0` plus its wait index; later acquisitions proceed normally after release. Initial ownership through `NtCreateMutant` follows the same path.

`NtSetEvent` and `NtReleaseMutant` validate the handle's dispatcher type before changing state or writing a previous count. Event and mutant creation return `STATUS_NO_MEMORY` without changing the output handle or registering a name when pool allocation fails; a later retry can create that name normally.

It reads an extracted disc (a folder, or the `default.xbe` in one). Given a disc image it says to extract it first (`qilin extract`).

## The kernel imports
The game imports 120 kernel exports. Against what the runtime had from the sisters, these were added because the game's own code or XAPI reaches them (each caller read before it was written):

| Export | Who calls it | What the runtime does |
|---|---|---|
| `KeQueryPerformanceCounter`, `KeQueryPerformanceFrequency` | XAPI's `QueryPerformanceCounter`/`Frequency` (`0x977FB`, `0x97810`), from the game's timers (`0x116220` on) and Bink | the ACPI timer's 3.375 MHz, from the time-stamp counter (so time under the settings menu is taken off, and with virtual time each read costs a little) |
| `MmAllocateSystemMemory`, `MmFreeSystemMemory` | XAPI's `CopyFileEx` (`0x98725`; the game's `CopyFile` call at `0x11B7E3`): its 64 KB buffer | physical pages, as contiguous memory |
| `RtlAnsiStringToUnicodeString` | XAPI's `MultiByteToWideChar` (`0x981B9`), from the game's text code (`0x93EE0`) | Latin-1 to UTF-16; too short a buffer gets `STATUS_BUFFER_OVERFLOW` |
| `NtQueryVolumeInformationFile`, class 1 (`FileFsVolumeInformation`) | XAPI's `GetVolumeInformation` (`0x97919`), from the game's file thread (`0x11B070`) for its drive's label, and `GetFileInformationByHandle` (`0x97683`) for the serial number | no label (neither the disc nor a FATX volume has one), creation time 0, the serial number a partition's FATX volume ID (0 for the disc) |
| `NtQueryInformationFile`, class 6 (`FileInternalInformation`) | `GetFileInformationByHandle` (`0x97683`), when the file thread opens a file it keeps in its cache on the utility drive (`Z:
adcache0R1G`, `0x11B6BA`, `0x11B707`); found by reading (code-analysis.md, "What lifted code can reach") | a number for the file, the same every run: a hash of its device and its name there; the game compares only the times |
| `HalReturnToFirmware` | `XLaunchNewImage` (`0x95E57`), from `XapiBootToDash` and the game's own launch of the dashboard (`0x92E90`) | the run ends, cleanly: there is nothing to restart into |

The rest the runtime doesn't provide belong to the hardware libraries the runtime replaces (Direct3D: `Av*`, `MmClaimGpuInstanceMemory`, `HalReadWritePCISpace`, `DbgPrint` through `0x9C1EC`, `MmQueryAllocationSize`; DirectSound: `KeSynchronizeExecution`, `MmGetPhysicalAddress`, `MmLockUnlockBufferPages`; both and XPP: `HalGetInterruptVector`, `KeInitializeInterrupt`, `KeConnectInterrupt`, `KeDisconnectInterrupt`; XPP's USB stack: `Io*` device and packet calls, `IofCompleteRequest`, `MmLockUnlockPhysicalPage`, `KeQueryInterruptTime`, `HalIsResetOrShutdownPending`, `ExAllocatePool`) or are unreachable: `HalInitiateShutdown` (the auto power-down DPC at `0x9C150`, armed only when the console's misc-flags setting asks, which it doesn't here), `RtlUnwind` (exception dispatch, which never happens: a fault stops the runtime). Calling any of them stops the runtime, named; code-analysis.md ("What lifted code can reach") shows for each that no lifted code calls it, and for the information classes and control codes the runtime does provide, which ones lifted code passes. The data exports (`LaunchDataPage`, `XboxHDKey`, the signature keys, `HalBootSMCVideoMode`, `XboxHardwareInfo`, `ExEventObjectType`) are zeroed 256-byte objects, `KeTickCount` the scheduler's millisecond count and `HalDiskCachePartitionCount` 3.

## The controller library
XbSymbolDatabase finds XPP's functions by signature and files them under XAPILIB, so `xdk_symbols.inc` names them all (in the XPP section `0x1B0160`): `XInitDevices` `0x1B0447`, `XGetDevices` `0x1B0F81`, `XGetDeviceChanges` `0x1B0FA3`, `XInputOpen` `0x1B6837`, `XInputClose` `0x1B68AC`, `XInputGetState` `0x1B68B8`, `XInputSetState` `0x1B6929`, `XMountMUA` `0x1B1463`, `XUnmountMU` `0x1B1572`, `g_DeviceType_Gamepad` `0x1B021C`, `g_DeviceType_MU` `0x1B0180`. Each one's `ret n` matches the argument bytes `xinput.cpp` pops. The game reaches `XInitDevices` through the library's jump at `0x1B0F7C` (from `0x11779B`), registered too. XDK 4034's `XINPUT_STATE` and `XINPUT_FEEDBACK` are laid out as the later XDKs' (`XInputSetState` writes the report header at +0x40, the motors at +0x42).

The game's input code: `0x117530`, each frame, asks `XGetDevices` which ports hold a gamepad and opens new ones (slot 0, no polling parameters); `0x117010` reads a port and sends rumble without an event, after its last request has left `ERROR_IO_PENDING` (the runtime completes it at once). Its save code (`0x4D1E0`, `0x765C0`, `0x7D4C0`, `0x94EB0`) asks about memory units: none is ever plugged in, so saves go to the hard disk.

Road Rage's supported save target for the 1.0 milestone is the emulated hard disk. Saves use `partition1/UDATA/45410013` under the game's data folder. Memory-unit slots report no device, and mounting one returns the empty-slot error. Memory-unit folder emulation remains a future feature.

The local regression manifest in `tools/regression/routes.json` also includes `roadrage-sunday-bart-evergreen`. Its virtual-time script selects Sunday Drive, chooses Bart, and drives in Evergreen Terrace through frame 4,200. The route completed with zero clock warnings. Entertainment District starts locked on a fresh hard disk.

`tools/regression/roadrage-head-to-head-routes.json` scripts both controller ports into a fresh-disk Head to Head race with Homer and Marge in Evergreen Terrace. Both cars move on separate paths through frame 4,950 with zero clock warnings, and the final split-screen image matched an independent run. The script uses no RAM poke. A completed round and its results remain open.

`tools/regression/roadrage-unlocked-routes.json` provides separate debug fixtures for Entertainment District, Springfield Dam, Nuclear Power Plant, Downtown, and Springfield Mountains. They set the neighborhood count in isolated guest RAM, using the same field as the game's original all-unlock branch, and drive Bart through frame 4,200 with zero clock warnings. Each fixture has a `debug_poke` property, which the regression runner records in its baseline alongside the controller script. Normal unlock progression remains a separate verification task.

## Saves and the data folder

The script in `tools/regression/roadrage-save-route.json` verifies the original save and load menus across two native processes. The first phase uses a private hard disk and sets the neighborhood count to two as a coverage fixture, lets the race expire, and saves `A` through the ratings, progress, hard-disk, and name-entry screens. It reaches `Save Successful` by frame 11,300. The reload phase clears `QILIN_POKE`, selects the saved `A` entry, and drives in the restored Entertainment District through frame 4,800. Both phases completed with zero clock warnings, and the 512-byte `A.SAV` stayed identical through reload. This covers save persistence; earning the unlock through normal play remains open.

The game saves through XAPI's save-game functions, lifted: `\Device\Harddisk0\Partition1\UDATA\45410013\...` (`SaveMeta.xbx`, `SaveImage.xbx`, the save itself, signed with `XCalculateSignature*` over the zeroed `XboxHDKey`) lands in `Partition1` of the data folder. It also looks for user soundtracks (`TDATA\FFFE0000\MUSIC\ST.DB`), which aren't there. The data folder is `--data-dir`, or `%LOCALAPPDATA%\qilin\roadrage` (Windows; the platform's per-user data folder elsewhere), which also holds `roadrage.ini` and the Vulkan pipeline cache. Before a file of `Partition1` is overwritten, truncated, resized or deleted, its last five versions are kept in the data folder's `save-history/partition1/<path>/1.bin` (newest) to `5.bin`; a version that can't be kept refuses the change (the save fails, as on a full disk, rather than losing the old one). `roadrage.ini`, the pipeline cache and those copies are replaced whole through a synced temporary (`platform/file_store.cpp`). Guest names never reach outside their device: `..`, host separators, drive specs (`C:x`), NUL and, on Windows, device names (`NUL`, `COM1`) are refused.

## The game's language
The game never reads the console's language: it calls neither `XGetLanguage` nor `ExQueryNonVolatileSetting` for it. Its own language is an index at `0x2079EC` (the game-state object `0x207918`, +0xD4) into its letters e, u, g, f, s, i, j (`0x9247C`); `0x14C40` resets it to 0 (e) with the rest of the game's settings, and `0x15170` loads it from a save. On this disc it picks only the loading screen's caption (`loading.rcf`'s `loadtxt<letter>.png`, present for e, f, g, i and s); the menus' text is drawn in English and the voices (`sound\dialog\english`) are English only. The front end has a language screen (`Language.scr`, flags for the five) that the US build doesn't show.

The settings menu's language (English, Deutsch, Français, Español, Italiano: the console's XC_LANGUAGE in `roadrage.ini`) goes into `0x2079EC` after both functions (`host/game_hooks.cpp`), so it holds over a saved choice. This needs `0x14C40` and `0x15170` marked `after_return` in `game.hpp`'s conventions. Checked on this disc: with French (4) the loading screen before a race reads "Le loading..." (`loadtxtf.png`), at frame 2600 of the race script.

## The scheduler's priority boost
As in the console's kernel, a thread whose wait is satisfied runs at its base priority plus the signaller's increment, up to 15: `KeSetEvent`'s argument, 1 for `NtSetEvent` (EVENT_INCREMENT) and `NtReleaseMutant`, 1 for a critical section handed over and an I/O's completion event, 0 for timers, timeouts and threads ending. Each quantum the boosted thread ends running takes one step off, down to its base. Without it this game's loading crawled: its loader (`0x11CB90`) wakes the file thread (`0x11BCB0`) for each read with `NtSetEvent` and then polls for the result without waiting (`0x115F30`), so at equal priorities the file thread ran only when the poller's 20 ms quantum ended, one read a quantum; boosted, it runs at once, as on the console.

## The C runtime's fmod
`_CIfmod` (`0x12B16A`, the game's only use of the C runtime's x87 dispatcher, `0x130C18`, from `0xC6277` and `0xC62A4`) is lifted: the dispatcher reaches the computation and the domain errors through fmod's table (`0x1FE128`), whose entries aren't 16-byte aligned, and function discovery seeds them from it (`docs/recompiler-core.md`). Until it did, the runtime computed it natively.

## Read-only data
The XBE's preloaded sections that are neither writable nor code (`.rdata`, after the kernel thunks in it are filled, and `DOLBY`) are mapped read-only at address 0 (`host::protect_guest_pages`, whole host pages only, so on a host with 16 KB pages a page shared with a writable neighbour stays writable). They are exactly what `qilin lift` reads x87 constants from at lift time and folds into the code (`lifter.cpp`, `read_only`), so a write there would leave the lifted code out of step with memory. The console has no such protection; if the game ever writes there, the run stops at the write, naming the address. The kernel's windows onto RAM (`0x80000000`, `0xF0000000`) stay writable: only D3D's and DirectSound's data are reached through them. The wrap view at 4 GB (RAM's first 64 KB) is protected with the pages at 0 it shows, so a wrapped write faults as the direct one does; such a stop names the wrapped address and says `register + displacement past 4 GB`.

## The game's clock under the settings menu
While the settings menu is open the game stands still, and so does its clock (`host::game_clock_pause`, `tsc.cpp`): the time-stamp counter (`rdtsc`, `QueryPerformanceCounter`) and `KeTickCount` (`GetTickCount`, by which the game times its frames: `docs/graphics.md`, The frame clock) leave the menu's time out. When it closes the game carries on where it stopped, with nothing to catch up on. Waits and timers keep the host's time.

## Virtual time (`--virtual-time`)
Everything in the runtime that reads time reads one clock (`host/clock.*`): the scheduler's waits, timeouts, timers and quantum, `KeTickCount`, `KeQuerySystemTime`, `KeStallExecutionProcessor`, the time-stamp counter behind `rdtsc` and the performance counter, the display's vblanks, DirectSound's play position, and the host's housekeeping hooks. With `--virtual-time` the clock moves only as the guest does (to the earliest wake-up when every thread waits, and by a fixed cost per preemption point, `rdtsc` and performance-counter read), so two runs with the same presses take the same course. No sound device is opened then; `--dump-audio` still writes.

## The cost of the hot paths (round 10)

Measured with the sampling profiler over the race script's race (`--virtual-time`, frames 3300-4200, a warm pipeline cache), three runs of v0.2.4 against two of the change, interleaved; each change leaves the race's frames 300-4200 (every 300th) and its `--dump-audio` byte-identical to v0.2.4's. The game thread's cycles over the window fell from a median of 15.5 G to 14.1 G.

- A draw copied all 192 vertex constants (3 KB) from D3D's shadow into the draw. It now copies only the runs the draw's program reads, worked out once a program as the renderer works out what it compares; the rest keep an earlier draw's values, which neither the renderer nor the shader reads (`QILIN_TRACE_DRAWS` copies them all). The C runtime's `memcpy`/`memcmp` fell from 5.4% of the game thread to 3.2-3.7%.
- The render states are read once a draw into a local table: about 100 loads through a lambda MSVC didn't inline (1.2% to 0.1%).
- An indexed draw's bounds are found in 16-bit lanes, which Clang and GCC vectorise (eight indices to an instruction on AArch64); a float attribute run copies each vertex with its size known at compile time rather than through a `memcpy` call per vertex.
- `NtReadFile` asked the host for the file's size (a directory check, then the size) before every read; on the disc, which can't change, it asks at a handle's first read and keeps it.

Looked at and left: a word-wise compare in place of `memcmp` for the per-draw texture-stage and vertex-run checks was twice as slow as MSVC's `memcmp` (9.5 ns against 19 ns for 256 bytes). In a real-time run the game thread's time in `NtYieldExecution`/`KeDelayExecutionThread(0)` (17% of its samples) is its own loop at `0xBA0B0` handing the processor to other guest threads, not work.

## Debugging aids
`QILIN_TRACE_HLE=1` logs every native call with its caller, arguments and result. `--dump-frames DIR --dump-every N` writes every Nth frame only (a long run's pictures without filling the disk). `QILIN_DUMP_SHOWN=WIDTHxHEIGHT` makes the dumped frames the picture as it would be shown at that size, through the settings' SMAA and FSR 1 (which otherwise only a window's presentation runs), so both can be checked headless. `QILIN_DUMP_RAM=frame,file` writes all of guest memory at that frame; `QILIN_POKE=frame:addr=value[,addr=value…]` (hexadecimal, 32-bit words) writes guest memory once at that frame. `QILIN_CAPTURE=N` starts an F9 capture at swap N (the next 12 frames, their draws and the render targets they sample, in `captures/` in the data folder), for headless runs, which have no menu to press F9 in (`docs/graphics.md`). `QILIN_CHECK_TRACKING=1` compares every texture and vertex run with guest memory as well as tracking the game's writes, and stops at the first change the tracking missed; `QILIN_TRACE_LOCKS=1` logs each write event (graphics.md, "What the CPU writes"): run a mode for the first time with the check on. `QILIN_SYNC_PIPELINES=1` builds new pipelines on the draw instead of on the builder thread (graphics.md, "Pipelines").

## A test run on a player's computer (`selftest.txt`)
A `selftest.txt` in the data folder when the game starts is played, each line `SECONDS what`: `key NAME [held SECONDS]` holds a key (SDL's name, as in `roadrage.ini`; a quarter of a second unless said), `capture` is F9, `quit` ends the run. Seconds count from the first frame, leaving out the frames a capture spans. The file is renamed `selftest.ran` first, so it runs once, and the run gets a hard disk of its own (`selftest-disk` in the data folder, emptied each time), so the player's saves aren't touched and it starts the same way every time. It needs no command line, so a build can be tried on a player's own graphics card from a download; the log and the captures say what happened. It runs on the wall clock: `--press` with `--virtual-time` (below) is the repeatable kind. From GBTGhoulies.

## The disc and the logs of slow frames
With a window, the disc's files are read through once in the background as the game starts (`warm_disc`, `kernel_io.cpp`), a quarter megabyte at a time and never while the game is reading or has read in the last 50 ms, so the system has them in memory before the game's own reads (made on the thread that draws) ask for them; the log says when it is done. A read over 3 ms is logged (the first 300). A long frame is logged with where its time went, reading files included: long is over 50 ms, or over 10 ms and two and a half times what frames have been taking (at most 40 a second and 2000 a run; not in virtual time). All three are GBTGhoulies', which measured 15 to 22 ms reads on a hard disk gone with the first.

## End-to-end tests without the game
`recomp/tests/make_test_xbe.cpp` writes small hand-assembled Xbox programs as XBE files. CMake lifts each with `qilin lift`, builds it with `run.cpp` and the runtime exactly as the game is built (`qilin_add_program`), and CTest runs it:

| Program | What it does | Passes when |
|---|---|---|
| `hello` | calls the kernel through its thunk table, loops, writes its BSS | the entry point returns 42 |
| `files` | opens `\Device\CdRom0\HELLO.TXT`, reads it, closes it | it returns the sum of the file's bytes |
| `missing` | calls a kernel function the runtime lacks | the runtime stops naming `DbgPrint`, its ordinal and the caller |

## Bring-up
**First run on the game:** the entry point creates the main thread (`0x98300`) and returns 1. XAPI's start-up runs through: the auto power-down timer, the title's `TDATA` and `UDATA` folders (`45410013`), its title and save images written there, the cache partition chosen and the utility drive (`Partition5`) mounted; then the C runtime's initializers, among them two of the replaced libraries' (Direct3D's `0x15C980` and XPP's `0x1B142B`, plain copies into their own data, lifted: `game.hpp`'s `kLiftedLibraryFunctions`). The game's `main` (`0x146C0`, then `0x14640`) then makes its first Direct3D call, `D3D_SetPushBufferSize` from `0x68585`, where the run stops until the Direct3D port registers it.

The loop: run headless (`qilin_run --headless --mute --data-dir <scratch> <disc folder>`), read the stop, read the caller in a `qilin insns --linear` listing, provide what it needs, run again.

**Where it stands:** the game runs from start-up through the Bink movies (the Radical logo, the intro, the front end's opening), the title screen, the front end's menus (driver, starting location) and the loading screen into a race, which plays with pictures and sound. Each stop on the way, in order: `NtQueryVolumeInformationFile` class 1, `CopyRects` into the back buffer (the movies), the file thread starved by its poller (the scheduler's priority boost), a packed normal in a declaration, `_CIfmod`'s dispatcher table, `MmFreeContiguousMemory` through the kernel window (nothing freed: out of memory loading the race), lights on vertices without normals.

## Reaching the menus and a race in a scripted run
`--press` takes `FRAME:BUTTONS[/FRAMES],...`: the frame shown (counted from the first Swap) at which port 1's buttons go down, held 6 frames unless `/FRAMES` says otherwise. Buttons: `a b x y black white lt rt up down left right start back ls rs`, and full stick deflections `ll lr lu ld` (left stick) and `rl rr ru rd`; `+` joins several (`a+up`). With `--virtual-time` a script lands on the same frames every run. This one, from an empty data folder, reaches a race in Evergreen Terrace with Homer:

```
qilin_run --headless --mute --virtual-time --data-dir <scratch> --frames 4200 --press 300:start,600:start,900:start,1200:start,1500:start,1800:start,2100:start,2400:a,2700:a,3000:a,3300:a,3400:a/700 <disc>
```

Start skips the movies and passes the title screen (from about frame 1500 the front end's menus are up), and A accepts the driver (Homer, the first) and the starting location (Evergreen Terrace); the race is on screen from about frame 3200 and the last press holds A (the accelerator) for 700 frames. `--dump-frames DIR --dump-every 300` shows its progress.
