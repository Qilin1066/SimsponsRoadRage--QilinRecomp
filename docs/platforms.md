# The downloads: Windows, Linux, Raspberry Pi and macOS

The first were released with v0.2.0, the first version in which the game runs. The packaging came over from BarbieWildHorseRescue--QilinRecomp with the seed, and CI builds and checks every download on every push.

The game's code may never be distributed (it is made from the disc), so each download carries everything but that code, and the player's own computer recompiles their `default.xbe` and compiles the result. One launcher does it on every system: `tools/player-kit/launcher`, Toy Commander's (ToyCommander--QilinRecomp's, the master copy), copied unchanged, as GBTGhoulies--QilinRecomp and BarbieWildHorseRescue--QilinRecomp have it. It names no game; what it knows about this one is the download's `kit/game.txt`, written by `tools/player-kit/games.sh`, and what the player's folder is, `qilin identify` says. `launcher/ADOPTING.md` is the contract: the `game.txt` keys, the identify contract, what a project provides, and `LAUNCHER_VERSION` (this copy: 3), which says how far behind the master a copy is. A fix to the launcher belongs in the master and is copied out again.

| System | Download | Compiler | Notes |
|---|---|---|---|
| Windows 10 (1803) or 11, x64 | `SimsponsRoadRage--QilinRecomp-X.Y.Z-windows-x64.zip`, `Play Road Rage.exe` | LLVM-MinGW 20261104, bundled (`trim-toolchain.sh`) | unsigned: SmartScreen's "More info, Run anyway" once |
| Linux x86-64 and ARM64 | `-linux-x86_64.tar.gz`, `-linux-arm64.tar.gz`, `Play Road Rage` | zig 0.17.1, bundled: its own libc++, the system's glibc (2.35 or later) | menu entry from the launcher; needs a Vulkan 1.3 driver |
| macOS 14.5+ (Xcode 16's tools need it), Apple silicon and Intel | `-macos.dmg`, `Road Rage.app` (universal) | Apple's clang from the Command Line Tools, which the launcher offers to install | MoltenVK v1.4.2 inside the app; signed ad hoc: "Open Anyway" in Privacy & Security once |

The files are named `Road Rage` (as the clone's `Play Road Rage.bat` is) because the game's whole name has a colon, which Windows doesn't allow in a file name; the READMEs use the whole name. The archives carry the repository's name, with its "Simspons" spelling.

## What the player gives it

An extracted disc: the folder holding `default.xbe`, the game's `.rcf` archives and its `art`, `movies` and `sound` folders (`input=folder` in `game.txt`; about 310 MB), made with extract-xiso or xdvdfs.

A folder rather than the disc image because the runtime reads the game's files from that folder while it runs (`qilin_run <folder>`; `kernel_io.cpp` maps the disc onto it). Taking the image would mean a first step extracting all of it into `work/` (a second copy on the player's disk), and a player who already has an extracted folder couldn't use it. `qilin identify` makes the image case plain instead: a folder holding an Xbox disc image, or the image itself, is told to be extracted first, and a folder one level above the extracted disc is told which folder to choose.

The launcher runs `qilin identify <folder> --json --build "The Simpsons: Road Rage (USA)"` (`recomp/src/identify.cpp`) when the folder is chosen and at every start:

| Exit | When |
|---|---|
| 0 | the certificate's title ID is 45410013 (EA-019) and the XBE's timestamp 1004156422 (27 October 2001): the USA release |
| 3 | another title ID (the message names the game the certificate names, its regions and ID, and what this download is for), or the same title ID with another timestamp (another release: its regions and build date, and the one needed) |
| 2 | no such folder; a disc image, chosen itself or lying in the folder; another file; no `default.xbe` (any case), with the folder inside that has one if there is; an XBE that doesn't parse; one of the disc's folders missing (any case) |

`title`, `id` (the certificate's title ID, as "EA-019") and `version` (the certificate's version: 1 on the USA disc) describe what was chosen. Nothing is written; only `default.xbe` is read, or a candidate image's file system.

## The build on the player's computer

`game.txt`'s one step is `{qilin} lift {input} --out {gen}` (`qilin` finds the folder's `default.xbe` whatever its case): 12,319 functions into 66 files (58 MB; the largest 2.9 MB) in about ten seconds. The launcher compiles every `.cpp` there with `build-flags.txt`'s flags (`-O2 -std=c++23 -ffp-contract=off -fno-fast-math`, the same floating-point rules as `qilin_run`, plus this processor's `-march=native` or `-mcpu=native`; on x86-64, `-mllvm -fixup-byte-word-insts=false` too, which keeps Clang's byte-load pass from a miscompile, docs/recompiler-core.md) and links them with `kit/lib/libroadrage_kit.a`: the runtime's start-up and dispatch (`roadrage_kit_main`) and every library they need, SDL3 and volk included. `compile_memory_mb=800`, measured (v0.2.0) on the largest lifted file, `lifted_060.cpp`, compiled alone at the kit's flags on a desktop PC (x86-64, Windows): 573 MB and 16 s with zig 0.17.1's Clang (the Linux downloads' compiler; it adds debug information), 169 MB and 8 s with LLVM-MinGW 20261104's (the Windows download's); the whole lift, one file after another, takes under three minutes with LLVM-MinGW. The margin allows for ARM64's code generator, which hasn't been measured: a 2 GB Raspberry Pi compiles one or two files at a time. Barbie's figure, 1300, was for files twice the size. The game is started as `work/RoadRage[.exe] <folder>`, in the download's folder; its output goes to `work/run.log` and `work/run-errors.log`. Saves and settings stay in the runtime's own folder, `qilin/roadrage` in the system's per-user data folder, which is the launcher's too (the chosen folder in `launcher-disc.txt`, the object cache in `build-cache`).

There were no downloads before the launcher, so `game.txt` has no `old_files` or `old_input_file`.

All the tools and the runtime take UTF-8 paths, reading Windows' command line as UTF-16 (`recomp/runtime/command_line.hpp`), so a disc folder or user name outside the system's code page works.

## How each is built and checked (CI)

- **Windows** (`.github/workflows/player-kit.yml`, `tools/player-kit/package.sh`): cross-compiled on Ubuntu with llvm-mingw (`mingw-cross.cmake`); the kit's archive merged by an MRI script (`merge.cmake`) and linked with stand-ins for the lifted code (`roadrage_kit_link_check`); the game's icon (`game_icon.rc`, the launcher's) is `kit/lib/icon.o`; a 16 MB main stack. The workflow unzips the result and checks its layout against `kit/files.txt`.
- **Linux** (`player-kit-linux.yml`, `package-linux.sh`): built on Ubuntu 22.04 (x86-64 and ARM64 runners) with the zig the download bundles (`zig cc`/`zig c++` with `-mcpu=baseline`), so the archive's libc++ is the one the player's link uses and glibc 2.35 is the floor. SDL's own Wayland protocol headers come before the system's (`-iquote`), as zig searches `/usr/include` first. The launcher's tests and `qilin_tests` run with the bundled zig; `smoke-linux.sh` unpacks the tarball and checks the layout, compiles and runs a C++23 program with `build-flags.txt`, links the kit with an empty function table and runs it (it must stop with its usage), runs `qilin identify` on stand-ins, and checks every program's glibc symbols and libraries.
- **macOS** (`player-kit-macos.yml`, `package-macos.sh`, `macos.cmake`): universal (`arm64;x86_64`), the archive merged by Apple's `libtool`, `build-flags.txt` with each processor's own flags (`native.arm64`, `native.x86_64`, `ldflags.<arch>`). The app holds the launcher, MoltenVK's own `libMoltenVK.dylib` (pinned by SHA-256; the launcher starts the game with `DYLD_FALLBACK_LIBRARY_PATH` and `SDL_VULKAN_LIBRARY` pointing at it), the kit and the licences, and is signed ad hoc. `check-macos.sh` runs on Apple silicon and Intel: the layout, `lipo`, `codesign --verify --deep --strict`, `files.txt`, `qilin identify`, and a stand-in game compiled with Apple's clang and the kit's flags, started (it must stop with its usage).
- On a `vX.Y.Z` tag each workflow attaches its files to that release, creating it if none of the others has yet. The first tag is v0.2.0.

## Raspberry Pi

The Linux ARM64 download, built on the Pi itself. Vulkan 1.3 for the Pi 4 and 5 came with Mesa 24.3 (Raspberry Pi OS Trixie); the launcher checks the driver before building and says to update an older system. It needs the 64-bit Raspberry Pi OS (the README says so first, with `getconf LONG_BIT`). The first build compiles the whole game on the Pi: measure it there.

## Not in this pass

The iPad ("Play on iPad" from the Mac app, which Toy Commander has): the launcher shows it only where the app carries `Contents/Resources/ios-kit`, which this download doesn't. It would need the runtime ported to iPadOS first.

## What only a player's run can confirm

**Checked on the development PC (v0.2.0, Windows 11, x86-64):** the Windows download built exactly as CI builds it (`package.sh`, with the Windows-hosted LLVM-MinGW 20261104 standing in for the Linux-hosted one: the same compiler release), unzipped and its layout checked against `kit/files.txt`; then the launcher's own build (`build_game`, from `launcher/build.cpp`, driven without the window by a scratch program) on an extracted disc: `qilin identify`, the lift, 64 files compiled with the bundled compiler at 12 at once and linked with `libroadrage_kit.a` into `work/RoadRage.exe`, in about 30 s; the identity afterwards up to date. That `RoadRage.exe`, started headless and muted under `--virtual-time` with the race press script (`docs/runtime.md`), went through the movies and menus into a race, as `qilin_run` does, for 3,600 frames. Not checked there: the launcher's window, its folder chooser, Play, and the game in a window with sound.

Everything else: the launcher's window, folder chooser and drag-and-drop on each desktop; a whole first build and the game starting from it on each system (CI builds and links only stand-ins); the menu entry and shortcut; an update from one release to the next; Gatekeeper's "Open Anyway"; and the time and memory of a first build on a Raspberry Pi 4 and 5.
