# default.xbe: first analysis

Source: the owner's extracted disc of *The Simpsons: Road Rage* (USA). `default.xbe` is 2,158,592 bytes. Everything here was read from it with `qilin info`, `imports`, `cfg`, `align`, `coverage`, `suspects` and `lift`, and with XbSymbolDatabase (`qilin xdk-symbols`, compiled into `qilin`). The regions of `.text`, what is lifted and what is native are in `code-analysis.md`.

## Identity
- **Type:** retail XBE (the entry point and the kernel thunk table decode with the retail keys).
- **Title:** "The Simpsons Road Rage", title ID `45410013` (**EA-019**), game region `1` (North America), certificate version 1, disc 0, allowed media `2`.
- **SHA-256:** `ffd49eb830977e2dad636792626e31da44718b68385ee3cf22d0c73e9b459410` (recorded in `recomp/src/build.hpp`: the tools and `qilin_run` refuse any other executable unless given `--any-build`).
- **Build timestamp:** 1004156422, 2001-10-27 04:20:22 UTC. `qilin identify` (`recomp/src/identify.cpp`) recognises the build by its title ID and this timestamp.
- **Debug path left in the header:** `D:\Nightlybuilds\011026.0\code\build\xbox\Release\simpsons.exe` (Radical Entertainment's nightly build of 26 October 2001).

## Memory layout
- Base `0x00010000`, image size 3,124,480 bytes.
- Entry point `0x0009836F` (XAPI's `mainCRTStartup`, in the unaligned stretch of `.text` that is XAPI).
- Kernel thunk table `0x001B76A0` (the start of `.rdata`), TLS directory `0x001C194C`.
- Stack commit 64 KB; heap reserve 1 MB, commit 4 KB; init flags `0x00000001`.

## Sections
| Section | Address | Virtual size | In the file | What it is | Plan |
|---|---|---|---|---|---|
| `.text` | `0x011000` | 1,343,216 | all | The game, Radical's libraries, XAPI, the C runtime | Lift (by region: `code-analysis.md`) |
| `D3D` | `0x158F00` | 140,000 | 117,576 | Direct3D 8 (XDK 4034) | **Replace** over the Vulkan renderer; pure computation lifted function by function |
| `DSOUND` | `0x17B1E0` | 111,688 | 111,380 | DirectSound (XDK **3936**) | **Replace** over the mixer; pure computation lifted function by function |
| `BINK` | `0x196640` | 71,056 | all | RAD's Bink video decoder | Lift what lifted code reaches |
| `BINK32` … `BINK32M` | `0x1A7BE0`–`0x1AEF2C` | 11 sections, 29,410 | all | Bink's blitters (one per pixel format) | Lift what lifted code reaches |
| `XGRPH` | `0x1AEF40` | 4,640 | 4,632 | XGraphics | Lift what lifted code reaches |
| `XPP` | `0x1B0160` | 30,016 | all | Peripherals (controllers, memory units) | **Replace** over SDL input |
| `.rdata` | `0x1B76A0` | 226,864 | 226,848 | Constants, the kernel thunks, vtables | Data |
| `.data` | `0x1EECE0` | 1,103,896 | 96,840 | Globals; the rest is BSS | Data |
| `DOLBY` | `0x2FC500` | 28,056 | 28,036 | Dolby encoder microcode for the audio processor | Not run |
| `BINKDATA` | `0x3032A0` | 16,976 | all | Bink's data, with its tables of blitter functions | Data; its pointers seed function discovery in the Bink sections |
| `$$XTIMAGE` | `0x307500` | 10,240 | all | The title image (not preloaded) | Data |
| `$$XSIMAGE` | `0x309D00` | 4,096 | all | The save image (not preloaded) | Data |

Every section but the two images is marked executable and preloaded, data included: the loader tells code from data by name.

## XDK libraries
`XAPILIB`, `D3D8`, `XBOXKRNL`, `LIBC`, `LIBCPMT`, `LIBCI`, `XGRAPHC`: **XDK 4034**, QFE 1. `DSOUND`: **XDK 3936**, QFE 1. None is a debug build.

This is a much older XDK than the sister games' (Barbie 5558, Ghoulies 5659): Direct3D 8's device layout, render-state tables and push-buffer code and DirectSound's internals differ from theirs, and nothing at a library address in their code applies here. The C runtime is the older split one (`LIBC`, `LIBCPMT` for the C++ library, `LIBCI` for the old iostreams), not `LIBCMT`; its hand-written assembly is the same code as the sisters' at other addresses (`code-analysis.md`).

XbSymbolDatabase names **315 symbols** (vendored in `third_party/xbsymboldatabase`; `qilin lift` runs the scan and writes it into `gen/build.cpp`, `qilin xdk-symbols <game>` prints it): Direct3D 155, DirectSound 106, XAPI 52 (with `OutputDebugStringA` in the C runtime's stretch), XGraphics 2. None in Bink.

## Kernel imports
120 imports (`qilin imports`), the kernel thunk table at `0x1B76A0`. Which the runtime provides, and which only the replaced hardware libraries call, is `docs/runtime.md`'s (bring-up).

## Functions and control flow
With the regions (`code-analysis.md`) in `game.hpp`, `qilin cfg` takes about 6 seconds:
- **13,068 functions**, 494,961 instructions: 11,760 reachable from the entry point and call targets, 757 from the C++ exception tables, 343 orphans, 121 from pointers in data, 85 from immediates, 2 in gaps.
- 261 jump tables (1,765 targets): 143 bounded by `cmp`, 84 by `cmp` with a byte index table, 23 by the value-range analysis (one with a negative first case), 5 by `and`, and **5 by heuristic, all in Direct3D** (replaced). Every table in lifted code is proven.
- 304 indirect jumps unresolved, of which 285 in the lifted regions: all run-time targets (276 through a pointer in an object, C++ virtual calls made as tail calls; 5 to a register, callbacks the engine and libpng tail-call; 4 through a global pointer).
- C++ exception handling throughout: 551 `FuncInfo` tables, 460 handler stubs, 1,050 unwind funclets, 38 catch entry points. SEH: 47 scope tables, 22 filter/handler pairs.
- No function with a bad decode or overlapping instructions; 38 candidates rejected as data decoded as code.
- **Suspects (5):** an interrupt instruction at `0x137BFB` (`OutputDebugStringA`'s `int 0x2D`: native), a segment-register read at `0x1A5213` (Bink's MMX probe: native), and privileged code and port I/O in Direct3D (`0x159C9E`, `0x15F962`, `0x161034`: replaced).

## Function alignment
Directly-called functions in `.text` (`qilin align`): 4,662, 89.3% on 16-byte boundaries. By address:

| Range | Called functions | 16-aligned | Reading |
|---|---|---|---|
| `0x011000`–`0x095AD0` | 1,946 | all | The game |
| `0x095AD0`–`0x09C200` | 142 | 10 | XAPI (`CreateEventA` at `0x95AD0` first, the entry point, six-byte import stubs at its end) |
| `0x09C200`–`0x128740` | 2,016 | all | Radical's libraries |
| `0x128740`–`0x137E30` | 405 | 41 | The C runtime |
| `0x137E30`–`0x1471A0` | 153 | all | Pure3D's Direct3D layer (PDDI) |
| `0x1471A0`–`0x147280` | 2 | 1 | Three more C runtime string functions |
| `0x147280`–`0x158EF0` | 0 | — | Exception-handling funclets, then the static initializers and their destructors (entered through tables only) |

## Lifting
`qilin lift` (about 9 seconds): **12,314 of 12,314 functions lift**, 1,044 of them library functions lifted code can reach (159 of those are the replaced libraries' functions lifted one by one: `kLiftedLibraryFunctions`). 69 call targets have no lifted body: DirectSound 37, Direct3D 21, XPP 9, and two natives in lifted code's reach (`OutputDebugStringA`, Bink's MMX probe). The generated C++ is 64 files (61 of lifted functions), 58 MB; the largest, `lifted_060.cpp`, is 3.0 MB. `qilin_run` builds with it warning-free (MSVC 2022, `QILIN_WERROR`, two jobs).

Before the regions and conventions (the whole of `.text` one region, nothing aligned) 11,929 of 11,961 functions lifted; the 32 failures were false functions cut out of aligned game code, the C runtime's hand-written assembly, `bts [esp], eax` (strpbrk) and `int 0x2D`. `code-analysis.md` says what each became.

## The disc
An extracted disc holds `default.xbe`, Radical's `.rcf` archives beside it, and five folders:
- **Archives:** `always.rcf`, `fe1.rcf`–`fe3.rcf` (the front end), `ingame.rcf`, `loading.rcf`, `nis.rcf` (18 MB, the story scenes), `stechng.rcf` (123 MB). The format is Radical's own (radcore's file system); the game's code reads them.
- **`movies\ntsc\`:** four Bink movies (`radlogo.bik`, `roadrage.bik`, `frontend.bik`, `backend.bik`; 21 MB).
- **`sound\`** (149 MB), **`art\`** (1.5 MB), **`img\`** (`dsstdfx.bin`, DirectSound's effects image), **`typ\`**.
- `saveimg.xbx`, the saved game's image.

`qilin identify` asks for `art`, `movies` and `sound` beside `default.xbe`. Models are Pure3D files (`.p3d`), named in the executable's strings (`homer.p3d`, `hud.p3d`, `gui\frontend.p3d`, the levels' `*rr.p3d` and `*h2h.p3d`).

## The E3 2001 demo
The build shown at E3 in May 2001, read from the owner's extracted disc: `simpsons.xbe`, SHA-256 `875fdd3a918263bec480ed9cf8d6a677377b2acfce9b927077f0834767f9ac6b`, built 12 May 2001 with the alpha development kit's XDK 3521. It is a build of its own here (`roadrage-e3`, `recomp/src/road_rage_e3.hpp` and `road_rage_e3_build.hpp`): none of the release's addresses hold in it.

**The file.** Not an `XBEH` but the alpha kits' format, magic `XE` and two zero bytes (`Xbe::parse_alpha`). One page of headers at `0x3F0000`, then the image from `0x400000` exactly as it lies in memory: an address in it is at the same distance past the headers in the file, and there is no BSS. Nothing is encrypted, neither the entry point (`0x44F6CA`) nor the kernel thunks (`0x53B8E0`). The fixed header holds the lengths of the tables behind it, one after another: 14 sections of 0x20 bytes, a SHA-1 digest for each (computed as a retail XBE's; all match), 87 kernel imports, the names, the certificate (`XC`: a title and no title ID) and its signature. The sections have no permissions; the reader tells code by their names.

| Section | Address | Size | Plan |
|---|---|---:|---|
| `.text` | `0x400000` | 1,038,816 | Lift, whole: the game, Pure3D, Radical's libraries, XAPI, the C runtime |
| `DSOUND` | `0x4FD9E0` | 61,824 | Replace over the mixer |
| `XNET` | `0x50CB60` | 37,760 | Replace: no network (below); `htonl`, `htons`, `WSAGetLastError` lifted |
| `D3D` | `0x515EE0` | 123,168 | Replace over the Vulkan renderer; pure computation lifted function by function |
| `XGRPH` | `0x534000` | 4,000 | Lift what the game reaches |
| `XPP` | `0x534FA0` | 26,944 | Replace over SDL input |
| `.rdata`, `.data`, `.XBLD`, `.tls`, `.XPP`, `D3D_RW`, `data`, `INIT` | from `0x53B8E0` | | Data |

**The kernel's ordinals** are the alpha kernel's own. Both kernels number their exports in the order of the names, so the numbers drift apart as names came and went (`NtCreateFile` is 186 there and 190 on a retail console). `recomp/src/alpha_kernel.hpp` has the pairs: the imports of XAPI's and the libraries' functions that a retail game's have too, and the arguments pushed at each call. They are translated as the file is read. Four more are the alpha kernel's alone (`kernel_exports_alpha.inc`): one function for the performance counter and its frequency, `NtBuildNumber`, `NtGetTickCount` (the game's frame clock), and 327, whose result nothing reads.

**The start.** The alpha kernel gives the entry point one argument, an object describing the image, of which XAPI reads the addresses of the headers, their tables and the sections (`run.cpp` makes one).

**The libraries.** The Direct3D device's fields, render states, vertex shader objects and the frame buffers' surfaces (inside the device) are laid out otherwise than in XDK 4034 (`road_rage_e3_build.hpp` has the offsets, `d3d.cpp` reads both), and `Present` stands where `Swap` does later. DirectSound's objects are called through method tables and calculate 3D sound per buffer (`dsound.cpp`).

**The debugger's link.** As it starts, the demo opens a network socket for Radical's own tools and looks for one connecting. The runtime's network never lets a socket open, which the game takes as nobody being there.

**Pure3D's cameras** are the release's to the field, so the wider picture shapes and the draw distance work in the same way (`aspect.cpp`).

**Memory.** An alpha development kit has 128 MB, and the program's flags don't ask for the retail console's 64 MB (`0x00000001`, without the limit's bit). It needs them: 64 MB is full before a race has loaded. Its runner gives it 128 MB (`run.cpp`, the runner's profile).

**Where it is.** The main loop's object (`0x5769F8`) keeps the game's state as a bit at `+0x24` (`0x576A1C`, set at `0x402780`), the same bits as the release's at `0x206944`: 1 as it starts, 4 the front end, 8 its results, `0x3F0` in a race. The front end's pages are painted with a soft blue frame around the 4:3 screen, so a wider picture shows them at 4:3 (`frame_demo_pages`, `d3d.cpp`).

**What the demo leaves out itself.** From the title it goes straight to the driver and the starting place: Road Rage for one player is all its menus lead to (Sunday Drive is behind a cheat code: on the driver's page both triggers held and Y; `0x449480` watches for the three, its event 13 reaches the page at `0x43DDB0`, and `0x43D7A0` sets the mode to 3). Two starting places, Evergreen Terrace and Moe's: its own message says that only these "are available for play in the E3 Demo". It saves nothing: XAPI's functions for saved games are linked, and no code of the game calls them, so the high scores last until it is closed.

**Functions known only by a table.** The C runtime lies unaligned inside `.text`. Its start-up and exit lists (`0x586120` to `0x5878A0`) and the x87 maths' dispatch tables (`0x5725C0`, `0x575BD0`) are read as tables of functions (`kRuntimeTables`), and eight methods behind another function's switch tables are named one by one.

## Other releases
A PAL release of Road Rage exists; only the USA disc has been read. `recomp/src/build.hpp` describes Road Rage's releases (`kBuilds`): the USA build is pinned (its SHA-256, and every address in `game.hpp` is its own), PAL is unchecked, known by the certificate's title ID and game region (4, the rest of the world) and, once recorded, the header's timestamp. Its title ID is assumed to be the USA's, `45410013`. A build is picked by its SHA-256 first, then by its certificate (`select_build`). The other games `game_builds.hpp` lists keep their own pinned facts.

How the USA facts are found in another build (`game.hpp`, "Other builds"):
- the XDK symbols: XbSymbolDatabase runs when `qilin lift` does (`recomp/src/xdk_scan.cpp`, the library vendored in `third_party/xbsymboldatabase`); on the USA disc it gives the 315 rows the committed `xdk_symbols.inc` had, exactly (`qilin xdk-symbols <game>` prints them);
- every code address `game.hpp` records (196: the lifted library functions, start-up roots, native replacements, the C runtime's conventions, the hooks before and after the game's functions, the region boundaries, the runtime's own) has an anchor in `recomp/src/anchors.inc`, made by `qilin anchors` from the USA build: the XDK symbol named there (99) or a byte pattern (97) that matches only there, with calls' displacements and in-image addresses masked (`recomp/src/shape.cpp`). A pattern may start before its address (`|` marks the address): the static initializers' first is found by the padding before it. Lifting the USA build checks every anchor finds exactly its address;
- .text's regions are derived from the anchors at their boundaries, the replaced libraries' ranges from their sections (BINK…, XGRPH); on the USA build both must equal what `build.hpp` and `game.hpp` record;
- D3D's globals the runtime reads by name (`D3D_g_pDevice`, `D3D_g_Stream`, `D3D_g_DeferredTextureState`, `D3D_g_RenderState`; the dirty flags 8 bytes before the texture-stage table) come from the symbols, checked against `D3D_g_ComplexRenderState` in XDK 4034's numbering.

Lifting an unchecked build stops (exit 3), naming what wasn't found, else what the runtime still has only the USA addresses of (`kRuntimePinned`: D3D's device object and internals, DirectSound's tables, the cameras, the language index and frame clock's globals), and the SHA-256, timestamp, title ID and regions to pin it with.

**Saves.** XAPI names a title's saves by the title ID in the running XBE's certificate (`partition1/UDATA/45410013/` in the data folder) and signs them with a key derived from the certificate's signature key. With the same title ID, a PAL build would use the same save folder; whether it accepts the USA build's saves depends on its certificate's signature key being the USA's, which can only be checked with its disc.
