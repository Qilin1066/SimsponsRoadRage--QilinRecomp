# Multi-game development

The original Xbox disc reader, XBE loader, x86 decoder and static lifter are shared. [Toy Commander and Toy Racer](https://github.com/Qilin1066/ToyCommander--QilinRecomp) provide the project model. Each playable title needs its own executable, disc check, game-specific runtime bindings, player kit and release history.

Build the shared `qilin` tool as described in the README. Pass the extracted folder that directly contains `default.xbe`, the XBE itself for executable analysis, or a supported Xbox disc image for `info`, `cfg` and `lift`.

```text
qilin games
qilin identify "<extracted folder>" --json --build hit-and-run
qilin info "<disc>"
qilin cfg "<disc>"
qilin coverage "<disc>" --list
qilin lift "<disc>" --any-build --out "analysis-out/hit-and-run/gen"
```

The `--build` argument accepts the game key or full build title. Existing Road Rage kits pass the full title. An exact XBE hash permits analysis of each registered build. An experimental lift for an analysis profile needs `--any-build`. The profiles record verified calling conventions and declare Xbox services that still need native bindings. Keep generated code, listings and disc contents local.

Full experimental lifts group functions by fixed guest address ranges. Adding a function leaves unrelated source files in place, and each file declares only the guest functions it calls. Repeating the same lift preserves the timestamps of unchanged files.

## Hit & Run executable identification

The PAL profile originally recorded a media-patched executable, causing clean retail copies to be rejected ([issue #2](https://github.com/Qilin1066/SimsponsRoadRage--QilinRecomp/issues/2)). Both exact executables now select the same PAL profile in identification, library scanning, lifting and runtime startup:

| Executable | SHA-256 |
|---|---|
| Clean PAL retail, VU02102E, version 2 | `b9b4da3aae7cb642906e334eb49ac6a13e54927c17c6f427431feb10b1a219f4` |
| Original media-patched research copy | `7fdc528054d78dc47bf67b435563cf3f9b91f841074a872b6ee9bb3c7d7117e9` |

The files differ only at file offset `0x116976` (guest address `0x126976`): retail has `0x7D` (JGE), the research copy has `0xEB` (JMP). Restoring the retail byte makes the `.text` section match its embedded SHA-1 digest and gives file MD5 `5E64328FA81FCBAA3E862CAF7D5F0501`, matching [MobCat's title database](https://www.mobcat.zip/XboxIDs/). The other 27 sections already match their embedded digests. No executable bytes are changed by identification or loading.

VU-021 / title ID `56550015` is shared by PAL (VU02102E, version 2, built 3 September 2003) and USA/Japan (VU02101K, version 1, built 24 July 2003). The latter is a different executable with its own profile, `hit-and-run-usa` (below). Unknown hashes remain rejected; an executable of either release that is neither recorded copy is named by its build date.

The clean executable also checks the physical DVD's authentication status and security sector during XAPI startup. The host mounts extracted files and has neither. After the exact executable hash check, the PAL runner binds XAPI's no-argument media verification helper (`0x12673E`) to the host's mounted-disc success result, just as it supplies the existing flat-memory startup binding. The lifter marks this hardware routine native so direct calls reach the host binding. Other SCSI requests keep their existing behavior.

### The USA/Japan release

| Executable | SHA-256 |
|---|---|
| Clean USA/Japan retail, VU02101K, version 1 (reconstructed, see below) | `8524f4c650cb29f75286ae997fc83c06113ce6564ed5f58ed98f56ae5674e130` |
| Media-patched copy | `8f24bd1694298f45ae0929e32a007f6ac3eb65043f575af5cc72753ef0337ab2` |

The copy examined carries the same media patch as the PAL research copy, at file offset `0x115A26` (guest address `0x125A26`). With `0x7D` there again, `.text` matches the SHA-1 digest in its own section header, as the other sections already did: that file's hash is recorded as the clean one. The same step on the PAL research copy gives the recorded clean PAL hash. No clean USA/Japan executable has been examined directly.

Both releases have the same sections and nearly the same code at other addresses, so `hit_and_run_build.hpp` and `hit_and_run_usa_build.hpp` give the same names to each release's addresses and the host's bindings are written once over them. The USA/Japan disc uses XDK 5455 libraries and PAL 5558: the Direct3D device's fields sit `0x414` bytes nearer its start up to PAL's `0x96C`, and `0x410` nearer from `0x970` on. Every address was found by aligning the two executables' code and confirmed by a second route (the operands of matching instructions, their callers, or a signature that occurs once). A few entries of a numeric table in `.rdata` coincide with labels inside functions; the profile excludes them as function pointers. They aren't pointers: PAL's table holds the same numbers.

Each release has its own data folder, `hit-and-run` and `hit-and-run-usa`, where the launcher and Recomp Launcher back its saves up; in the Android and iPad apps both use `hit-and-run`. They have the same title ID and signature key, and register the same eight blocks of save data, in the same order and sizes, so they read each other's saves as they would on a console. The language isn't in the save. Until this the USA/Japan release kept its saves in `hit-and-run` too, unless it was passed its own folder (`QILIN_SAVE_DIR`): at its first start with its own, `platform/moved_saves.cpp` copies them there, with their history and the settings. The later of two copies of a save is used (the one whose history holds the other, else the newer by its date), the other kept in `saves-before`, and `hit-and-run` is left as it is. The note `saves-brought.txt`, written last, says that it was done: without it, it is done again.

## Hit & Run settings and widescreen

The runner loads `roadrage.ini` from its own `hit-and-run` data folder and applies keyboard mappings, rumble, volume, sound device/channels, fullscreen and console language. F1/Esc or controller Back+Start opens the settings menu; F3 toggles the performance overlay. Main-thread window events go through the D3D menu handler, including while the render thread pauses the game under the menu.

**F1 → Display → HUD** offers **Original** and **Custom** placement. Custom horizontal and vertical insets range from 0 to 25% of the picture; 0 leaves two guest pixels of padding. Connected corner HUD pieces move together without resizing. The minimap's geometry, clears and clipping move with its frame. Central messages remain centred. Changes take effect when gameplay resumes and are saved as `hud_placement`, `hud_inset_x` and `hud_inset_y` in `[display]`. **Reset to original** restores Original and clears both insets. This menu uses the existing frozen-picture pause and does not preview placement while paused.

Hit & Run selects a native 4:3/16:9 console mode from the saved aspect setting (ratios at least 1.7 select 16:9). Auto follows the main screen with a window and defaults to 4:3 headless. Explicit headless aspects are supported for captures. Presentation stays at the requested shape until restart; the unsupported Road Rage HUD option is hidden.

For 21:9 (64:27), 32:9 and other wider shapes, the Pure3D camera setter at `0x153520` widens horizontal FOV and aspect from the selected console mode while preserving vertical FOV. The original routine then computes both projection and frustum planes from those values. After the setter, logical camera readback is restored to native values. Apply (`0x153AB0`) temporarily uses the widened values for rendering, then restores them, preventing feedback into camera updates. PDDI's widescreen query (`0x16E040`) follows the selected native boot mode. Flat HUD, menus and movies retain their native shape in the middle of the wider picture; full-size scene-texture copies preserve the composed image. A plain band or a page's backdrop drawn from side to side reaches the picture's sides (`covers_frame`, `backdrop_end`, `hud_placement.hpp`), and the coin beside the coin count, a model placed by the last camera's aspect, is scaled back by the widening (`hit_and_run_shape_widened`). This needs a fresh lift with both camera routines' `before_entry` and `after_return` conventions.

Hit & Run's main loop at `0x4FDF0` computes elapsed milliseconds from RadTime and passes that delta into the update routines. Enhanced frame-rate modes skip only PDDI's optional pre-Swap vblank wait (return address `0x16E45F`); Original and other explicit guest vblank waits retain their behavior. Select **Unlimited** and turn **Vsync off** for uncapped presentation. This mode yields to ready guest threads without the shared pacing path's timed 2 ms delay. Hardware performance still determines the achieved frame rate. Prerendered movies retain their encoded cadence. The smoke of a damaged car (`0x1169A0`) and of the slot-car gag (`0x1167B0`) is added once a frame drawn whatever its length, so both functions' `before_entry` hooks let it through 60 times a second at most (`frame_share.hpp`). Other work the game does once a frame goes by the frame's length the same way, in every mode but Original and only on frames under 15 ms (`game_hooks.cpp`, addresses in `hit_and_run_build.hpp`): the particles' movement (`0x116400`), a coin drawn to the player and the coins' glints (`0x114B00`, `0x114C20`, `0x114D80`), the sparks of a scraping car and the rocket car's wheels (`0xF9C50`, `0x115B60`), the engine's revs (`0xF8FB0`), a car's glass fading (`0xEF280`), the wait before the driver looks back (`0x1C390`), the sun's flare (`0xAF630`), a jump's steps (`0x1E460`) the test for having come to rest (`0xAC3A0`, `0xF8C10`, `0xFBDD0`, `0xFD2A0`), a sound's volume, pitch and fade (`0xD1180`, `0xD19B0`, `0xD1B30`), how much a car skids as its sounds ask (`0xF9390`; one begins anew at each change, and hundreds a second used up the game's 64), the camera's move to a rail's or a fixed camera (`0x384B0`), a rail camera's way along its rail (`0x35FB0`), the pushes of the cheat that makes cars jump (`0xF8AA0`), the traffic's chance to answer the horn (`0x10F930`), the street's people coming and going (`0x112D00`; traffic is tried for each 200 ms and needs nothing) how fast a joint past its limit comes back (the constant at `0x2E18E0`), and how little a physics body turns in a step (`0x1C4450`). The game flow's update (`0x45020`) gives the frame's milliseconds. All of this needs a fresh lift. To compare modes with inputs at the same elapsed times, prefix a `--press` route with `ms:`; starts and hold lengths then count milliseconds from the first controller poll, with a 100 ms default hold. Ordinary routes remain frame-based.

The game loads one step a frame: the main loop serves the file system and the loading manager (`[0x2E6D6C]`) once each time round, so a load lasted as many frames as it had steps, 7.5 s for a new game's level at 60 frames a second. In the enhanced frame-rate modes a loading frame waits a millisecond, not a display's frame, and the picture is shown at most every 17 ms (`hit_and_run_loading`, `d3d.cpp`): 2 s for the same load. Original keeps the console's pace, as virtual time does.

The picture's edges, which a TV's overscan hid, are the game's own. Its 3D view ends at 639/640 of the width and 479.5 of 480 rows, truncated to 639x479 (718x479 at 720 across), which left a line of the clear's colour: such a view fills the frame. The GUI's camera has its half-pixel shift the wrong way down the screen, so all it draws lies one row low: the front end is drawn a row up, and a letterbox bar parked off-screen isn't drawn. The television frame's artwork ends a pixel short of the right side, where the room showed: its tiles (`hud::full_frame_tile`) are drawn 0.6% wider. At shapes wider than 16:9 they are stretched across the picture, as the game stretches them from 4:3 to 16:9, while the menus on it keep their shape. A line of text too wide for one HUD group (MISSION COMPLETE! spreads as it fades) moves as one (`hud::text_line`).

The film before a new game can't be skipped: the game's own flag for it (bit 0 at +0x298 of the film player's input handler) is clear there.

## Road Rage's E3 2001 demo

`roadrage-e3` is the build shown at E3 in May 2001, half a year older than the release and not the same program: an alpha development kit's executable, `simpsons.xbe`, with loose files where the release has archives. What is particular to it is in [xbe-analysis.md](xbe-analysis.md#the-e3-2001-demo). The disc is recognised from its folder under either name, `simpsons.xbe` or `default.xbe` (`game_file.hpp`, `kProgramNames`), from an image, or from the program itself. Its certificate has no title ID, so its build date and SHA-256 tell it, and its saves would lie under eight zeros in a data folder of its own, `qilin/roadrage-e3`.

```text
qilin lift "<the demo's folder>" --any-build --out "$PWD/analysis-out/roadrage-e3/gen"
cmake -S . -B build -DQILIN_ROADRAGE_E3_GEN_DIR="$PWD/analysis-out/roadrage-e3/gen"
cmake --build build --config Release --target roadrage_e3
roadrage_e3 "<the demo's folder>"
```

What the demo leaves out itself (most starting places, modes, saving) is in [xbe-analysis.md](xbe-analysis.md#the-e3-2001-demo) too. It has Road Rage's settings menu without what does nothing in it: the holiday costumes, the game's language and frame rates above 60.

## Desktop player kits

The Windows, Linux and macOS packaging scripts use the shared CMake player kit. The desktop build produces a runner archive for each of the extra profiles. The launcher links the selected runner with the shared Road Rage kit when it builds the game from your disc. Selecting a game changes its disc validation, lift, runner archive and build directory. The launcher remembers the last selection and each title’s disc independently. Each runner uses its own save location. Windows has local smoke coverage. Native Linux and macOS multi-game verification and the six extra iOS profiles remain pending.

All seven Windows profiles accept an extracted disc or Xbox ISO/XISO. Use **Scan a folder for discs** to find exact build matches under a ROMs folder, including extracted folders with `.xiso` in the name. Scanning only reads disc data. Select a matched disc to prepare that game. The launcher extracts actual ISO/XISO files into the data folders' shared `discs/` directory on first use and runs from the extracted copy. Generated C++, executables and logs for the additional titles go under `work/<game-key>`.

After a build, the launcher gives the verified disc build's shader warm-up route up to 18 seconds with a temporary Xbox hard disk. Each route has a frame limit and can use scripted controller input to advance past the intro. The runner normally stops drawing at the next frame after 14 seconds and saves the pipelines it found to the title's local cache. It records the route for reuse on later builds, while ordinary Play loads the cache and compiles additional shaders as needed.

## Current lift results

The local regression manifests now include Road Rage's Homer race and Bart's Sunday Drive in Evergreen Terrace, plus a separate PAL Hit & Run title-screen checkpoint at virtual frame 1,500. Sunday Drive completed with zero clock warnings, and Hit & Run's title checkpoint matched its frame and audio hashes on a fresh replay. Separate guest-RAM unlock fixtures reach frame 4,200 with Bart in Entertainment District, Springfield Dam, Nuclear Power Plant, Downtown, and Springfield Mountains, all with zero clock warnings. A two-process fixture saves through the original menus and restores a second-neighborhood unlock from `A.SAV` with no reload RAM poke, then drives in Entertainment District. The save hash remains unchanged. Earning unlocks through normal progression remains open.

The counts cover functions selected by each build's current profile. A call-target stub dispatches through a native runtime replacement when one is registered and reports the missing address otherwise. These counts do not measure coverage of every function in the original executable.

| Game | Functions lifted | Call-target stubs |
|---|---:|---:|
| The Simpsons: Road Rage | 12,322 of 12,322 | 73 |
| Crash Tag Team Racing | 19,971 of 19,971 | 79 |
| Dark Summit | 11,661 of 11,661 | 75 |
| Scarface: The World Is Yours | 24,288 of 24,288 | 63 |
| The Simpsons: Road Rage, E3 2001 demo | 9,957 of 9,957 | 45 |
| The Simpsons: Hit & Run (PAL) | 19,010 of 19,010 | 78 |
| The Simpsons: Hit & Run (USA, Japan) | 18,970 of 18,970 | 78 |

The counts can change as each build's code regions and entry points are established. Review the local `failures.txt` and coverage for each title.

The five host profiles implement the XDK's empty-slot mount and unmount results for memory units. Controller feedback can signal an event on completion. When SDL replaces a controller between polls, XInput reports both removal and insertion on that port. The game can open the replacement before closing the old handle. A display reset rebuilds the implicit guest surfaces and Vulkan framebuffers. It can change dimensions, back-buffer count, depth configuration, supported sample modes and color formats while preserving offscreen targets and textures. The final device release runs the original guest resource cleanup and then reclaims the host push buffer and Vulkan device. The stock cleanup's Xbox hardware paths require inactive display queues in the host runtime.

The shared file bindings return stable 100-nanosecond timestamps and apply explicit last-write times on writable Xbox drives. Road Rage uses these timestamps to validate utility-drive cache copies. An open RCF archive can keep two read-ahead windows for interleaved audio headers. A payload can span adjacent or overlapping windows without rereading covered bytes; at a gap or the end of cached data, the runtime reads the remainder from the disc stream.

A read that has to go to the file is made with its guest thread off the processor (`sched::off_processor`), as the console's thread sleeps until the disc answers: the game's other threads run meanwhile, and the reader comes back with the I/O increment. Hit & Run streams its music, ambience and speech with plain synchronous `ReadFile`s from a thread of its own; while they held the one guest processor, a slow disc stopped the picture for each read. One handle's requests still go one at a time. Under virtual time a read takes no guest time and is made in place, so a run stays the same frame for frame.

Regular-file stream access follows the mapped Xbox data-write rights independently of create or delete intent. Read-only opens on writable drives use host read access, append-only writes resolve the current end of file, and allocation/end-of-file changes require `FILE_WRITE_DATA`. Delete permission alone does not grant data writes.

On a read-only disc, `FILE_OPEN_IF` with read access can open an existing file, directory, or device. An absent file or directory still requires creation and is refused, as are data-write and overwrite requests.

The shared Xbox kernel reports page-rounded allocation sizes through `MmQueryAllocationSize`. Crash's stock DirectSound wrappers use this size to clear and account for contiguous buffers, and use `MmGetPhysicalAddress` to resolve their audio memory. `KeQueryInterruptTime` returns the scheduler's elapsed 100-nanosecond ticks for guest deadlines.

Each runner rejected an invalid mode, switched to a wider back buffer with a different buffer count and depth disabled, restored its original layout, and recreated its device after releasing the final reference. All five then presented 12 frames. Crash also switched out of packed multisampling and Scarface switched out of copy-swap during the layout change.

CreateDevice and Reset accept a complete set of caller-owned color surfaces and an optional depth surface. Road Rage and Dark Summit retain the supplied headers. The newer SDKs clone them into the device, and the runtime recognizes the caller's original headers by their backing storage. The supplied single-sample layout and the `0x1021` and `0x1121` packed 2× layouts preserve color and depth contents. Both 2× modes keep raw color and depth at double width and rotate the resolved display buffers independently. `CopyRects` keeps transfers between distinct framebuffer images on the GPU, including rectangle lists and copies between raw and resolved images. Linear resolve averages the two samples. Quincunx selects raw texel `(2x+1, y)` at half weight and the adjacent even texels in rows `y` and `y+1` at an eighth each. This follows the retail resolve coordinates and an [Xbox 1.0 convolution capture](https://github.com/abaire/nxdk_pgraph_tests). Edge taps clamp in packed texture space. The capture establishes white-impulse results of 128 and 32. Ties and fractional contributions from other channel values still need hardware measurements.

Short probes on all five XBEs exercised both supplied 2× modes, copied individual samples between raw and resolved surfaces, checked adjacent color and depth samples, and confirmed that only the display buffers rotated. The probes also checked that the caller retained its allocations after device release. Each runner then presented 12 frames.

A linear ARGB texture backed by a caller-owned packed back buffer uses a GPU snapshot at raw width. It preserves the original sample phases when the same storage is used for rendering and texture input.

## Runtime bring-up

### The Simpsons: Road Rage

The historical full `--trials 8` differential run reported 8 mismatches in 73,914 trials, all from a saved flags byte below the stack in Bink callers `0x196C70` and `0x19ACC0`. A targeted rerun after the harness began supplying the original caller's arithmetic flags to the matching MMX probe call turned all 8 mismatches into bit-for-bit passes. Of the 12 targeted trials, 3 faulted in both emulators and 1 hit the instruction budget. The harness still compares every written byte.

The fresh current-library sweep with `--variants 4 --trials 16 --seed 2` completed 196,931 trials over 12,322 selected functions with zero mismatches. It recorded an ordinary completed match for 8,642 functions. The other 3,680 functions had no ordinary completed match in this run, so execution coverage remains limited by the supplied states, faults, and instruction budgets.

The 4,200-frame virtual-time script in [the runtime guide](runtime.md) reached an in-game race with Homer in Evergreen Terrace. On a GTX 1080 Ti, the Windows `/O2` build reported 278–308 frames per wall-clock second in the late race in headless mode. The `/Od` bring-up build reported roughly 32–35 FPS over the same stretch. Both issued 292,190 draw calls in the final 300 frames, and their final frame PNGs had the same SHA-256. These are headless measurements with the guest clock in virtual time.

Independent scripted controller input entered a Head to Head race with Homer and Bart and drove both cars. The 4,800-frame run with the aspect set to 16:9 rendered both camera views and recorded zero clock warnings. `--press-port 2 SCRIPT` drives the second controller, alongside `--press SCRIPT` for the first.

The Road Rage PDDI visibility-test entry points use Vulkan occlusion counts, with the indexed report submitted when the guest ends the test.

The Road Rage and Dark Summit `DrawRectPatch` paths evaluate the control vertices on the CPU and submit the resulting mesh through the existing vertex and pixel pipelines. Discrete and fractional-even tessellation support independent edge factors and generated normals and UVs. The discrete path transposes and reflects the parameter axes using the retail SDK's edge-factor comparisons before choosing diagonals with [NVIDIA's published accumulator](https://doi.org/10.2312/EGGH/EGGH01/025-032). Fractional transitions share internal span vertices and follow [NVIDIA's published alternating edge sequence](https://patents.google.com/patent/US6504537B1/en). Both paths evaluate span-edge positions in a canonical direction to eliminate rounding differences caused by reversed or transposed host patches. Exact Xbox triangle emission and forward-difference rounding still need hardware captures. Both paths can reuse evaluated meshes on draws by handle and release them through `DeletePatch`. Neither supplied stock disc contained a Pure3D rectangular patch group, so the fractional path was exercised with synthetic cubic B-splines. Both games' SDKs also use the host-clock scheduler for the native vertical-blank wait.

### Dark Summit

The separate `dark_summit` target uses the shared Xbox kernel and Vulkan renderer. It opens a window with controller, keyboard and stereo audio support. Pass `--headless` for scripted input and captures. Its default data directory is `qilin/dark-summit` under the platform's per-user data directory.

```sh
qilin lift "<extracted Dark Summit folder>" --any-build --out "$PWD/analysis-out/dark-summit/gen"
cmake -S . -B build -DQILIN_DARK_SUMMIT_GEN_DIR="$PWD/analysis-out/dark-summit/gen"
cmake --build build --config Release --target dark_summit
dark_summit --headless "<extracted Dark Summit folder>"
```

The generated directory contains a build marker written after a complete lift. The runner also checks that the XBE matches the Dark Summit profile before entering guest code.

The Windows headless test entered the title, ran the CRT initializers and started its worker thread. The shared `Direct3D_CreateDevice` creates a 640×480 Vulkan device with two back buffers and D24S8 depth using Dark Summit's D3D globals and startup routines. Guest framebuffer transfers preserve the RGB565 layout requested by Dark Summit. The renderer uses its existing RGBA8 images internally.

On Windows, an optimized host-clock run entered First Cut at Lower Mountain East and completed 6,800 frames, including snowboarding farther down the slope. The 600-frame sample from frame 6,001 to 6,601 averaged about 38 FPS in headless mode on a GTX 1080 Ti. That run exposed duplicate performance-counter samples. The 480-frame startup check after fixing the counter reported zero clock warnings. Bink and its blitters use lifted guest code, the renderer reuses the RGB565 movie upload buffer, and the DirectSound mixer produced audio during playback.

The script in `tools/regression/dark-summit-routes.json` reaches the First Cut descent through frame 6,400 under virtual time. After correcting virtual GPU completion polling and gain ramps across short mix blocks, two fresh-disk runs matched the final image and all 5,402,932 stereo audio frames with zero clock warnings. The earlier sparse PCM differences are resolved for this route.

The separate `tools/regression/dark-summit-extended-routes.json` descent first stopped between frames 11,200 and 11,600 when a draw enabled two-sided lighting without writing back-face colors. After permitting the translator's existing default result values, the script completed all 12,000 frames with zero clock warnings or runtime stops. Its regression reference recording also passed and matched the independent native run's final image. Captures show continued snowboarding and in-game dialogue; challenge completion remains unverified.

Periodic spikes just after screenshots in the older logs include capture work that was attributed to the next frame. Frame dumps now compress on the existing PNG worker, and long-frame logs report capture time separately from game time.

The lift includes Dark Summit's alternate PDDI texture upload and readback routines and the fallback branch of its event callback. PDDI visibility tests call the Vulkan query backend and submit the report on End, matching the title's XDK submission point.

The virtual-time scheduler yields in one-millisecond steps during the opening screen’s five-second wait. The guest still checks its original RadTime deadline and runs the normal update code. In the focused startup check, the third frame dropped from 9.8 seconds of wall time to about 1.5 seconds, and the runner reached 12 frames with zero clock warnings. The shared counter establishes its epoch before charging the first virtual read.

### Crash Tag Team Racing

Set `QILIN_CRASH_TAG_TEAM_RACING_GEN_DIR` to the output of a complete experimental lift of the registered Crash XBE, then build the `crash_tag_team_racing` target. The runner accepts only the matching USA XBE. On Windows it played the opening movies, created a test save, and rendered the 3D park after confirming Enter the Park in the Single Player menu. An 18,000-frame run used scripted controller input to move Crash in the park and streamed more on-foot scenery. The 2×1 back buffer retains distinct samples across raw copies and uploads and uses the five-tap quincunx resolve. Texture uploads use the title's lifted XGraphics swizzlers and host bindings for palette and vertex-buffer locks.

The European Xbox release (VU-065, built 28 August 2005) was also checked from an XISO. The disc reader extracted its original XBE and the CLI recognized the title and region. It has a different executable layout from the 18 August USA build. An experimental lift stopped on two reachable library functions. The European release still needs its own runtime address profile and a gameplay test.

Crash's XAPI fiber switches use Win32 fibers on Windows, `ucontext` on glibc Linux (x86-64 and ARM64) and Intel macOS, and an ARM64 context-switch shim on Apple Silicon macOS. The Windows fiber lifecycle passed a local smoke test. Native Linux and macOS fiber execution remains to be verified.

A retail registration audit checked 1,641 calls across Crash's two script registrar variants; their candidate code callbacks already resolve in the current dispatch table. The audit found no omitted gameplay switch sites. A fresh virtual-time run completed the hard-disk check and reached new-game setup by frame 17,500 with zero clock warnings. A kart race and battle still need verified routes.

### The Simpsons: Hit & Run and Scarface

Configure `QILIN_HIT_AND_RUN_GEN_DIR` or `QILIN_SCARFACE_GEN_DIR` with the corresponding complete experimental lift, then build `hit_and_run` or `scarface`. Both Windows headless runners created a 640×480 Vulkan device. Hit & Run reached Talk to Marge and moved Homer around the house using scripted controller input in a 7,800-frame run. It initialized I3DL2 reverb from its original effects image and reads Vulkan occlusion counts during world rendering.

A 9,600-frame PAL host-clock run activated `Drive to the Kwik-E-Mart`, drove the Family Sedan out of the driveway, steered, braked, and exited beside a residential fence, with zero clock warnings. A later run played the whole first mission, The Cola Caper: Marge, the drive to the Kwik-E-Mart's checkpoint, the interior's load, Apu and the ice cream, to Mission Complete and the next mission's start. A game saved from the pause menu was loaded by itself in a second process, and Resume Game returned to the level. The PAL title passes refresh rate zero on its device creation and reset paths. The current runner's NTSC-M console settings imply nominal 60 Hz output, consistent with its 59.94 Hz cadence; selectable PAL50/PAL60 encoder modes are not exposed.

The USA/Japan release has its own option, `QILIN_HIT_AND_RUN_USA_GEN_DIR`, and target, `hit_and_run_usa`. Its first Windows headless runs, under virtual time, reached the title screen by frame 1,400 and level 1 by about frame 10,600 (the level's loading takes thousands of quickly drawn frames under virtual time, in both releases). Scripted input walked Homer around the neighbours' garden, drove the family car into a phone box, and saved from the pause menu; the PAL runner then accepted that save. Missions, wide screens and a desktop player kit for this release haven't been tried. Its address map isn't needed by the PAL profile, whose lift is unchanged.

The PAL lifter discovers the array-entry destructor before trying heuristic code boundaries, so cleanup callers can reach its lifted body from the game's destructor thunk. It also includes the registered `SetCompletionDialog` mission-command handler and PDDI's fallback shader factory. The engine reaches both through indirect calls.

The retail callback audit resolves all 245 checked Hit & Run script registrations and all 1,179 slots across 165 identified mission/frontend vtables. Road Rage resolves all 55 checked mission, vehicle, and character script registrations, including `setmission`, and all 763 slots across 124 identified mission/frontend vtables. These audits cover registration targets; they do not establish that every mission has been played.

The Crash and Hit & Run lifts include their CRT file-descriptor growth continuations. Crash also lifts seven local XNET routines used by its connection-menu code. These include `XNetGetTitleXnAddr` (`0x242EF6`) and its query paths (`0x242E90`, `0x243B34`), preserving the retail pending status without a network object and the 36-byte address copy with initialized state. Both query paths passed a checked-memory harness with the existing IRQL imports; this does not establish socket or System Link support. Scarface lifts its off-center projection helpers, the guest surface-to-BMP routine, the unary hyperbolic math handlers, and the pixel-shader release routine used by PDDI cleanup.

Scarface also lifts the registered `ScriptObject::SetDataField`, `AIBehavior::AimAt`, and `DanceState::EnterDanceVolume` callbacks. The current lift resolves all 830 audited script and wrapper registrations. The regenerated dispatch and three callback bodies are included in the local native runner; gameplay encounters with these callbacks remain unverified.

Scarface played its opening movie and reached the 3D tutorial. Right-stick input moved Tony's camera and advanced the tutorial prompt. The runtime mirrors the game's direct NV2A vertex constant uploads for the Vulkan shaders and handles the movie shader's final combiner when fog is disabled. Its copy-swap back buffer can be sampled through a GPU snapshot. Packed color aliases can transfer depth and stencil through Vulkan without reading pixels back to the CPU. The shared `BlockUntilIdle` binding waits for outstanding GPU work, including the wait Scarface requests before presenting or reading an image.

Scarface draws its sky, its water and more with `D3DRS_MULTISAMPLEMODE` at four samples a pixel (its Direct3D: `0x32DDB0` sets the mode, `0x32D740` halves the positions' scale at `+0x95C` and sets the flag `0x8000`), into a back buffer without samples of its own. On the console the halved pixels still cover the whole surface; the renderer draws at the surface's size, so the halving is taken out (`host/multisample_scale.hpp`). In the training camp some 13 draws a frame are such ones, with the back buffer's own scale (`+0x96C`) at 1.

Across six traced tutorial frames, reusing unchanged GPU snapshots reduced the full-frame copies from six to four per frame. The campaign's WMA decoder is lifted from its executable range and reads its tables from the original XBE. In a 2,800-frame host-clock run, Scarface exited the tutorial, played the campaign intro, responded to movement input during the opening mansion firefight and rendered the following in-engine scenes. DirectSound buffers with an explicit empty route list continue to advance silently. The run reached its frame limit with zero clock warnings.

A 4,750-frame campaign run went down the mansion's lower staircase, reached the Blind Rage tutorial, rendered its first-person view and reached the restart prompt after dying. The runtime now reads ahead when the game fetches a small header from a read-only RCF archive. Audio payload reads covered by that window can reuse the data even when the game skips metadata to reach the payload.

### Remaining game bindings

The Road Rage host registers replacements at addresses specific to its XBE and XDK libraries. Each added title needs its own XDK symbol and calling-convention analysis, then verified graphics, audio, input and game bindings. A shared engine or SDK routine can be reused once its interface and behaviour are verified for the new build. Give each title separate generated sources, settings and saves when its runtime target is added. Check startup, menus and gameplay from the matching disc before enabling that title's player kit.
