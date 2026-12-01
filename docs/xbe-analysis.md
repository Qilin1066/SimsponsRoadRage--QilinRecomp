# default.xbe: first analysis

Source: the owner's extracted disc of *The Simpsons: Road Rage* (USA). `default.xbe` is 2,158,592 bytes. Everything here was read from it with `qilin info`, `imports`, `cfg`, `align`, `coverage`, `suspects` and `lift`, and with XbSymbolDatabase (`tools/gen/xdk_symbols.py`). The regions of `.text`, what is lifted and what is native are in `code-analysis.md`.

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

XbSymbolDatabase names **315 symbols** (`recomp/runtime/host/xdk_symbols.inc`): Direct3D 155, DirectSound 106, XAPI 52 (with `OutputDebugStringA` in the C runtime's stretch), XGraphics 2. None in Bink.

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
`qilin lift` (about 7 seconds): **12,181 of 12,181 functions lift**, 911 of them library functions lifted code can reach (26 of those are the replaced libraries' functions lifted one by one: `kLiftedLibraryFunctions`). 123 call targets have no lifted body: Direct3D 75, DirectSound 37, XPP 9, and two natives in lifted code's reach (`OutputDebugStringA`, Bink's MMX probe). The generated C++ is 67 files (61 of lifted functions), 55 MB; the largest, `lifted_059.cpp`, is 2.5 MB. `qilin_run` builds with it warning-free (MSVC 2022, `QILIN_WERROR`, two jobs: under two minutes on the owner's PC).

Before the regions and conventions (the whole of `.text` one region, nothing aligned) 11,929 of 11,961 functions lifted; the 32 failures were false functions cut out of aligned game code, the C runtime's hand-written assembly, `bts [esp], eax` (strpbrk) and `int 0x2D`. `code-analysis.md` says what each became.

## The disc
An extracted disc holds `default.xbe`, Radical's `.rcf` archives beside it, and five folders:
- **Archives:** `always.rcf`, `fe1.rcf`–`fe3.rcf` (the front end), `ingame.rcf`, `loading.rcf`, `nis.rcf` (18 MB, the story scenes), `stechng.rcf` (123 MB). The format is Radical's own (radcore's file system); the game's code reads them.
- **`movies\ntsc\`:** four Bink movies (`radlogo.bik`, `roadrage.bik`, `frontend.bik`, `backend.bik`; 21 MB).
- **`sound\`** (149 MB), **`art\`** (1.5 MB), **`img\`** (`dsstdfx.bin`, DirectSound's effects image), **`typ\`**.
- `saveimg.xbx`, the saved game's image.

`qilin identify` asks for `art`, `movies` and `sound` beside `default.xbe`. Models are Pure3D files (`.p3d`), named in the executable's strings (`homer.p3d`, `hud.p3d`, `gui\frontend.p3d`, the levels' `*rr.p3d` and `*h2h.p3d`).
