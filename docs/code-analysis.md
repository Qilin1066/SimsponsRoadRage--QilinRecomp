# Code analysis: the regions of `.text`, what is lifted, what is native

Results on the supported build (`docs/xbe-analysis.md`). Addresses are in the XBE as loaded. Everything here was read from this executable; nothing is carried over from the sister games but the shape of the C runtime's hand-written assembly, which was found again here by reading it.

## The regions
`.text` runs from `0x011000` to `0x158EF0`. `recomp/src/build.hpp` (`game::kTextRegions`) divides it in eight:

| Region | Range | Lifted | Evidence |
|---|---|---|---|
| `game` | `0x011000`–`0x095AD0` | whole | Every directly-called function starts on a 16-byte boundary (1,946), padded with `nop`. Its strings are the game's: its classes' messages (`DBLoader::LoadVehicleDB()`, `VehicleDB::GetMass()`), the characters' and levels' Pure3D files (`homer.p3d`, `dtownrr.p3d`), the front end's (`Start a new game`, `Memory Unit %d%s`). Calls Radical's libraries 1,467 times and Direct3D once. Its last function (`0x095820`, with a jump stub to it at `0x095AC0`) ends before `0x095AD0` |
| `xapi` | `0x095AD0`–`0x09C200` | by reach | XbSymbolDatabase's `CreateEventA` at `0x095AD0` opens it and `XAutoPowerDownResetTimer` (`0x09C135`) is among its last; unaligned entries padded with `int3`; the entry point (`mainCRTStartup`, `0x09836F`); six-byte import stubs (`jmp [thunk]`) at its end (`0x09C1D4`–`0x09C1EC`) |
| `radical` | `0x09C200`–`0x128740` | whole | 16-byte entries again (2,016 called functions, all aligned), `nop` padding. Radical Entertainment's libraries: the physics (`Physics Warning : Chopping name:`), Pure3D (`tSkeletonLoader`, `tImageConverter`, `Pure3D : …`, `Cannot initialize PDDI library`), its sequencer and state machines' parsers, libpng (`libpng warning: %s`, its chunk errors) and zlib (`incomplete distance tree`), Scrooby, the front-end layer (`FeResourceManager`, `textBible`), radcore (`Failed to open file [ %s ] on host server`, the memory regions) and radsound (`radSoundClip`, `radSoundStreamPlayer`). It holds every call into DirectSound (48) and Bink (14). Its 79 calls into `game` go to small shared functions (identical-code folding keeps one copy) |
| `libs` | `0x128740`–`0x137E30` | by reach | `operator new` (`0x128740`, called 556 times) opens it; unaligned, `int3`-padded. The C runtime: `LIBCPMT`'s C++ library (`invalid string position`, `Bad dynamic_cast!`), `LIBCI`'s name undecorator (`` `local static destructor helper' ``, `__int64`), the x87 maths, the SEH and EH helpers; and XAPI's `OutputDebugStringA` (`0x137BD0`). Ends with an import stub (`0x137E26`) |
| `pddi` | `0x137E30`–`0x1471A0` | whole | 16-byte entries (153 called, all aligned), `nop` padding. Pure3D's Direct3D device layer ("PDDI"): 201 of the 202 calls into Direct3D in `.text` are here, and its strings are the device's (`Cube Maps not supported on this device.`, `BumpMap Shader - DotProduct3 operation not supported`, `%.2fms (%2.0ffps)`) |
| `libs-tail` | `0x1471A0`–`0x147280` | by reach | Three C runtime string functions linked after the PDDI library (`_strnicmp` over the locale at `0x1471A0`, `_strlwr` at `0x1471F5`, the ASCII `_strnicmp` at `0x147220`), `int3`-padded |
| `eh-funclets` | `0x147280`–`0x14C760` | whole | Nothing but exception-handling funclets and handler stubs (`mov eax, FuncInfo; jmp __CxxFrameHandler`, unwind calls of destructors, 8 to 43 bytes each), referring to the game's and the libraries' objects |
| `static-init` | `0x14C760`–`0x158EF0` | whole | Static initializers (`fld; fmul; fstp` into globals, constructors followed by `push dtor; call atexit`) and, from about `0x158A60`, the destructors they register: 16-byte entries, entered only through the C runtime's initializer tables and `atexit` |

`kAlignedRegions` are `game`, `radical`, `pddi` and `static-init`. The order is the link order: the game's objects, XAPI, Radical's libraries, the C runtime, PDDI (a library linked late, with the C runtime functions only it needed after it), then the compiler's funclets and initializers.

The other code sections: `D3D`, `DSOUND` and `XPP` are replaced natively (only pure-computation functions of theirs are lifted, by the Direct3D and DirectSound work, in `kLiftedLibraryFunctions`); `BINK`, its eleven blitter sections (`0x196640`–`0x1AEF2C`) and `XGRPH` (`0x1AEF40`–`0x1B0160`) are libraries lifted by reach, as GBTGhoulies lifts Bink. `BINKDATA` is `kLibDataSection`: its 16-byte-aligned pointers into the Bink sections seed function discovery there (the blitter tables).

## Accounting (`qilin coverage`)
| Region | Code | Tables | Padding | Unknown | Accounted |
|---|---|---|---|---|---|
| `game` | 514,417 | 4,865 | 24,158 | **0** | 100% |
| `radical` | 537,510 | 4,813 | 32,461 | **0** | 100% |
| `pddi` | 57,593 | 513 | 4,214 | **0** | 100% |
| `eh-funclets` | 17,443 | 0 | 4,285 | **0** | 100% |
| `static-init` | 34,868 | 0 | 16,220 | **0** | 100% |
| `xapi` | 26,391 | 0 | 21 | 4 | (lifted by reach) |
| `libs` | 61,615 | 357 | 329 | 915 | (lifted by reach: library code nothing reaches) |
| `libs-tail` | 211 | 0 | 13 | 0 | (lifted by reach) |

**No unknown byte in a lifted region.** The last 16 were three short functions and a debug break that discovery didn't take:
- `0x070400` (`sub ecx, 0x38; jmp 0x70410`) and `0x092DA0` (`sub ecx, 4; jmp 0x92DB0`): C++ adjustor thunks in vtables (`0x1BE330`, `0x1C12B0`); `0x141FE0` (`mov eax, 0x200C10; ret`), a PDDI method in the vtable at `0x1D5270`. A pointer in data must explore to three instructions to be a function; one or two now count when a neighbouring dword of the same table is a function already.
- `0x0D3F10` (`int3; ret`): Pure3D's debug break, the second entry of its debug hooks at `0x1F8E5C` (print `0xD3F00`, break, an enabled byte). An entry starting with `int3` was taken for padding; `int3` followed by `ret` is an entry now. It is native (below).

**Jump tables:** every table in lifted code is proven (`cmp`, `cmp` with a byte index table, the value-range analysis): 111 in `game`, 89 in `radical`, 14 in `pddi`, 23 in the C runtime. The five heuristic ones are Direct3D's (`0x15CAA6`, `0x15E6CF`, `0x15E7EB`, `0x160130`, `0x164367`), replaced.

**Indirect jumps:** 285 in the lifted regions, all run-time targets, sent through the dispatcher: 276 through a pointer in an object (C++ virtual calls made as tail calls), 5 to a register (callbacks tail-called: libpng's error and I/O hooks at `0x0FA7DF`, `0x0FAA52`, `0x0FAA92`, `0x0E4BCF`), 4 through a global pointer (`0x0D3300`, `0x0D331C`, `0x11DFB0`, `0x13C7C9`).

## What is lifted
The current Road Rage profile lifts all **12,322 selected functions** and emits **73 call-target stubs**. Those stubs route through the runtime dispatcher, which uses a native replacement when one is registered. See [current lift results](multi-game.md#current-lift-results) for all five profiles.

The original lift audit counted **12,314 functions** (game 3,192, radical 4,276, pddi 556, eh-funclets 1,510, static-init 1,726; by reach XAPI 145, the C runtime 485, Bink 247, XGraphics 18; and 159 functions of Direct3D (134), DirectSound (24) and XPP (1) lifted one by one, `kLiftedLibraryFunctions`; the counts include the 12 secondary entries inside lifted functions). It recorded 69 call targets with no lifted body: DirectSound (37), Direct3D (21), XPP (9), and two of the natives below. Every address in `kStartupRoots` and `kLiftedLibraryFunctions` must be a function's entry, or `qilin lift` stops (`recompiler-core.md`): Direct3D's complex render-state setters are reached only through their table at `0x17459C`, in D3D's code, and are found because they are listed. Reading fmod's table into the C runtime raised the count to 12,315 with `_CIfmod` native and 12,319 with it lifted again.

The lifter gained, for this game: `bt`, `bts`, `btr`, `btc` (register and immediate bit offsets; a register offset into memory addresses a bit string, its signed high bits choosing the dword). The C runtime's `strpbrk` and `strcspn` build a 256-bit table on the stack with `bts [esp], eax` and test it with `bt`.

### The C runtime's conventions (`game::conventions()`)
The same hand-written assembly as the sister games' C runtime, at other addresses, each read before it was listed:

| Address | What | Exception |
|---|---|---|
| `0x12F64D`, `0x12F690` | x87 maths: load the operand, return ZF if it is infinite or a NaN | ZF out |
| `0x12A04D`, `0x12ACC9` | the routines called next, which branch on that ZF first | ZF in |
| `0x12AA74`, `0x12AAAD` | `__SEH_prolog`, `__SEH_epilog` | build and tear down the caller's frame |
| `0x12BDE0` | `__EH_prolog` | returns through a pushed address with the frame built |
| `0x128CBE` | `pop eax; pop ecx; xchg [esp], eax; jmp eax` | calls a `__finally` block |
| `0x1290E0` | `_NLG_Notify`'s shared body, entered by a jump from `_NLG_Notify1` (`0x1290CD`) after its two pushes | pops what the other entry pushed |
| `0x12BC60` | `strchr`'s shared exit | pops its caller's `ebx` |
| `0x12F6A6`, `0x12F6B3`, `0x12F6F1` | x87 maths epilogues | pop the saved control word, return |
| `0x12F894` | x87 maths: `pop eax` drops its return address | returns to its caller's caller |
| `0x12F8E2` | the range check before `f2xm1`, which jumps there out of range | `returns_past_caller` |

### Native (`game::kNative`, `recomp/runtime/host/game_native.cpp`)
| Address | What | The runtime |
|---|---|---|
| `0x137BD0` | `OutputDebugStringA` (`int 0x2D`, the kernel debugger's print service) | prints the string |
| `0x1A5210` | Bink's MMX probe (`push ds`/`es`, `pushfd`/`popfd` on the ID flag, `cpuid`), called once from `0x19B175` | returns 1: the Xbox's Pentium III has MMX |
| `0x0D3F10` | Pure3D's debug break (`int3; ret`), called through its debug hooks after a failed check | stops, naming it (no debugger on a retail console: the failed check's message is printed just before) |

XAPI 4034 has none of the start-up kernel patches the sisters' XAPI made natively: nothing privileged is reached in lifted code but these. `rdtsc` (XAPI's `QueryPerformanceCounter`, Bink's timer at `0x19AC76`) is lifted and reads the runtime's counter.

## Static initializers
The `static-init` region is lifted whole: the C runtime's start-up runs its initializer tables, whose entries are these functions, and they register their destructors with `atexit`. Which entries of those tables belong to the replaced libraries (Direct3D, DirectSound, XPP) and must be lifted as `kLiftedLibraryFunctions` is found at the first run: each stops by name.

## What lifted code can reach (round 8's audit)
Only start-up, the front end and one race on Evergreen Terrace have been run. So that the rest of the game (other levels, characters and modes, two players, the options, saves, the results, the credits) doesn't stop on something missing, everything lifted code can reach outside itself was listed from the executable, without running it: the call graph from `qilin cfg` (direct calls and tail calls), every pointer in `.rdata`, `.data`, `BINKDATA` and `DOLBY` to a function entry, every immediate in lifted code naming one, the kernel's thunks, and the values the game's own code passes where the runtime's behaviour depends on them. The scripts live outside the repository (game-derived); what they found is here. Status: **native** (a registered replacement), **lifted**, **implemented now** (added by this audit), **unreachable** (with the proof), **stops by design** (the console would fail there too).

### Call-target stubs from the round 8 audit

This table documents the 69 targets identified in the original audit, with current statuses for visibility tests and rectangular patches. The current lift also emits stubs for `CDevice_KickOff` (`0x15DE70`), `D3D_KickOffAndWaitForIdle` (`0x15E310`) and the D3D addresses `0x15DC90` and `0x15FC48`.

| Item | Reached from | Status |
|---|---|---|
| Direct3D: `Direct3D_CreateDevice`, `SetGammaRamp`, `Release`, `BlockUntilIdle` (`0x15B530`), `Reset`, `CopyRects`, `SetTile`, `Clear`, `MakeSpace`, the reservation `0x15E2D0`, `D3D_BlockOnResource`, `Swap`, `D3DPalette_Lock`, `D3DVertexBuffer_Lock`, `DrawVertices`, `DrawIndexedVertices` (16) | PDDI (`0x137E30`–`0x1471A0`), the game's one call (`0x68585`), lifted D3D | native (`d3d.cpp`) |
| Direct3D: `BeginVisibilityTest`, `EndVisibilityTest`, `GetVisibilityTestResult` (3) | PDDI's thunks `0x13A870`–`0x13A890`, slots 5-7 of the extension vtable `0x1D48AC` | native, using Vulkan occlusion queries. The original audit found no request for extension `0x500002` on the stock disc ([graphics](graphics.md)) |
| Direct3D: `DrawRectPatch`, `DeletePatch` (2) | Pure3D's prim buffer, primitive type 5 only | native, using CPU tessellation and the Vulkan draw path. The original scan found only types 0 and 1 among the disc's 1,381 prim groups ([graphics](graphics.md)) |
| DirectSound: the 36 functions of `audio.md`'s table | Radical's sound layer (`0x121000`–`0x125700`), Bink's sound driver (`0x1A4270`–`0x1A4AF8`) | native (`dsound.cpp`) |
| DirectSound `0x17D9C0` (a scalar deleting destructor) | the adjustor thunk `0x137E1E` (`sub ecx, 8; jmp`), lifted because the vtable at `0x1CF7D0` points at it | unreachable: that vtable is stored only by DirectSound's own code (`0x17D53F`, `0x17D6AA`), which is replaced; no lifted code stores it or any of DirectSound's vtables (below) |
| XPP: `XInitDevices` (and its jump `0x1B0F7C`), `XGetDevices`, `XGetDeviceChanges`, `XInputOpen`, `XInputClose`, `XInputGetState`, `XInputSetState`, `XMountMUA`, `XUnmountMU` (9) | the game's input (`0x117530`, `0x117010`) and memory-unit code (`0x94EB0`) | native (`xinput.cpp`) |
| `OutputDebugStringA` `0x137BD0`, Bink's MMX probe `0x1A5210` | the C runtime, Bink | native (`game_native.cpp`) |

### Indirect calls and pointers
| Item | Reached from | Status |
|---|---|---|
| Pointers in data to entries neither lifted nor native: 25, all DirectSound methods in its vtables `0x1CF77C`–`0x1CF878` (`DSound_CRefCount_AddRef`/`Release`, the buffer and voice classes) | the vtable stores at `0x17B31E`–`0x182699`, all in DirectSound's code | unreachable: the game reaches DirectSound only through the C functions (`IDirectSound_*`, `IDirectSoundBuffer_*`), all native; the objects it gets are the runtime's |
| Immediates in lifted code naming such an entry | — | none |
| Function pointers handed to lifted code (Bink's `DirectSoundCreate` at `0x307394`) | Bink | native: the dispatcher finds the registered replacement |
| Pointers into Direct3D's and XPP's code from data | — | none outside their own sections; Direct3D's setter table `0x17459C` is in its code and its entries are lifted (`kStartupRoots`) |

### The kernel (120 imports: 82 functions provided, 9 data exports, 29 functions not provided)
| Item | Reached from | Status |
|---|---|---|
| `Av*` (4), `MmClaimGpuInstanceMemory`, `HalReadWritePCISpace`, `MmQueryAllocationSize`, `KeSynchronizeExecution`, `MmGetPhysicalAddress`, `MmLockUnlockBufferPages`, `HalGetInterruptVector`, `KeInitializeInterrupt`, `KeConnectInterrupt`, `KeDisconnectInterrupt`, XPP's USB stack (`IoCreateDevice`, `IoStartPacket`, `IoStartNextPacket`, `IofCompleteRequest`, `IoMarkIrpMustComplete`, `IoDismountVolumeByName`, `MmQueryAddressProtect`, `MmLockUnlockPhysicalPage`, `KeQueryInterruptTime`, `HalIsResetOrShutdownPending`, `ExAllocatePool`) (25) | every call site is in D3D's, DirectSound's or XPP's code, none in a lifted function | unreachable (the replaced libraries') |
| `IoInvalidDeviceRequest` | XPP's initializer `0x1B142B` (lifted) reads the thunk's value into the memory-unit driver's dispatch table | read, never called: no memory unit is ever made |
| `HalInitiateShutdown` | the auto power-down DPC `0x9C150` | unreachable: armed only when the misc-flags setting (`0x11`) asks; the runtime answers 0 |
| `RtlUnwind` | the import stub `0x137E26`, from the C runtime's unwinder | after a C++ `throw` only, which stops first at `RtlRaiseException` (below) |
| `DbgPrint` | the import stub `0x9C1EC` | native (logged); nothing lifted calls it here |
| `NtQueryInformationFile` classes 14, 34 | XAPI's file functions (`0x97505`, `0x97589`, `0x97782`, `CopyFileEx` `0x98725`, `0x98F8F`, `XapiMapLetterToDirectory`) | native |
| `NtQueryInformationFile` class 6, `FileInternalInformation` | `GetFileInformationByHandle` (`0x97683`), from the file thread's cached open (`0x11B6BA`, `0x11B707`): a file kept in the cache on the utility drive (`Z:\radcache0R1G`, the open at vtable slot 8 of `0x1CC774` and `0x1CC7FC`) | **implemented now** (the runtime stopped here: "information class 6 isn't modelled yet") |
| `NtSetInformationFile` classes 4, 13, 14, 20 | XAPI's file functions (`0x96979`, `0x97589`, `CopyFileEx`, `0x98A92`, `0x98B20`, `XapiMapLetterToDirectory`, the C runtime's `0x137C84`) | native |
| `NtQueryVolumeInformationFile` classes 1, 3 | `GetVolumeInformation` (`0x97919`), `GetFileInformationByHandle` (`0x97683`), `0x97825`, `0x98F2C` (XAPI's start-up) | native |
| `NtQueryVolumeInformationFile` class 5 | `GetVolumeInformation` with a file-system name buffer (`0x97A63`) | unreachable: the game's one call (`0x11B0DC`) passes none |
| `NtQueryDirectoryFile` class 1, no event or APC | `FindFirstFile`/`FindNextFile` (`0x98B20`, `0x98DCE`, `0x98EDB`) | native |
| `NtFsControlFile` `0x90020`; `NtDeviceIoControlFile` `0x70000`, `0x74004` | XAPI's cache partition (`0x9BA56`) | native |
| `NtFsControlFile` `0x9411C` | `XMUNameFromDriveLetter` (`0x97EC9`), from `0x95011` | unreachable: only after `XMountMUA` succeeds, and no memory unit is ever plugged in |
| `ExQueryNonVolatileSetting` `0x09`, `0x0A`, `0x11`, `0xFF` | XAPI (`0x98503`, `0x98526`, `0x9856A`; the power-down timer `0x9C162`; `GetTimeZoneInformation` through `0x96008`) | native |
| `RtlAnsiStringToUnicodeString`, `RtlUnicodeStringToAnsiString` | `MultiByteToWideChar` (`0x981B9`), `WideCharToMultiByte` (`0x98257`), never allocating | native |
| `RtlNtStatusToDosError` | XAPI's `XapiSetLastNTError` after any failed call | every status the runtime returns is mapped: **implemented now** for the four it lacked (`0xC0000004`, `0xC0000024`, `0xC0000046`, `0xC000004A`) |
| `RtlRaiseException` | `RaiseException` (`0x9BEDB`), from `_CxxThrowException` (`0x128C55`) | stops by design. A `throw` comes only from the C++ library's `_Xlen`/`_Xran` (a string or vector past its limits, `0x128764`, `0x1287A4`) and `typeid` of a null pointer (`0x129873`, two sites): faults in the program. `operator new` (`0x128740`) returns null rather than throwing, and all 261 `dynamic_cast`s (`0x129CA6`) are pointer casts, which don't throw |

### XDK libraries
| Item | Reached from | Status |
|---|---|---|
| XAPI (145 functions: start-up, files, saves through `UDATA`, `XCalculateSignature*`, time, `XLaunchNewImage`) | the game, Radical's libraries, the C runtime | lifted; every kernel call they make is above. `XLaunchNewImage` (the dashboard, `0x92E90`) ends the run through `HalReturnToFirmware` |
| Memory units: `XGetDevices(MU)`, `XMountMUA`, `XUnmountMU` | the save screens (`0x4D1E0`, `0x765C0`, `0x7D4C0`, `0x94EB0`) | native: none is ever present, so saves go to the hard disk and every path that needs a mounted unit is unreachable |
| Controllers: four ports, opened when they appear | `0x117530` (each frame) | native: a port is opened only when `XGetDevices`' mask gains it, after the handle of its last removal was closed (`0x116FC0`), so "opened twice" can't arise from the game |
| XGraphics `XGSwizzleRect`, `XGSwizzleBox` | Pure3D's texture loading | lifted |
| Bink (`radlogo`, `roadrage`, `frontend`, `backend.bik`) | the front end; the results and credits loop (`backend.bik`) | lifted; all four movies are 640×480 at 30 frames a second with one sound track, so `backend.bik` takes exactly the path the others do |
| DirectSound formats | `0x124E84`: Xbox ADPCM (built at `0x1249A0`, 64 samples a block) or the clip's own PCM | native. `VAG ` and `PCMB` clips (the PlayStation 2's) have other paths, but the disc's 2,507 `.rsp` files are all `XADP` |
| XACT, the network (XNet, Xbox Live), the hard disk's utility partition formatting beyond XAPI's | — | not in this executable (no section, import or symbol) |

### Direct3D states, formats and paths
PDDI builds every state from a shader named in the data, so what the game can set is what its shaders set. PDDI's shader factory (`0x13C9D0`) registers thirteen (error, simple, lightmap, bumpmap, reflection, refllightmap, reflectionaddlightmap, cubicenv, toon, demo, projtex, pointsprite, bumpenv), looked up by name (`0x13C770`, an unknown name falling back to "error"). The game's code names only "simple" (`0xCEF6D`, `0x115398`, and PDDI's own `0x139304`); and every one of the 7,784 shader chunks (`0x11000`) in the disc's archives, the compressed `P3DZ` files decompressed too, is "simple". The mesh data's primitive groups are lists and strips only, with one set of texture coordinates.

| Item | Reached from | Status |
|---|---|---|
| Texture stages: stage 0 MODULATE (diffuse × texture, colour and alpha), stage 1 DISABLE, `TEXCOORDINDEX` 0, transform flags 0 | the simple shader (`0x13FF56`–`0x13FF9D`) | native (the six operations `d3d.cpp` implements cover it) |
| Texture address (WRAP, CLAMP), filters (point, linear, linear with mipmaps), blend factors (0, 1, `0x300`–`0x308`), alpha function (`0x200`–`0x207`), material sources (0, with `COLORVERTEX` 1), fill mode (solid) | PDDI's tables (`0x2003F8`, `0x200444`, `0x201520`, `0x20154C`, `0x1FF00C`) | native: every value each table holds is implemented |
| The other twelve shaders' states: DOTPRODUCT3 (22), ADDSIGNED (8), BUMPENVMAPLUMINANCE (26), generated texture coordinates (`0x10000`, `0x20000`, `0x30000`), projected and three-component texture transforms, a pixel shader, point sprites from PDDI's pointsprite shader | the bumpmap (`0x140950`), refl (`0x1419B0`…), cubicenv (`0x142010`), toon (`0x142640`), demo (`0x1434F0`), projtex (`0x143B90`), pointsprite (`0x143E70`) and bumpenv (`0x144430`) shaders | unreachable: no code or data names them. D3D's own translation of every operation into register combiners (its flush, `0x1642C4`, and argument mapping `0x164220`) was read and confirms XDK 4034's numbering (DOTPRODUCT3 22, MULTIPLYADD 23, LERP 24, BUMPENVMAP 25 and 26), so an operation can be added exactly if a shader is ever found in use |
| `D3DRS_VERTEXBLEND`, `TWOSIDEDLIGHTING` | — | never set (no call to their setters, no store into their slots) |
| Vertex formats | PDDI's declarations (`0x13F310`): position FLOAT3, normal FLOAT3 or NORMPACKED3, diffuse and specular, texture coordinates FLOAT2; with matrix indices (skinned meshes) the "skin" or "skin_onebone" vertex program (`0x13C3E0`), and the game's particles the "point_sprite" program (`0xD6DBC`) | native: the fixed-function path sees only what it implements; the three programs go through the vertex-program path |
| `Clear` (whole target, depth and stencil), `Swap(0)`, the device (640×480, A8R8G8B8, D24S8, set up once at `0x6859E`) | PDDI `0x139629`, `0x1382A9`, `0x13824F` | native |
| Render targets: a texture's top level or the back buffer; `CopyRects` back buffer ↔ a linear A8R8G8B8 image (one rectangle at 0,0) | PDDI `0x139B60`, display slots `0x38`/`0x3C` (`0x138641`, `0x1386D4`) | native (32-bit only, which is all PDDI asks for) |
| Texture formats PDDI can create (its table, `0x138B07`–`0x138FD2`) | Pure3D's image loader | native for all but three: YUY2 (`0x24`), UYVY (`0x25`) and `0x33`, which no image on the disc is (its images are 4- and 8-bit palettized, 24- and 32-bit) and which only the unreachable bump shaders would sample; a texture of them would stop, named |
| `DrawRectPatch`, `DeletePatch`, the visibility tests | Pure3D's prim buffer and visibility extension | native (see the stub audit above) |

### What is left uncertain
- **Two players with a picture wider than 4:3.** Each player's view is a half-height viewport (`SetViewport` from `0x1392B9`, `0x13991F`, `0x139F06`); nothing in `d3d.cpp` stops on a viewport, but the widescreen rule that tells a view's perspective from 2D laid out in 3D (graphics.md) leaves a perspective that is neither as the game gave it and says so in the log, and only a run reaching a split screen can show whether its cameras' aspects all come through `SetFOV`. At 4:3 nothing is placed and that check can't fire.
- **The file cache on the utility drive.** Its open (vtable slot 8 of `0x1CC774`) is called virtually, and no scripted run has reached it (the race's data folder has no `radcache`); the call it would have stopped on is now provided, and its other calls (`CopyFile`, `CompareFileTime`, `FindFirstFile`) are the ones above.
- **Skinned meshes and particles** draw through vertex programs; the race decodes and draws them, but a character or effect not in that race could use a program instruction not met yet, which stops, named.
