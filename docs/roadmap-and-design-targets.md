# The Simpsons: Road Rage — Recomp Roadmap & Design Targets

The requirements and scope are those of the sister projects (GBTGhoulies--QilinRecomp, BarbieWildHorseRescue--QilinRecomp, ApbArcade--QilinRecomp, RhythmHeavenFever--QilinRecomp, PunchOutWii--QilinRecomp, WindWakerHD--QilinRecomp, ToyCommander--QilinRecomp and the others), unchanged, down to the settings menu. GBTGhoulies--QilinRecomp and BarbieWildHorseRescue--QilinRecomp are the same console and are the models (this repository was seeded from Barbie's): where a design question here is undecided, do what they did. Where an answer depends on this game's executable it is marked *to establish* until the analysis or a run has established it.

**Guiding principle: efficiency and reliability come first.** Every design choice is judged on whether it makes the game cheaper to run on low-end hardware and whether it fails loudly and predictably instead of silently misbehaving.

## Targets
- **Game:** The Simpsons: Road Rage (Radical Entertainment / Electronic Arts / Fox Interactive, original Xbox, 2001), the **USA release** (EA-019, title ID 45410013, built 27 October 2001). The supported build is identified by its `default.xbe`'s SHA-256, recorded in `recomp/src/build.hpp`. Other releases come after this one plays.
- **Platforms:** 64-bit Windows, Linux and macOS (Intel and Apple Silicon), on x86-64 or ARM64, with Vulkan. See *Hardware scope* below.
- **Language:** **C++23** throughout (recompiler, generated code and runtime). Minimum compilers: GCC 14, Clang 19, Xcode 16, Visual Studio 2022 17.10. No DirectX anywhere.
- **Graphics API:** **Vulkan 1.3, and only Vulkan.** We require the 1.3 core API, and only the optional features and limits that Mesa's v3dv driver on a Pi 4 provides, so one render path works everywhere (MoltenVK on macOS). See *Vulkan baseline* below.
- **Reference:** xemu running the original game is ground truth for behaviour and visuals. It is run, never read into this code.
- **Enhancement example target:** 3440×1440 (21:9) at 144 Hz.

## Architecture
What follows is the sister projects' architecture, with this game's answers where they depend on its executable: what is known so far (v0.1.0: XDK 4034 with DirectSound 3936, Bink linked, 120 kernel imports, `xbe-analysis.md`), the rest *to establish*.

- **Game code:** static recompilation, x86 → **generated C++**, compiled ahead of time by GCC, Clang or MSVC for each target. No interpreter, no JIT, no emulator at run time, not even as a fallback. Hand-written C++ replaces lifted functions over time (hot paths, bugs, enhancement hooks) through a function override table.
- **Decoder:** **Zydis** (MIT), vendored, and **verified instruction by instruction against LLVM's disassembler across the whole binary**.
- **XDK symbol naming:** XbSymbolDatabase (MIT) to name the D3D8, DirectSound, XAPI and C runtime functions; own masked-hash signatures only where it lacks the game's XDK build. Here it names 315 functions of the 4034 build (`xdk_symbols.inc`); whether that covers everything the game calls is to establish.
- **Register model:** guest registers held in host locals inside each lifted function and synced to a context struct only at call and indirect boundaries. No global or thread-local register variables.
- **Calling conventions:** lifted code keeps full register state across calls and never assumes cdecl or stdcall (code of this compiler generation built with link-time code generation passes arguments in arbitrary registers). ABI recovery only where hand-written C++ replaces a function.
- **Fail loudly:** an undecodable or unsupported instruction is a build error, never a comment; an unknown indirect-call target at run time traps with its address logged; an executable that is not the supported build is refused.
- **Control flow:** recursive-descent function discovery with resolved switch tables, C++ exception tables and SEH scope tables read, and data decoded as code rejected. Every byte of the lifted code is accounted for: code, table, padding or unknown, and unknown must reach zero (`qilin coverage`). Indirect calls dispatch through a generated sorted function table.
- **Lifter efficiency:** flags computed only where they are read; scalar SSE → native `float` (bit-exact on ARM); x87 → native `double`, honouring whatever precision control the code sets (the C runtime starts threads at `0x027F`, 53-bit), with transcendentals from a bundled implementation, correctly rounded and the same on every host; flat memory (4 GB host reservation, `base + addr`, no bounds checks: an access to what isn't mapped faults and stops the runtime with the guest address). Both sides are little-endian.
- **Memory mirrors:** the Xbox maps RAM at several aliases. Guest RAM is one shared-memory object mapped at 0 and at each alias the game uses, inside one 4 GB host reservation. Which aliases this game uses (the sisters use `0x80000000` and `0xF0000000`) is to establish.
- **Exceptions:** C++ exception frames kept in guest memory exactly as the original keeps them, each guest thread with its own TIB. Whether this game throws is to establish.
- **Kernel + XDK libraries:** the kernel and the libraries that drive hardware (Direct3D 8, DirectSound, the controller library) are **replaced natively**, not recompiled. Libraries that are pure computation over an interface we replace are **lifted** with the game, the functions lifted code reaches: the C runtime, XAPI, XGraphics and, here, the Bink video library with its blitters (as GBTGhoulies lifts it). Exact `printf` formatting, x87 maths and heap behaviour matter more than native speed. The boundary is drawn library by library in `code-analysis.md` (to establish for this build).
- **Graphics:** Direct3D 8 translated to Vulkan at its API, not NV2A emulation, and no NV2A command interpreter unless the game turns out to write push buffers itself (to establish). The 4034 Direct3D's device layout and render-state tables differ from the sisters' and are read from this executable. Vertex programs and pixel combiners become generated SPIR-V; pipelines come from a cache on disk, made again on a thread at start (no run-time compile stutter).
- **Video:** this disc's movies are Bink (`movies/ntsc/*.bik`); the Bink library, linked in its own sections, is lifted whole as GBTGhoulies lifts it; how its frames reach the screen is to establish.
- **Audio / input:** DirectSound (here the 3936 build, whose internals differ from the sisters') → native voices and a software mixer (PCM and Xbox ADPCM, mix bins, streams), output on SDL3; controllers through SDL3 (an Xbox pad over Bluetooth is the test controller), with the keyboard on player 1 and rumble.
- **Saves and the disc:** the file system over the player's own disc (an image, read directly, or an extracted folder) and a data folder for saves.
- **Threads:** audio mixing on its own thread, the GPU one submission behind the CPU; guest threads on host threads with the Xbox's single-processor scheduling.
- **Portability rules:** no inline assembly or x86 intrinsics in the runtime; ARM64 Linux builds from day one.

## Hardware scope
**Supported: 64-bit hosts with a Vulkan 1.3 driver.** In practice that means:
- **Windows and Linux** on x86-64 or ARM64 with a Vulkan-capable GPU and driver;
- **macOS on Intel and Apple Silicon Macs**, through MoltenVK (Vulkan on top of Metal): any 64-bit Mac with a Metal GPU running macOS 10.15 (Catalina) or later. The runtime (what players run) is built for macOS 10.15 and so doesn't use `std::format`, which Apple's libc++ only has from macOS 13.3; it formats with `qilin::strf` (printf-style). The developer tools (`qilin`, the tests) use `std::format` and need macOS 13.3;
- **ARM boards** with Vulkan 1.3 drivers, e.g. Raspberry Pi 4 and newer (Mesa v3dv, Mesa 24.3 or later).

**Out of scope:** anything without Vulkan 1.3 (or, on Apple, a translation layer that provides it), and 32-bit hosts. Because of this there is one renderer (Vulkan) and one memory model: the Xbox's 4 GB address space mapped flat into a 64-bit host's.

### Vulkan baseline: 1.3
The renderer targets **Vulkan 1.3** as its minimum API version: Mesa's v3dv on the Raspberry Pi 4 and 5 is 1.3 conformant from Mesa 24.3, MoltenVK supports 1.3 from v1.3.0, and current desktop drivers all ship it. The renderer is designed around what 1.3 makes core: dynamic rendering (it suits Direct3D 8's free-form render-target switching), synchronization2, extended dynamic state (fewer pipelines for Direct3D 8's render states), timeline semaphores for pacing.

1.3 core is the floor, but optional features and device limits aren't: v3dv is the reference for those. The renderer checks the features it uses at start-up and fails with a clear message if one is missing, rather than taking a fallback path. Nothing beyond 1.3 core and the v3dv feature set is used without a decision recorded here.

**Low-end reference:** a Raspberry Pi 4–class board is our reference for typical low-end hardware. It's what we measure efficiency against and test on. It is not a floor.

## Settings, not platform branches
All enhancements live behind a settings file (`roadrage.ini`: `[display]`, `[controls]`, `[sound]`, `[console]`), written with every key and comments the first time the game runs, with presets, e.g.:
- *Low-end:* 1× resolution, no AF, original aspect and frame rate.
- *Desktop:* scaled resolution, 16× AF, anti-aliasing, widescreen, high refresh rate.

### The settings menu
The same menu as the other recomps, and on this console the same as GBTGhoulies--QilinRecomp's item for item (Dear ImGui; its `recomp/runtime/ui/menu.cpp` and `platform/settings.*` are the model, and the projects are kept in step):
- **Opening:** F1 or Esc; on a controller, Back + Start. It pauses the game and saves the settings on close. **Close** and **Quit the game** (asked first) sit top right. A controller alone works all of it: B closes, L1 and R1 turn the pages, Y takes a key or button away. Each page has its own way back to the defaults, asked first (Display's leaves full screen as it is). Opened by a finger, its rows are larger, and a drag scrolls it. The text grows with the window, by its tighter side, and with the screen's scale.
- **Controls:** the controllers found and which of the game's four each is, the player the keyboard is (1, with controller 1; or 2 to 4 for as long as controller 1 is connected, for two sharing one controller and the keyboard), rumble and its strength (0-100%, with a button to try it), the sticks' dead zone (0-50%, 0: the game's own only) and sensitivity (50-200%, 100: as they are; a full push stays full), every control of the Xbox controller set by pressing a key (A, B, X, Y, Black, White, both triggers, Start, Back, the D-pad, both sticks' four directions and their clicks; kept in `[controls]`), the controls on the screen for phones and tablets (when touched, always or off; their size, how solid they are, left-handed), back to the defaults. A key is removed by choosing it (or with Delete, Y or a right-click).
- **Display:**
  - *Window:* full screen (F11 or Alt+Enter), and the screen it is on.
  - *Picture:* whole multiples, fit, or fill the window; smooth (bilinear) or sharp pixels; SMAA anti-aliasing; AMD FSR 1 upscaling with its sharpness; plain or CRT television with scanlines and phosphor stripes; colours (brightness, contrast, gamma, saturation, a colour blindness aid).
  - Vsync; the frame rate (the console's own, 60, the display's refresh rate, unlimited, or a number of the player's own); full screen at a multiple of 60 Hz; the menu's size; low latency (with vsync, at most one frame waiting); frame times (F3: frames a second, the 1% and 0.1% lows, the worst frame, a graph); "look at the picture" (the menu hidden while held); a pause of its own (off by default), with this menu up, when another window takes the focus or controller 1 is unplugged; a screenshot (F12, unless a control has that key: a PNG of the last frame as the window shows it, without the menu, in `screenshots/` in the data folder).
- **Game:**
  - *Enhancements:* aspect ratio (auto, 4:3 the original, and wider up to 4:1, Hor+); the HUD on wide pictures (at the screen's edges, in the middle 4:3, or stretched); the HUD's placement (original, or custom: its corners moved to insets of 0–25% from the screen's edges); render resolution (auto, or 1× to 4× the game's 480 lines); anisotropic filtering (1, 2, 4, 8, 16).
  - *Graphics device.*
  - *Sound and language:* volume; mute while another window has the focus; mono, balance, latency; sound output (the device's own, stereo, 5.1) and the device it goes to; the console's language (from the next start).
  - *About.*
- **Conventions around it:** the window is named after the game and opens at three quarters of the screen's usable area, in the game's shape; the mouse's cursor hides over it after two seconds without a move; every gamepad is opened and their buttons added up; the data folder is `<per-user data>/qilin/roadrage`.

The menu came with the seed (`recomp/runtime/ui/menu.cpp`), with every entry above. By v0.2.0 the entries that need the game act on it: the aspect ratio (Hor+ at `SetFOV`, every 3D camera), the HUD (flat draws, the race's 3D HUD and its map placed by the setting; the front end squeezed as one composition), the frame rate (the game steps by the time that passed: only the pacing), the language (the game's own index; on the US disc only the loading screen's caption differs), SMAA and FSR (checked headless), the sound device (`docs/graphics.md`, `docs/runtime.md`, `docs/audio.md`). Render resolution (1× to 4×: every target, clear, scissor, copy and line at the larger size, the HUD and map placed as at 1×) and anisotropic filtering (the 3D world's textures only) are checked against this game's render targets (`docs/graphics.md`).

## Roadmap
1. **Analysis:** done (v0.2.0; `xbe-analysis.md`, `code-analysis.md`). Started (v0.1.0): identity and SHA-256, sections, XDK libraries (4034; DirectSound 3936), kernel imports (120), the XDK functions named (315), a first function discovery (13,074) and lift (11,929 of 11,961). To establish: the regions of `.text` (game against libraries), conventions and natives, byte coverage, raw NV2A use, the projection and the frame clock, the disc's files. In full: headers, sections, kernel imports, XDK versions; function discovery, the CFG, library boundaries, function alignment and conventions; raw NV2A usage; the disc's files and asset formats.
2. **Recompiler core (C++23):** carried over from BarbieWildHorseRescue--QilinRecomp (itself from GBTGhoulies--QilinRecomp): XBE loader, disc image reader, the build's identity by SHA-256, the Zydis decoder, function discovery and the CFG, byte coverage, the lifter (integer, scalar SSE, x87 with precision control, jump tables, string operations, calls, C++ exception frames), the differential test, unit and tool tests without game files, CI with warnings as errors on six configurations.
   Done on this game (v0.2.0): every function lifts (12,319), the decoder agrees with LLVM, the differential test runs (`recompiler-core.md`).
   Also in, because they are the console's, not the game's: the Vulkan 1.3 renderer with its present pass, the audio engine, the window, input and sound output on SDL3, the settings file and the settings menu, and `qilin_menu_preview` to try the menu over a test card. What connects them to the game (Direct3D, DirectSound, the controller library, the game's own aspect, HUD and frame clock) is the host side, in steps 3 to 8.
3. **Runtime skeleton:** carried over: `qilin_run` starting at the lifted entry point, the replacement registry, guest RAM, the kernel, the scheduler and the file system; test programs lifted, built and run end to end in CI. Done (v0.2.0): the game runs on it into a race. In full: `qilin_run` loads the XBE into guest RAM, sets up the stack, the thread information block and the kernel imports, and calls the lifted entry point; a registry of native replacements that stops on anything unregistered, naming it and its caller; the kernel (memory, critical sections, timers, settings, the file system over the disc and a data folder); the scheduler.
4. **Boot to first frame:** done (v0.2.0): Direct3D (XDK 4034) and DirectSound (3936) ported to this build; the logos, the intro movie (Bink) and the title screen.
5. **Playable at original spec:** in progress (v0.2.0: start-up, the menus and a race). 640×480, 4:3, original frame rate, sound, movies, saves, controllers; matches xemu; tested on low-end reference hardware at every milestone.
6. **Resolution / AF / anti-aliasing:** ✅ 1× to 4× and 16× anisotropic filtering, checked against this game's render targets.
7. **Widescreen 16:9 → 21:9 and beyond:** done (v0.2.0). Hor+ from the game's own projection, the HUD placed by the HUD setting; per-scene caps where needed.
8. **High refresh rate:** done (v0.2.0): the game steps by the time that passed, so the settings' frame rate is only the pacing (`graphics.md`, The frame clock).
9. **Extras:** texture replacement packs (hash on upload), etc.

## Open work

Looked at in December 2026 when the sister repositories' fixes were shared, and put off; each with what it takes.

- **A lost graphics card** (driver restarted, card taken away): the game ends with a message. GBTGhoulies makes its renderer anew (`gfx/threaded_renderer.cpp`): every texture and buffer has to be uploadable again, and the render thread's calls answered while it is gone. Large.
- **The menu in the player's language:** GBTGhoulies' `ui/menu_text.hpp` with the phrases this menu uses, in German, French, Spanish and Italian. The Android app's own screens too: its words into `strings.xml`, with AV-Flipper's translations.
- **Vsync switched without a new swapchain, and present fences in place of waiting for the card** when a swapchain goes (WiiSports-WiiPlay `host/src/display.cpp`, BillyHatcher the same file): touches every present, so it wants several real drivers to try on.
- **The log written on a thread of its own** (GBTGhoulies `host/log_thread.cpp`; start the thread before the pipes are made), and **a crash's report kept for the next start** where no box is shown, on Linux and macOS (`host/kept_report.cpp`).
- **Night mode for the sound** (GBTGhoulies `audio/output.cpp`): a delay of 1.3 ms and fades as it goes on and off. Mono and the balance are in.
- **30 frames a second while a phone is hot** (GBTGhoulies `platform/ios.cpp`): the phone's own thermal state, and a hot phone to try it on.
- **A mods folder** (GBTGhoulies `host/mods.cpp`) and **DDS texture packs** (its `host/texture_packs.cpp`, `load_dds`): both read files by name as here, but its loader has grown apart from this one.
- **CI with ThreadSanitizer and AddressSanitizer** (18Wheeler's and RhythmHeavenFever's `ci.yml`; `QILIN_SANITIZE` is in `CMakeLists.txt`): nothing for players, and the first runs will find things to settle.
- **More memory on an iPad** (TokyoBusGuide's `QilinGame.entitlements`): only if a game is short of it, as a free Apple account may not be able to sign it.
