# SimsponsRoadRage--QilinRecomp

**Road Rage plays on Windows, macOS, Linux and iPad / iPhone (iOS).** The Mac launcher's **Play on iPad** action can build and install each game on an iPhone or iPad from your own copy. See [the iOS setup](docs/platforms.md#the-ipad-and-iphone).

One original Xbox static recompilation project for five games, one of them in two releases and Road Rage also as its E3 2001 demo. The downloads can each build and launch **The Simpsons: Road Rage** and the experimental titles from a list of games. The project targets portable C++23 with a Vulkan 1.3 renderer for x86-64 and ARM64. Macs run Road Rage through MoltenVK. The reference for low-end hardware is a Raspberry Pi 4–class board.

It has the same requirements and scope as its sister projects, down to the same settings menu: [GBTGhoulies--QilinRecomp](https://github.com/Qilin1066/GBTGhoulies--QilinRecomp) and [BarbieWildHorseRescue--QilinRecomp](https://github.com/Qilin1066/BarbieWildHorseRescue--QilinRecomp) (the same console, and the models: this repository was seeded from Barbie's), [ToyCommander--QilinRecomp](https://github.com/Qilin1066/ToyCommander--QilinRecomp) (whose launcher the downloads share) and the other QilinRecomp projects. ("Simspons" is the repository's spelling; the game is The Simpsons.)

> **No game data is included, and none ever will be.** You need your own copy of each game. The Road Rage player kit uses the USA release (EA-019). The tools read your disc image, or the files extracted from it, from a path you give them. `.gitignore` keeps game files and generated output out of the repo.

## Your disc

**Expanded disc inputs.** The launcher accepts Xbox ISO and XISO images, extracted folders, and the `default.xbe` within an extraction. Road Rage's USA release is verified. Its PAL release is recognized for identification, and the separate Hit & Run builds (PAL and USA/Japan) are experimental.

**Supported releases** (`recomp/src/game_builds.hpp`):

| Game | Release | Product (title ID) | `default.xbe` built |
|---|---|---|---|
| The Simpsons: Road Rage | USA | `EA-019` (`45410013`) | 27 October 2001 |
| The Simpsons: Road Rage, E3 2001 demo | alpha development kit's build, `simpsons.xbe` | none (its certificate has no title ID) | 12 May 2001 |
| Crash Tag Team Racing (experimental) | USA | `VU-065` (`56550041`) | 18 August 2005 |
| Dark Summit (experimental) | USA | `TQ-004` (`54510004`) | 26 October 2001 |
| Scarface: The World Is Yours (experimental) | USA, Europe | `VU-063` (`5655003F`) | 4 August 2006 |
| The Simpsons: Hit & Run (experimental) | PAL, version 2 | `VU-021` (`56550015`) | 3 September 2003 |
| The Simpsons: Hit & Run (experimental) | USA, Japan, version 1 | `VU-021` (`56550015`) | 24 July 2003 |

**Road Rage's releases** (`recomp/src/build.hpp`, `kBuilds`):

| Release | Title ID | Certificate regions | `default.xbe` | This port |
|---|---|---|---|---|
| **USA**, `EA-019` | `45410013` | 1 (North America) | built 27 October 2001, SHA-256 `ffd49eb830977e2dad636792626e31da44718b68385ee3cf22d0c73e9b459410` | ✅ supported (pinned by its SHA-256) |
| PAL | `45410013` (assumed: no disc read; EA's PAL releases sometimes have their own) | 4 (the rest of the world) | not read yet | ⚠️ recognised, can't be built yet |

Another release of Road Rage is recognised by its certificate (title ID and game regions), but it can't be built yet: this port officially supports the USA release, and the game still needs some addresses the runtime knows only in the USA build (`recomp/src/game.hpp`, `kRuntimePinned`). `qilin identify` names it as such, with its `default.xbe`'s SHA-256, timestamp, title ID and regions (exit 3, `"build"` and `"checked": false` in its JSON); `qilin lift` goes as far as it can and lists what it found and what is missing. A `default.xbe` with the USA certificate whose SHA-256 isn't the USA one is refused as changed or damaged: extract it from your disc again. `qilin_run` runs only the `default.xbe` the game was built from (the SHA-256 the lift records in `gen/build.cpp`).

**Please report another release:** open an issue with what the launcher or `qilin identify <folder> --json` says (its SHA-256, timestamp, title ID and regions), and if you build from source, the end of what `qilin lift <folder>/default.xbe --out gen` prints. That is what's needed to describe and pin it.

**Saves:** the game's saves are kept by the certificate's title ID (`hdd/partition1/UDATA/45410013/` in the data folder), so a release with the same title ID uses the same save folder as the USA one. Whether it accepts the USA release's saves depends on its certificate's signature key, which the game signs its saves with. A release with another key would take the USA saves for damaged ones, so back the folder up before trying one. (The experimental games are known by their SHA-256 alone.)

**What to choose:** on Windows, Linux and macOS, select your Xbox disc image (`.iso` or `.xiso`), its extracted folder, or the `default.xbe` in that folder. The folder contains `default.xbe` and the `.rcf` archives and the `art`, `movies` and `sound` folders. The launcher extracts images once on your computer.

**Check your dump:** `default.xbe`'s SHA-256 (Road Rage's USA release and the experimental games: the tables' builds, [below](#games)), else Road Rage's certificate title ID and regions, and the disc's folders. `qilin identify <disc> --json` checks it (the launcher runs it when you choose the disc) and prints `This is The Simpsons: Road Rage (USA), EA-019 (built 27 October 2001): the right disc.` (an experimental game's ends `recognised for analysis.`). Another game is named from its own `default.xbe` ("This Xbox disc image is <game> (<region>, <ID>, version <n>), not The Simpsons: Road Rage. This download is for …"); another release of Road Rage as "… The Simpsons: Road Rage (PAL), EA-019 version <n>: a release this port knows by its certificate (SHA-256 …, timestamp …, title ID 45410013, regions 4 (Europe)); it officially supports the USA release. It can't be built yet: … Please report it with its SHA-256."; a changed one as "… isn't the one this port was checked against: its SHA-256 is …, not …. It has been changed (patched) or damaged: extract it from your disc again.".

## Games

| Game | Xbox build | Progress |
|---|---|---|
| The Simpsons: Road Rage | USA, EA-019 | Playable into a race |
| The Simpsons: Road Rage, E3 2001 demo | alpha development kit's build | Played a round: took a passenger on board, time up, high scores |
| Crash Tag Team Racing | USA dump, VU-065 | Entered the 3D park and moved Crash on foot |
| Dark Summit | USA, TQ-004 | Reached First Cut campaign gameplay on Windows |
| Scarface: The World Is Yours | USA/Europe dump, VU-063 | Reached the opening mansion firefight and moved Tony |
| The Simpsons: Hit & Run | PAL, VU-021 | Entered Springfield and moved Homer during Talk to Marge |
| The Simpsons: Hit & Run | USA/Japan, VU-021 | Entered Springfield, drove the family car and saved |

Run `qilin games` for build keys. The tool selects the matching build from `default.xbe` by SHA-256. On Windows, **Analyse game.bat** accepts any registered disc and writes to `analysis-out/<game-key>/`. See [multi-game development](docs/multi-game.md) for commands and lift results.

Hit & Run supports the PAL executable (VU02102E, version 2), whose `default.xbe` SHA-256 is `b9b4da3aae7cb642906e334eb49ac6a13e54927c17c6f427431feb10b1a219f4`. The previously recorded media-patched copy (`7fdc5280…d7117e9`) is also accepted. VU-021 / title ID `56550015` is shared with the USA/Japan release (VU02101K, version 1), which has its own profile, `hit-and-run-usa`: `8524f4c650cb29f75286ae997fc83c06113ce6564ed5f58ed98f56ae5674e130`, or its media-patched copy (`8f24bd16…ef0337ab2`). See [Hit & Run executable identification](docs/multi-game.md#hit--run-executable-identification) for the checksum investigation.

## Road Rage features

The settings are in the game's own menu (F1 or Esc; on a controller, Back and Start together).

Something wrong? [Troubleshooting](docs/troubleshooting.md) says what the messages mean and what helps.

In F1, tick **Original** to compare the original picture with your current display settings. Untick it to restore your settings.

### Picture

- **Widescreen and ultrawide** — 4:3, 16:10, 16:9, 21:9 and 32:9, or the screen's own shape; every camera sees more at the sides rather than stretching.
- **HUD placement** — on screens wider than 4:3 the HUD sits at the screen's edges, in the middle 4:3 or stretched as the game draws it; or moved in from the screen's edges, each corner of it together, by insets you choose (Custom, 0–25%).
- **Higher render resolution** — 1× to 6× the original 480 lines, or matched to the window's size.
- **SMAA, AMD FSR 1 and FSR 3** — SMAA anti-aliasing, FSR 1 upscaling with adjustable sharpness, and FSR 3's temporal anti-aliasing and upscaling of the 3D scene (the HUD drawn whole after it), with frame generation.
- **Anisotropic filtering** — 2× to 16× on the 3D world's textures, with the HUD, text and map left as the console filters them.
- **CRT look** — optional scanlines and phosphor stripes, besides sharp whole-multiple scaling, fit or fill.
- **Texture packs** — replacement textures loaded from the data folder, and the game's own textures saved out to make them.

### Performance

- **Higher frame rates** — 60, the display's refresh rate (120, 144, 240 Hz) or unlimited, with the game stepping by real time.
- **Low latency** — vsync off, or vsync with at most one frame waiting; a frame-time graph on F3.

### Play

- **Controllers** — any controller SDL3 knows (Xbox, PlayStation, Switch and others), up to four, with rumble (its strength set, and tried, in the menu) and a stick dead zone and sensitivity of your choice; Windows' XInput is read directly when SDL sees none, for the game and the settings menu alike.
- **Touch** — on a phone or tablet with no controller connected, touch the screen for a controller drawn on it: steer wherever your left thumb lands, look round with the right (a tap there clicks that stick), and slide between buttons. Size, strength, a left-handed layout and turning them off are in the menu, which works by touch too. On a computer with a touch screen, set them to **Always**.
- **Keyboard** — plays controller 1, with keys rebound in the menu; or player 2, 3 or 4, so two people can play with one controller and the keyboard.
- **Pause by itself** — if you turn it on in the menu, the game pauses when you leave its window or controller 1 is unplugged.
- **Screenshots** — F12 saves the picture as a PNG in `screenshots/` in the data folder, as the window shows it.
- **Rebinding** — the menu's Controls page sets each control's keys and controller button (or stick direction or trigger): click it, then press the new one; Esc cancels and **Back to the defaults** resets them all.
- **Sound** — 5.1 surround or stereo, on the sound device you choose; muted while another window is in front, if you like.
- **Windows, Linux, Raspberry Pi and macOS** — downloads with a launcher that builds the game from your copy; the Mac app can also build it for an iPad or iPhone.

## Road Rage status

**It plays from start-up into a race.** The game runs without a stop from power-on through the Bink movies, the title screen, the front end's menus (driver, starting location) and the loading screen into a race, which plays with pictures and sound. Widescreen reaches every camera, the F1 settings menu acts on this game, and F9 writes a capture of the next frames for bug reports.

| Part | State |
|---|---|
| Disc image reader (full-disc dump, game partition or split image) | ✅ tested on synthetic images, malformed ones included |
| XBE loader, the supported build recognised by SHA-256 | ✅ reads the game; the USA release's hash is recorded |
| x86 decoder (Zydis, vendored) | ✅ agrees with LLVM on all 494,978 reachable instructions |
| Function discovery, control flow and byte coverage | ✅ `.text` mapped into regions with evidence; no unknown byte in lifted code, every jump table in it proven ([`docs/code-analysis.md`](docs/code-analysis.md)) |
| Lifter, x86 → C++ | ✅ all 12,322 functions selected by the Road Rage profile lift, including Bink |
| XDK functions named (XbSymbolDatabase) | ✅ 315 (Direct3D 8, DirectSound, XAPI, XGraphics) |
| Differential test against the original x86 | 196,931 trials, zero unexplained mismatches. Of 12,322 selected functions, 8,642 completed at least one ordinary matching trial ([`docs/recompiler-core.md`](docs/recompiler-core.md)) |
| Runtime: kernel, scheduler, file system; `qilin_run` | ✅ the game starts at its lifted entry point and runs into a race |
| Renderer (Vulkan 1.3), audio engine, window, controllers, sound output (SDL3) | ✅ driven by the game |
| Direct3D (XDK 4034) | ✅ native over the renderer, ported to this build ([`docs/graphics.md`](docs/graphics.md)) |
| DirectSound (3936) | ✅ native over the mixer, with 3D positioning ([`docs/audio.md`](docs/audio.md)) |
| Controller library | ✅ native, checked against XDK 4034 |
| Bink movie player | ✅ lifted, as GBTGhoulies does |
| Settings menu and settings file | ✅ widescreen (Hor+ on every camera, the HUD placed by the HUD setting), frame rate, SMAA and FSR, sound device, the game's language; render resolution (1x–6x) and anisotropic filtering (the 3D world's textures only) checked on this game; texture packs and dumps (`textures/` in the data folder) |
| F9 captures | ✅ the next 12 frames, their draws and the render targets they sample, in `captures/` in the data folder |
| Downloads for Windows, Linux (x86-64, ARM64) and macOS, with the shared launcher | ✅ built and checked by CI on every push; the Windows one built the game from a disc on the development PC and that build ran into a race headless; none yet run by a player |

## Playing

### Downloads

Each release on the [Releases page](https://github.com/Qilin1066/SimsponsRoadRage--QilinRecomp/releases) has a download for each system:

| System | Download | Then |
|---|---|---|
| Windows 10 or 11, 64-bit | `SimsponsRoadRage--QilinRecomp-<version>-windows-x64.zip` | unzip it, double-click **Play Road Rage.exe** |
| Linux x86-64 (glibc 2.35 or later) | `SimsponsRoadRage--QilinRecomp-<version>-linux-x86_64.tar.gz` | unpack it, double-click **Play Road Rage** |
| Linux ARM64: Raspberry Pi 4 or 5 (64-bit Raspberry Pi OS, Trixie or later: its driver has Vulkan 1.3) | `SimsponsRoadRage--QilinRecomp-<version>-linux-arm64.tar.gz` | the same |
| macOS 14.5 or later, Apple silicon or Intel | `SimsponsRoadRage--QilinRecomp-<version>-macos.dmg` | drag the app onto Applications and open it; the first time, Privacy & Security's **Open Anyway** |
| Android 13 or newer, ARM64, Vulkan 1.3 | `SimsponsRoadRage--QilinRecomp-<version>-android.apk` | install it, add a disc image or folder of any of the games, tap **Build game** (**On Android**, below) |

Choose an Xbox disc image or its extracted folder, or drag either onto the window. An image split in parts (`.1.iso` and `.2.iso`, or `.001`, `.002` and so on) works too: keep the parts together in one folder and choose the first. An image inside a `.zip`, `.7z` or `.rar`, or in a compressed format such as CSO, CCI or CHD, has to be unpacked to an ISO first. The first start builds the game from it on your computer, in a few minutes (longer on a Raspberry Pi); after that, **Play** starts it. Each download's `README.txt` has the details, the controls and where saves go. Windows and Linux bring their own compiler (LLVM-MinGW, zig); a Mac uses Apple's command line tools, which the app offers to install. A graphics driver with Vulkan 1.3 is needed everywhere. The game's code is built from your copy and never distributed. [`docs/platforms.md`](docs/platforms.md) describes the downloads.

### On Android

Each release has an Android app, `SimsponsRoadRage--QilinRecomp-<version>-android.apk`, that builds the games on the phone or tablet itself from your own discs: no PC is needed. One app takes all of them (the table above). It needs Android 13 or newer on ARM64 with a Vulkan 1.3 driver. Play with a game controller, or by touch: touch the screen and a controller is drawn on it, its size, strength and side set in the settings, which the cog at the top opens. Copy the APK to the device and open it to install it (Android asks you to allow installs from the app you opened it with). In the app (**The Simpsons: Road Rage**), **Add a game from a disc image** takes your `.iso` (all the parts together, if it is split: hold one down until it is ticked, then tap the others), and **Add a game from a folder** the folder you extracted a disc into, the one holding `default.xbe`. The app sees from the disc which game it is, says so if it isn't one it can build, checks that there is room, and copies the disc's files in. Then **Build game** recompiles and compiles it there, which takes a while on a phone, and **Play** starts it. Add as many games as you have room for: they are listed at the top, and the one you tap is the one **Play**, **Build game** and **Remove this game** are for. You can use another app while one is copied or built, and a notification says when it is done. **Back up saves** puts every game's saves in one zip. If a game stops by itself, the app says so: **Save troubleshooting log** then makes the file to send with a report. A build you stop goes on where it was. After an update of the app each game is built again, quickly where its code hasn't changed; its disc and saves stay. The app is signed with the project's own key, the same for every release, so each new version installs over the last and keeps your build's files. The earlier preview APK (`android-on-device-preview`) was signed differently: uninstall it before installing this one. CI builds the APK and runs its on-device toolchain in an Android emulator before each release (`.github/workflows/android-apk.yml`); like the other downloads it holds none of the game's code.

### From the source

On Windows with Visual Studio 2022 (17.10 or later) or Visual Studio 2026, with "Desktop development with C++", **`Play Road Rage.bat`** in a clone builds and starts the game; **`Update Road Rage.bat`** pulls the latest code first. Both run `tools/build-roadrage.ps1`. On Linux and macOS, from a clone, with CMake 3.25 and GCC 14 or Clang 19 (Xcode 16 on macOS; on Linux, the SDL packages under [Building](#building)):

```sh
tools/build-roadrage.sh <disc folder or image> --run
```

This builds the recompiler, extracts a disc image into `build-game/disc`, lifts your `default.xbe` into `build-game/gen`, builds the game and starts it. After a `git pull`, run it again (with no disc given it reuses the last); only what changed is rebuilt.

## Building

The whole project is **C++23**. You need CMake 3.25 or later and one of:

| Compiler | Minimum | Notes |
|---|---|---|
| GCC | 14 | Debian 13 / Raspberry Pi OS (Trixie) and Ubuntu 24.04 (`g++-14`) have it |
| Clang | 19 | Older Clang can't use libstdc++'s `std::expected` |
| Apple Clang | Xcode 16 | |
| MSVC | Visual Studio 2022 17.10 | |

CMake stops with a clear message if the compiler is older.

The one other dependency is **SDL3**. CMake uses an installed SDL3 (3.4 or later: the texture packs use its PNG coder), or else downloads SDL 3.4.20, checks its SHA-256 and builds it static. On Linux, SDL needs these development headers for a window and sound (Debian, Ubuntu, Raspberry Pi OS):

```sh
sudo apt install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
    libwayland-dev libxkbcommon-dev wayland-protocols libdecor-0-dev libegl-dev \
    libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libusb-1.0-0-dev
```

Windows and macOS need nothing more.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

CI builds and tests with warnings as errors (`-DQILIN_WERROR=ON`) on Linux x64 (GCC 14, Clang 19), Linux ARM64 (GCC 14), macOS ARM64 and x64, and Windows x64 (MSVC).

## Using it

`<game>` is your copy: a disc image, an extracted disc's folder, or its `default.xbe`.

```sh
build/qilin info     <game> [--json out.json]   # header, sections, XDK libraries, kernel imports, SHA-256
build/qilin imports  <game>                     # the kernel functions it imports, by name
build/qilin disc     <image>                    # the files on a disc image
build/qilin extract  <image> --out DIR [--only PATH]   # outside the repo, or an ignored folder
build/qilin cfg      <game> [--json cfg.json]   # function discovery and control flow
build/qilin align    <game>                     # how directly-called functions are aligned
build/qilin suspects <game>                     # kept functions with problems, for review
build/qilin coverage <game> [--list]            # every byte: code, table, padding or unknown (exit 3 if lifted code has unknown bytes)
build/qilin insns    <game> [--linear] -o listing.txt
build/qilin lift     <game> --out gen/          # lift to C++ (gen/ is gitignored: never commit it)
build/qilin_run      <extracted disc> [--data-dir DIR] [--ram-mb N]   # run it (built with -DQILIN_GEN_DIR=gen)
```

Another build is refused unless `--any-build` is given. `qilin_run` with no arguments lists its other options, including `--headless`, `--press`, `--dump-frames` and `--virtual-time`, which makes a scripted run repeatable frame for frame ([`docs/runtime.md`](docs/runtime.md)).

`build/qilin_menu_preview` shows the settings menu (F1 or Esc) over a test card, with no game needed. `ctest` runs it for 30 frames with `--hidden`: drawn and presented in a window that is never shown, so a test run puts nothing on the desktop.

Code that compiles lifted C++ must link the `qilin_runtime` target (or pass `-ffp-contract=off`): SSE results are bit-exact only without fused multiply-add. `-DQILIN_CHECKED_MEMORY=ON` bounds-checks every guest memory access.

### Checks

- **`ctest`**: unit tests on a synthetic XBE and disc image, and four hand-assembled programs lifted, built and run ([`docs/runtime.md`](docs/runtime.md)). No game files needed.
- **Decoder check** (`tools/check/verify_decoder.py`): Zydis against LLVM on the game's `qilin insns` listings (all 494,978 reachable instructions agree).
- **x87 checks** (`tools/check/x87/`): x87 arithmetic against exact results and mpmath. No game needed.
- **Differential test** (`tools/difftest/`): every lifted function against the original x86 under Unicorn on random states, registers and written memory compared bit for bit ([`docs/recompiler-core.md`](docs/recompiler-core.md)).

### Analysing your copy

On Windows, with Visual Studio 2022 17.10 or later ("Desktop development with C++") and Git, double-click **`Analyse game.bat`**. It builds `qilin`, asks for your disc image or `default.xbe`, and writes the file list, executable summary and SHA-256, kernel imports, functions and byte accounting to `analysis-out\`, which is never committed.

## Layout

| Path | What |
|---|---|
| `recomp/src/` | Recompiler core: `xiso` (disc images), `xbe` loader, `sha256`, `decoder` (Zydis wrapper), `cfg` and `vrange` (function discovery, control flow, jump-table sizes), `lifter` (x86 → C++), `game.hpp` (the supported build's facts), `main` (the CLI) |
| `recomp/runtime/` | Runtime headers the generated C++ includes (guest memory, flag and float helpers, x87 maths) |
| `recomp/runtime/gfx/` | The renderer: Vulkan 1.3, loaded at run time |
| `recomp/runtime/audio/` | The audio engine: voices (PCM, Xbox ADPCM) and the 48 kHz mixer |
| `recomp/runtime/platform/` | The window, the controllers and sound output, through SDL3; the settings file |
| `recomp/runtime/ui/` | The settings menu, and `qilin_menu_preview` |
| `recomp/runtime/host/` | The host side: `qilin_run`, the replacement registry, guest RAM, the kernel, the scheduler, the file system, Direct3D, DirectSound and the controller library |
| `recomp/tests/` | Unit tests and the hand-assembled test programs; none needs game files |
| `tools/build-roadrage.sh`, `tools/build-roadrage.ps1` | Build the game from a clone (Linux and macOS; Windows) |
| `tools/player-kit/` | The downloads (Windows, Linux, macOS, and the iOS kit the Mac app carries): packaging, their checks and READMEs, and the launcher (`launcher/`, shared with the other QilinRecomp projects) |
| `tools/check/` | The LLVM decoder cross-check and the x87 checks |
| `tools/difftest/` | The differential test |
| `tools/gen/` | Generators for committed tables and shaders |
| `tools/analyse-game.ps1` | What `Analyse game.bat` runs |
| `third_party/` | Vendored dependencies: Zydis and Zycore, Dear ImGui, FSR 1, the FidelityFX SDK's licence (FSR 3), SMAA and volk (MIT), the Vulkan headers (Apache-2.0 or MIT), nxdk's kernel export list (CC0), XbSymbolDatabase (its library MIT, its signature database ODbL-1.0; compiled into `qilin`, which names the XDK functions with it). See `third_party/README.md` |
| `docs/` | The roadmap and design targets, the recompiler core, the runtime, graphics, the executable and code analysis, naming, prior art, the downloads |

## Versions and changes

Releases are numbered `vX.Y.Z`, and every release is recorded in [`CHANGELOG.md`](CHANGELOG.md). The version lives in one place, `project(... VERSION ...)` in `CMakeLists.txt`, and `qilin --version` prints it. A minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. 1.0.0 will be the first build that plays the whole game.

## Licence

All rights reserved. No licence is granted for this project's own code or documentation: nobody may use, copy, change or distribute it without the owner's explicit written permission ([LICENSE](LICENSE)). Previously released versions remain subject to the licenses under which they were distributed. Vendored code in `third_party/` keeps its own licences (`third_party/README.md`); SDL3 keeps its zlib licence.

The game itself belongs to its owners (Electronic Arts, Fox Interactive, Radical Entertainment, and The Simpsons' rights holders) and is not covered by anything here: you need your own copy, and nothing built from it may be shared.

This is an unofficial fan project. It is not affiliated with, authorised or endorsed by Electronic Arts, Fox Interactive, Radical Entertainment, 20th Century Studios, Gracie Films or Microsoft. The Simpsons, Xbox and the other names here are trademarks of their owners, used only to say which game and console this project works with.

## Design targets

- **Efficiency and reliability come first.** Cheap to run on low-end hardware; fail loudly rather than misbehave quietly.
- **Static recompilation, x86 → C++, compiled ahead of time.** No interpreter and no JIT. Hand-written C++ can override any lifted function.
- **Vulkan 1.3 only.** Direct3D 8 is translated at API level, using 1.3 core plus what the Pi 4's driver offers, so one render path runs everywhere.
- **The kernel and the hardware-facing XDK libraries are replaced natively.** The C runtime and other pure-computation libraries are lifted with the game, for exact behaviour.
- **Ground truth is xemu** running the original game (which xemu rates "Perfect").

See [`docs/`](docs/) for the roadmap and the analysis notes. Before changing anything, read [docs/shared-lessons.md](docs/shared-lessons.md): how faults are found, how improvements are judged, and what each fault taught, for all 18 sister ports.
