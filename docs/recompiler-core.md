# The recompiler core

The tools in `recomp/src/` are GBTGhoulies--QilinRecomp's (v0.41.1, the same owner), by way of the Barbie recomp that this project was seeded from, brought over whole because the console, the executable format, the instruction set and the compiler generation are the same. This file says what they are, what was changed, and what is not yet known. That project's `docs/recompiler-core.md` is the long record of how each pass came to its design and of the dead ends; read it before reworking a pass.

On this game the analysis and the lift run clean (`code-analysis.md`): every function lifts and no byte of a lifted region is unknown. The decoder cross-check has been run on this game (below); so has the differential test, on Windows (below, with what that leaves unchecked).

## What is here
| File | What |
|---|---|
| `xbe.*`, `xbe_json.cpp` | The XBE loader: headers, certificate, sections, library versions, kernel thunks, a flat image. Every read is bounds-checked; a malformed file is an error message |
| `xiso.*` | The Xbox DVD file system: the game partition found at its offset in a full-disc dump or at 0, the volume descriptor, the directory trees. New in this project |
| `sha256.*` | SHA-256, to recognise the supported build (from WindWakerHD--QilinRecomp) |
| `decoder.*` | Zydis wrapped: compact instructions, cached; flags read, written and defined per instruction |
| `cfg.*`, `vrange.*` | Function discovery and control flow: linear seeds, recursive descent, switch tables with proven sizes (value-range analysis), C++ exception and SEH tables, validation that drops data decoded as code, byte coverage |
| `lifter.*` | One function to C++: registers in host locals, flags only where read, labels and gotos, `switch` for jump tables, integer, scalar SSE, x87 with precision control, string operations, direct, indirect and tail calls, C++ exception frames |
| `game.hpp`, `build.hpp` | The supported build's facts: its regions, conventions and natives (`code-analysis.md`) |
| `main.cpp` | The `qilin` CLI |
| `../runtime/guest.hpp`, `x87_math.hpp`, `dispatch.cpp` | What lifted code compiles against: the context, memory, flag and float helpers, x87 arithmetic and transcendentals, calls through the function table |

## What was changed from the sister project
- **Everything specific to its game was taken out and given one home, `game.hpp`:** the `.text` regions, the lifted and library ranges, the functions lifted or replaced one by one, the start-up roots, the C runtime's hand-written-assembly conventions, the aligned regions, the library data section. All are empty. `CfgConfig`'s defaults no longer describe any game.
- **With nothing recorded, the tools assume only what the XBE says.** The whole of `.text` is one region, and it counts as lifted, so `qilin coverage` exits 3 until every byte in it is accounted for or the regions are drawn. No function alignment is assumed.
- **The build is identified.** `qilin info` prints the file's SHA-256. Once `game::kSha256` is set, every command refuses another executable (exit 4) unless given `--any-build`.
- **The game can be given as it is:** a disc image, an extracted folder or `default.xbe`. `qilin disc` and `qilin extract` are new, as are `qilin imports` (kernel imports by name; an ordinal the kernel doesn't export is an error) and `qilin align`.
- **The coverage test now tests something:** the sister project's unit test compared a region that didn't fit the synthetic section, so it counted no unknown bytes whatever the pass did. Here it pins the exact accounting of the synthetic `.text` (the same fix is worth making there).
- **A data-pointer seed can start inside a real function's instruction and hide it** (v0.8.x, found by a run: the mini-games called `0x800C0` through a pointer and nothing had been lifted there). A data word equal to `0x800F0` seeded a function in the middle of the instruction at `0x800EE`; the real function at `0x800C0`, known only by an immediate (`push 0x800C0` at `0x80442`), was then explored only up to that false entry, judged unclean and dropped. Now an immediate pointer is always kept as a seed (before, not if it was a function at that moment, so a function dropped later was never tried again), and when one is accepted, weakly-evidenced functions whose entries its own instructions step over are evicted first (`Cfg::evict_misaligned`, once per pointer; `bound_over_misaligned`). On this game that changes exactly one function and takes the game region's unknown bytes from 67 to 23.
- The Python analysis prototype, the differential test and the checks written against that game's C runtime addresses were left behind. The differential test came over in v0.12.0 with this game's conventions (below).

## Changed for this game
- **`bt`, `bts`, `btr`, `btc` are lifted** (register and immediate bit offsets; with a register offset into memory, the bit-string form: the signed offset's high bits choose the dword). This game's C runtime reaches `strpbrk`/`strcspn`, which set and test a 256-bit table on the stack with `bts [esp], eax` and `bt [esp], eax`. A unit test checks the lifted text and the `hello` test program runs a `bts`/`bt` on a stack bit string end to end.
- **Short functions in tables of functions are found.** A 16-byte-aligned pointer in data becomes a function only if it explores to at least three clean instructions (`Cfg::clean_seed`). One or two instructions (`mov eax, imm; ret`, an adjustor thunk `sub ecx, n; jmp f`) now count when a neighbouring dword of the same table is already a function's entry: a vtable's next or previous method. Three such here (`0x70400`, `0x92DA0`, `0x141FE0`); without them their bytes were unknown and a virtual call to one would have stopped the runtime.
- **`int3; ret` is a function entry**, not padding (`Cfg::entry_ok`): a debug break (`__debugbreak(); return;`), as Pure3D's at `0xD3F10`, reached through a pointer.
- **The 16-byte rule measured:** 89.3% of the directly-called functions in `.text` are 16-byte aligned, and every one in the four aligned regions (`code-analysis.md`); the unaligned ones are XAPI's and the C runtime's, which are library regions where the rule isn't applied.
- **Declared entry points are functions** (`CfgConfig::entries`). `game.hpp`'s start-up roots and the replaced libraries' functions lifted one by one are explored as functions however the code reaches them, and kept by the validation, fragment absorption and label dropping as a called function is. Direct3D's `SetRenderState_EdgeAntiAlias` (`0x15A210`) follows the previous function's `ret` with no padding and is reached only through the complex render-state table at `0x17459C`, inside D3D's own code, which no pass scans: listing it changed nothing until this. They are seeded after the other rounds, so a declared address that is really a label can't cut its function short; `qilin lift` then stops, naming the function it is an instruction of (two such labels of `Get2DSurfaceDesc`, `0x15E9ED` and `0x15EA14`, were in the list and were taken out). A unit test covers both.
- **Tables into unaligned library code** (`CfgConfig::library_tables`, `game.hpp`'s library ranges). The data-pointer rule wants 16-byte-aligned targets, so tables into the C runtime, which packs its functions unaligned, went unseen: fmod's `_trandisp` (`0x1FE128`), through which its shared dispatcher (`0x130C18`, `jmp [ebx]` at `0x12F4D9`) reaches the computation (`0x12B174`) and its special cases (`0x12F4EC`, `0x12F527`). A dword in a data section pointing into a library range, beside another that does, is a function when it starts right after another function's end (padding, `ret`, `ret n`, or a `jmp`, whoever's) and explores clean to an exit or into a function's entry; one that is an instruction of a function (`0x12F527`, inside `0x12F525`) is lifted as a secondary entry. Found here: those two, `0x12F527`, and two scalar deleting destructors of the C runtime's exception classes in their vtables (`0x1287F4`, `0x12925E`); `0x12F4EE`, a function before, is now the tail `0x12F4EC` falls into. With them, `_CIfmod` (`0x12B16A`) lifts whole again (the boot role made it native meanwhile). A unit test covers an entry found only so.
- **Indirect calls go through a hash** (`gen::dispatch`, written into `table.cpp` by `qilin lift`). The sisters' `rt::call` binary-searches the sorted function table: for 12,314 functions about 14 dependent, badly predicted steps on every virtual call (9,531 indirect call sites and 276 virtual tail calls in this game). The hash is open-addressed (Fibonacci hashing, linear probing, at most half full): 32,768 slots, 1.26 probes a lookup on average and 10 at most. A target with no lifted body still goes to `rt::call_unlifted`. `rt::call` itself (the runtime's `dispatch.cpp`) is unchanged and serves the host's own calls; `gen::lookup` is there for it to use. The `hello` test program calls and tail-calls through a register, so ctest runs it end to end.
- **x87 constants are read at lift time.** An x87 memory operand at a fixed address in a read-only section of the executable (not writable, not code, in the file: `.rdata`), other than the kernel thunk table, which the loader writes, is the maths' constant pool. The lifter reads its bytes from the XBE and passes them to the same helper (`rt::f32_raw(0x3F800000u)`), so the compiler folds away the load, the signalling-NaN check and the operand's precision test. 5,023 of the game's 37,451 reachable x87 instructions; on four lifted files built for AArch64 (Clang 22, `-O2`) the code went from 821,460 to 810,012 bytes. It relies on the game never writing `.rdata`, which the section's flags promise.
- **The section names:** this executable's data sections (`.rdata`, `.data`, `DOLBY`, `BINKDATA`, the two images) are all in the loader's list; no data section shows as unknown code. `BINKDATA`'s pointers seed the Bink sections (`kLibDataSection`), as in GBTGhoulies.

## Hooks around the game's own functions (v0.13.0)
Where an enhancement has to adjust what the game passes or computes, `game.hpp`'s conventions name the function: `before_entry` emits `rt::before_entry(c, addr)` on entry, before the function reads its registers, and `after_return` emits `rt::after_return(c, addr)` at each of its returns, once its registers are written back. The runtime's `host/game_hooks.cpp` dispatches them (an address with no hook there stops the runtime); the difftest's harness defines both as nothing, since the original has none. In the Barbie recomp they were used after its engine's projection builder (widescreen) and before it set its language; none is recorded for this game yet. A unit test checks the lifter's output for both kinds of convention.

## Known heuristics that came from the other game
These are in the code as they were. Each is a property of that game's build that must be measured here, not trusted:
- **16-byte entries.** A pointer in a data section is a function-pointer candidate only if it is a multiple of 16, and gap seeding only tries 16-aligned starts (`cfg.cpp`). `qilin align` reports how this game's directly-called functions are aligned; if they aren't 16-aligned, both rules change before the function count means anything.
- **Section names.** The loader counts every section as code but `.rdata`, `.data` and the handful of data sections that game has (`kNonCode` in `xbe.cpp`). A data section this game has and that one doesn't will show in `coverage.txt` as a section full of unknown bytes.
- **Gap seeding in `.text` only** (`CfgConfig::gap_section`), and pointers scanned in `.rdata` and `.data` only.
- **"Implausible instruction" rules** (`Insn::implausible_reason`) describe what retail MSVC code of that game never contains.
- **The C runtime's conventions** (flags passed between x87 helpers, `__SEH_prolog`, shared epilogues) are found by the lifter refusing those functions; that game's list is in its `main.cpp` history as a guide to what to look for, at other addresses.

## Checks
- `ctest`: the unit tests (loader, decoder, CFG, lifter, runtime helpers, the disc reader with malformed images, SHA-256), the `qilin` tool run on the synthetic XBE, and the x87 transcendentals' fast paths against their slow paths.
- `tools/check/verify_decoder.py`: Zydis against LLVM on `qilin insns` listings. Needs the game and libLLVM's C API (`LIBLLVM=<path>`: a `libLLVM.so` on Linux; on Windows a `libLLVM-*.dll` or `LLVM-C.dll`, whose neighbouring DLLs are found too; Python's `ziglang` has none, it links LLVM into `zig.exe`). **Run on this game (libLLVM 23, Windows):** all 494,978 reachable instructions agree in length and mnemonic; the linear sweep's 615,021 instructions show 156 disagreements, all on bytes that are data and all of known-benign classes (Zydis rejecting `mov cs, …` 41, LLVM giving a lone `lock` 32, LLVM rejecting SAL /6, `int1`, `bound`, `mov cr0` in Direct3D's section, MPX and the like). To run it: `qilin insns <game> -o reach.txt`, `qilin insns <game> --linear -o linear.txt`, `verify_decoder.py --reachable reach.txt --linear linear.txt` (about 8 s).
- `tools/check/x87/rounding.py`, `transcendental.py`: the x87 arithmetic against exact rational results and mpmath. No game needed.
- `tools/difftest/difftest.py`: every lifted function against the original x86 under Unicorn (below). Needs the game.

## Differential test (`tools/difftest/`, v0.12.0)
The sister project's, brought over with this build's addresses; its `docs/recompiler-core.md` describes the method in full (random guest states, the original's whole call tree in Unicorn, the lifted code on an identical copy, registers, x87 state, xmm lanes and every written byte compared bit for bit, the emulator corrections, the runaway guards). It lifts everything into a shared library built at `-O2` with warnings as errors, bounds-checked and write-traced memory. It needs Python's `unicorn` (2.1) and `mpmath`, a C++23 compiler and the game:

```
difftest.py --qilin build/qilin --xbe default.xbe --work /tmp/qd --cxx g++-14 --trials 8
```

About 10 minutes for every function on the cloud workspace's two cores (v0.12.1), after a build of several minutes; `--test ADDR,...` runs some, `--reuse` keeps the built library.

**Its settings are derived, not written down** (`tools/difftest/settings.py`, read by `difftest.py` at start). `qilin lift` writes `gen/conventions.json` (the code sections, the library ranges and `game.hpp`'s conventions); `settings.py` reads it with `table.cpp` and the reachable listing and works out:
- the code pages: the page-rounded span of the code sections (`0x11000`-`0x1B8000` here);
- the C runtime's ranges for the x87 checks: the libraries inside `.text` (`0x95AD0`-`0x9C200`, `0x128740`-`0x137E30`, `0x1471A0`-`0x147280`);
- `GLUE_POPS`: every path of each `stack_glue` entry is walked to its `ret`, counting pushes, pops and constant esp adjustments (a direct call balanced, any other esp write gives up): `{0x1290E0: 2, 0x12BC60: 1, 0x12F6A6: 1, 0x12F6B3: 1, 0x12F6F1: 1, 0x12F894: 1}`;
- `RETURNS_PAST`: `returns_past_caller` (`0x12F8E2`);
- `X87_ARGS`: every path of each lifted C runtime function, up to a call, `ret` or indirect jump, with the deepest x87 register read below what it pushed: 20 helpers.

Checked against the sister project: on Barbie's XBE it gives Barbie's hand-written `GLUE_POPS` plus `0x148CB8` (the glue `returns_past_caller` names, which pops too) and a superset of its 17 `X87_ARGS`. `python tools/difftest/settings.py gen insns.txt` prints them on their own.

**This game (round 2): 12,314 functions, 73,872 trials, 17 mismatched trials in 7 functions, none from the lifter as far as read.** Run on Windows (`--trials 8 --jobs 2 --build-jobs 2`, at low priority), the library built by zig's Clang 22 (`--cxx` a one-line `python -m ziglang c++ %*` batch file; `difftest.py` builds a DLL there, without `-fPIC`, and gives its trial threads a 255 MB stack, Windows' limit for `threading.stack_size`). 7,880 functions completed at least one matching trial; in 4,430 every trial faulted in both alike or hit the budget. The seven:
- **The x87 exception bits** (`0x226B0`, `0x43E70`, `0x17E8BA`): `fnstsw ax` gives `ax` with bit 2 (zero divide) set in the original, clear lifted. The lifted `fpsw` keeps the condition codes, not the sticky exception bits. The game tests only `ah` after `fnstsw` (1,715 sites); the only reads of the low byte are the C runtime's three `and ax, 0x20` (precision) checks (`0x12F6C4`, `0x12F71D`, `0x130D23`), which only decide whether to raise a math error. A known, accepted difference; the test could compare `ax & 0xFFC0` there.
- **A saved flags word below the stack** (`0x196C70`, `0x19ACC0`): one byte 32 to 128 bytes below the entry esp, `0x46` in the original and `0x02` lifted: the low byte of an EFLAGS image (ZF, PF) written in a callee's frame. Not followed further; it is outside the function's own frame, where the harness compares every written byte.
- **`0x112F90`**, a this-adjusting thunk (`sub ecx, [ecx-4]; sub ecx, 0x20; jmp 0x10B5B0`): the x87 TOP and the callee's stack frame differ after a trial that gave st0. Not followed further.
- **`0x12A124`** (the C runtime): the x87 tag word differs in one bit after a run through its control-word path. Not followed further.

None involves the indirect-call dispatch or the read-only constants (v0.14 changes in this round): `0x226B0` folds several read-only constants and matches in everything but that exception bit.

Not run here: Linux and GCC 14, an ARM64 host, a UBSan build (`--sanitize`), and mutation checks. The run took one pass with the default seed; the float-heavy variants (`--variants 4`) weren't run.

The sister project's results, for its build, follow.

**Result in the sister project (Barbie, v0.12.0): 6,772 functions, 40,632 trials, 0 mismatches.** 4,264 functions completed at least one matching trial; in the rest every trial faulted in both versions alike (random pointers) or ran past the instruction budget. The first run had 23 mismatched functions. One was a lifter bug, the rest were the test:
- **Lifter: exp's overflow path trapped.** The x87 maths' range check before `f2xm1` (`0x148D06`) jumps, out of range, to glue (`0x148CB8`) that drops its own return address and runs the shared error path in its caller's frame, returning to the caller's caller. Lifted, the caller (`exp`, `0x152278`) found its callee back somewhere other than the call site and trapped. `Conventions::returns_past_caller` now names such helpers; a call to one accepts that return when esp is where the caller's own `ret` would leave it, and the caller returns too. The other caller (`0x148BD6`) is in an orphan function that isn't lifted.
- **`rdtsc`** (7 functions): the harness trapped on it, where the reference has a clock that restarts every trial. The harness now has the same clock.
- **`fprem` with operands far apart in exponent** (`0x147830`, the C runtime's `fmod` loop): Unicorn's remainder is wrong (1 mod 3.3e-38 gave 0); the lifted code's was exact. Both emulators now get the exact remainder and quotient bits, a complete reduction, which is the lifted code's specification.
- **`fyl2x` after `fldln2`** (`0x16D8C0`, `log`): the reference computed with the original's 64-bit ln 2, the lifted code holds the double. The reference now rounds the operands to double first, which is what the lifted registers hold, so it checks the specification.
- **Random heap doubles near 1e-154** (`0x23420`, a vector normalise): their squares leave double's exponent range, which the original's 15-bit exponent keeps. The check the C runtime already had (a register outside double's range after an x87 instruction skips the trial) now also covers the function under test. Real game data never comes near.
- **The x87 operand helpers** (3 functions) were run with an empty stack half the time: now listed in `X87_ARGS`. **NaN against NaN** in an x87 register (`fprem` of infinities) counts as `pass-nan`, as in xmm lanes.
- **Entries that run in another function's frame** (10): the secondary entry points and the parent's code past a `__finally` block that the CFG split off (`call __SEH_epilog; ret` tails), which return through a frame a trial can't build. `qilin lift` now writes them out (`gen/secondary.txt`, `gen/tail_only.txt`); a stack imbalance there that isn't a fault in both counts as `fragment`.

**Only the code is executable** (v0.12.1). Both emulators map everything outside the code pages read and write, not execute. A trial whose random state sends the original to a random address (a return address its own buffer overrun replaced, a call through a random pointer) now faults there, as the lifted code traps there. Before, the original ran on through whatever data was mapped, and once, in a float-heavy run, stored through an instruction whose write Unicorn's hook doesn't report: the two memories differed afterwards, and a two-instruction getter later in the batch (`0xC64E0`) read a different word in each. It didn't recur on its own or with its batch, since which trials run depends on the per-function time cap.

A second run, float-heavy heaps included (`--variants 4 --trials 16 --seed 2`): 108,258 trials, 4,777 functions exercised, that one mismatch, which led to the change above; the default run after it: 40,632 trials, 0 mismatches, in 10 minutes (no time spent running data).

## Speed
The goal is for a Pi 4 class ARM board to run the game well at native resolution. So the work went where a profile said the time goes, and every change keeps the game's behaviour bit for bit.

**How it was measured.** An outside sampling profiler (not in the repository) ran the MSVC release build (no checked memory) on the headless `--virtual-time` press script that reaches a race. It sampled the game thread every 250 µs over frames 3300 to 4200, which is the race. Virtual time makes the run the same every time, so the game thread's cycle count over those 900 frames can be compared between builds. Other builds running on the machine add a few percent of noise, so each figure below comes from two or more runs.

**Where the time went** (main before this work, 2430ad2, 33.8 million cycles a frame):
- lifted code's own instructions: about 26%;
- the x87 helpers: about 12%, all called out of line (`fmul` 3.7%, the double-double division in the sine and cosine slow path 2.3%, `fadd` 1.9%, `fld32` 0.8%, the sine and cosine kernels and reduction about 3%);
- indirect-call dispatch: 1.8%;
- `memcpy` in the renderer's texture and vertex staging: 10%;
- heap work: 8%;
- the Vulkan driver: 7%;
- the rest of the renderer: about 20%;
- audio: 3%.

In the menus, Bink's MMX decoder (`0x1AE840`) takes 11%.

**The x87 helpers' common cases are inline** (`guest.hpp`). In functions thousands of lines long, MSVC's inliner runs out of budget. So `rt::fmul` and the like were calls at about 15,000 sites, and the `std::isfinite` inside each was itself a call into the C runtime. Now `fadd`, `fsub`, `fmul`, `fdiv` and `fsqrt` first test for the common cases:
- 24-bit precision, with 24-bit operands and a finite result;
- 53- or 64-bit precision, with no NaN.

Those cases take a few instructions and are always inlined (`QILIN_HOT`). The rest call the full version (`QILIN_COLD`). `finite64` is a bit test. The results are the same by construction: the fast cases are exactly the ones where the full version did the same arithmetic.

**Sine and cosine remember their slow path** (`x87_math.hpp`). Within 2^-20 of a multiple of pi/2, the fast range reduction can't decide, and the slow path takes over (Payne-Hanek and fifteen double-double divisions). Every frame, the game's rotation matrices call `fsincos` with arguments that end up on that slow path. Each thread keeps the last 64 slow results, keyed by the argument's bits. A remembered result is the one the slow path gave for those bits.

**The x87 stack is in locals** (`lifter.cpp`: `plan_x87`, `sync_x87`). Before, ST(k) was `c.st[(ftop + k) & 7]`: an indexed load or store in the Context at every operand. Any guest store through a byte pointer may alias it, so the compiler kept it in memory. Now, where each instruction's stack depth is known at lift time, ST(k) is a local whose name is fixed at lift time. The depth is relative to entry, or to the last call, since a callee may push a result. The tags are a local, rotated to match.
- A forward pass works out the depths. A weighted union-find ties a call's base to the path it meets.
- After emission, two more passes decide the stores and loads. A forward pass finds the registers written since the last call, which are stored at calls and exits. A backward pass finds the ones read before being written, which are loaded at entry and after calls.
- Some functions keep the stack in the Context, and the emitter starts them again in that mode: paths that meet at different depths, `fsincos` and `fptan` (which push only in range), `fnsave`/`frstor`, `fincstp`/`fdecstp`, and MMX.

2,531 of the game's 2,543 x87 functions use locals. Tests cover the lifter's text for a float function, a value kept over a call, and a loop and `fsincos` that stay dynamic. The `x87` program lifts, builds and runs end to end.

**Results** (main after the merge, e170c3a, compared with this work on top of it):
- Race, game thread: 21.4 billion cycles for 900 frames (23.8 million a frame) before. 20.1 with only the runtime changes. 19.4 with the lifter change as well (21.5 million a frame): 9.6% less. On 2430ad2 the runtime changes alone took it from 30.4 to 23.6. The frames dumped every 300 are identical (14 of 14).
- Difftest (`--trials 8`): 73,914 trials, with the same 17 failures in the same 7 known functions as before.
- AArch64 (zig's Clang, `-O2`), `.text` of the four lifted files with the most x87 arithmetic (`lifted_001`, `016`, `018`, `060`): 2,391,916 bytes before, 2,073,748 with the runtime changes, 2,025,876 with both (15% less). Compile time of `lifted_060`, the largest file: 20.7 s before, 16.3 s after.
- MSVC x64, `lifted_060`: `.text` went from 601,491 bytes to 784,637 (876,086 without the lifter change), and compile time from about 17 s to 24 s. Inlining the helpers' fast paths costs size where MSVC had left them as calls, and buys the time saved above.
- Generated source: 58.4 MB before and after.

**Left, by the profile:**
- the renderer's staging copies and heap churn: about 20% of the race, runtime work;
- keeping registers across calls that don't touch them (per-function clobber summaries);
- Bink's MMX registers in locals, as the x87 ones now are.

## Next
All of the steps (the first analysis, `game.hpp`, the decoder cross-check, coverage to zero, every function lifting, the differential test) are done. Left: the difftest under UBSan, on Linux/GCC and an ARM64 host, and mutation checks on this build; the four unexplained difftest mismatches above (`0x196C70`, `0x19ACC0`, `0x112F90`, `0x12A124`).
