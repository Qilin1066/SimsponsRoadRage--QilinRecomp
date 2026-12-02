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
`qilin lift`: **12,314 functions, all of them lift** (game 3,192, radical 4,276, pddi 556, eh-funclets 1,510, static-init 1,726; by reach XAPI 145, the C runtime 485, Bink 247, XGraphics 18; and 159 functions of Direct3D (134), DirectSound (24) and XPP (1) lifted one by one, `kLiftedLibraryFunctions`; the counts include the 12 secondary entries inside lifted functions). 69 call targets have no lifted body and get stubs that stop the runtime, named: DirectSound (37), Direct3D (21) and XPP (9), which their native replacements provide, and two of the natives below. Every address in `kStartupRoots` and `kLiftedLibraryFunctions` must be a function's entry, or `qilin lift` stops (`recompiler-core.md`): Direct3D's complex render-state setters are reached only through their table at `0x17459C`, in D3D's code, and are found because they are listed. Since then fmod's table into the C runtime is read too (`recompiler-core.md`, library tables): 12,315 functions with `_CIfmod` native, 12,319 when it is lifted again; the differential test (`recompiler-core.md`) ran before that change.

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
