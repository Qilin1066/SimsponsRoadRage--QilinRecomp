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

## Desktop player kits

The Windows, Linux and macOS packaging scripts use the shared CMake player kit. The desktop build produces a runner archive for each of the four extra profiles. The launcher links the selected runner with the shared Road Rage kit when it builds the game from your disc. Selecting a game changes its disc validation, lift, runner archive and build directory. The launcher remembers the last selection and each title’s disc independently. Each runner uses its own save location. Windows has local smoke coverage. Native Linux and macOS multi-game verification and the four extra iOS profiles remain pending.

All five Windows profiles accept an extracted disc or Xbox ISO/XISO. Use **Scan disc library** to find exact build matches under a ROMs folder, including extracted folders with `.xiso` in the name. Scanning only reads disc data. Select a matched disc to prepare that game. The launcher extracts actual ISO/XISO files into the game's work directory on first use and runs from the extracted copy. Generated C++, executables and logs for the additional titles go under `work/<game-key>`.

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
| The Simpsons: Hit & Run | 19,012 of 19,012 | 77 |

The counts can change as each build's code regions and entry points are established. Review the local `failures.txt` and coverage for each title.

The five host profiles implement the XDK's empty-slot mount and unmount results for memory units. Controller feedback can signal an event on completion. When SDL replaces a controller between polls, XInput reports both removal and insertion on that port. The game can open the replacement before closing the old handle. A display reset rebuilds the implicit guest surfaces and Vulkan framebuffers. It can change dimensions, back-buffer count, depth configuration, supported sample modes and color formats while preserving offscreen targets and textures. The final device release runs the original guest resource cleanup and then reclaims the host push buffer and Vulkan device. The stock cleanup's Xbox hardware paths require inactive display queues in the host runtime.

The shared file bindings return stable 100-nanosecond timestamps and apply explicit last-write times on writable Xbox drives. Road Rage uses these timestamps to validate utility-drive cache copies. An open RCF archive can keep two read-ahead windows for interleaved audio headers. A payload can span adjacent or overlapping windows without rereading covered bytes; at a gap or the end of cached data, the runtime reads the remainder from the disc stream.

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

Crash's XAPI fiber switches use Win32 fibers on Windows, `ucontext` on glibc Linux (x86-64 and ARM64) and Intel macOS, and an ARM64 context-switch shim on Apple Silicon macOS. The Windows fiber lifecycle passed a local smoke test. Native Linux and macOS fiber execution remains to be verified.

A retail registration audit checked 1,641 calls across Crash's two script registrar variants; their candidate code callbacks already resolve in the current dispatch table. The audit found no omitted gameplay switch sites. A fresh virtual-time run completed the hard-disk check and reached new-game setup by frame 17,500 with zero clock warnings. A kart race and battle still need verified routes.

### The Simpsons: Hit & Run and Scarface

Configure `QILIN_HIT_AND_RUN_GEN_DIR` or `QILIN_SCARFACE_GEN_DIR` with the corresponding complete experimental lift, then build `hit_and_run` or `scarface`. Both Windows headless runners created a 640×480 Vulkan device. Hit & Run reached Talk to Marge and moved Homer around the house using scripted controller input in a 7,800-frame run. It initialized I3DL2 reverb from its original effects image and reads Vulkan occlusion counts during world rendering.

A 9,600-frame PAL host-clock run activated `Drive to the Kwik-E-Mart`, drove the Family Sedan out of the driveway, steered, braked, and exited beside a residential fence, with zero clock warnings. The Kwik-E-Mart checkpoint and interior load remain unverified. The PAL title passes refresh rate zero on its device creation and reset paths. The current runner's NTSC-M console settings imply nominal 60 Hz output, consistent with its 59.94 Hz cadence; selectable PAL50/PAL60 encoder modes are not exposed.

The PAL lifter discovers the array-entry destructor before trying heuristic code boundaries, so cleanup callers can reach its lifted body from the game's destructor thunk. It also includes the registered `SetCompletionDialog` mission-command handler and PDDI's fallback shader factory. The engine reaches both through indirect calls.

The retail callback audit resolves all 245 checked Hit & Run script registrations and all 1,179 slots across 165 identified mission/frontend vtables. Road Rage resolves all 55 checked mission, vehicle, and character script registrations, including `setmission`, and all 763 slots across 124 identified mission/frontend vtables. These audits cover registration targets; they do not establish that every mission has been played.

The Crash and Hit & Run lifts include their CRT file-descriptor growth continuations. Crash also lifts seven local XNET routines used by its connection-menu code. These include `XNetGetTitleXnAddr` (`0x242EF6`) and its query paths (`0x242E90`, `0x243B34`), preserving the retail pending status without a network object and the 36-byte address copy with initialized state. Both query paths passed a checked-memory harness with the existing IRQL imports; this does not establish socket or System Link support. Scarface lifts its off-center projection helpers, the guest surface-to-BMP routine, the unary hyperbolic math handlers, and the pixel-shader release routine used by PDDI cleanup.

Scarface also lifts the registered `ScriptObject::SetDataField`, `AIBehavior::AimAt`, and `DanceState::EnterDanceVolume` callbacks. The current lift resolves all 830 audited script and wrapper registrations. The regenerated dispatch and three callback bodies are included in the local native runner; gameplay encounters with these callbacks remain unverified.

Scarface played its opening movie and reached the 3D tutorial. Right-stick input moved Tony's camera and advanced the tutorial prompt. The runtime mirrors the game's direct NV2A vertex constant uploads for the Vulkan shaders and handles the movie shader's final combiner when fog is disabled. Its copy-swap back buffer can be sampled through a GPU snapshot. Packed color aliases can transfer depth and stencil through Vulkan without reading pixels back to the CPU. The shared `BlockUntilIdle` binding waits for outstanding GPU work, including the wait Scarface requests before presenting or reading an image.

Across six traced tutorial frames, reusing unchanged GPU snapshots reduced the full-frame copies from six to four per frame. The campaign's WMA decoder is lifted from its executable range and reads its tables from the original XBE. In a 2,800-frame host-clock run, Scarface exited the tutorial, played the campaign intro, responded to movement input during the opening mansion firefight and rendered the following in-engine scenes. DirectSound buffers with an explicit empty route list continue to advance silently. The run reached its frame limit with zero clock warnings.

A 4,750-frame campaign run went down the mansion's lower staircase, reached the Blind Rage tutorial, rendered its first-person view and reached the restart prompt after dying. The runtime now reads ahead when the game fetches a small header from a read-only RCF archive. Audio payload reads covered by that window can reuse the data even when the game skips metadata to reach the payload.

### Remaining game bindings

The Road Rage host registers replacements at addresses specific to its XBE and XDK libraries. Each added title needs its own XDK symbol and calling-convention analysis, then verified graphics, audio, input and game bindings. A shared engine or SDK routine can be reused once its interface and behaviour are verified for the new build. Give each title separate generated sources, settings and saves when its runtime target is added. Check startup, menus and gameplay from the matching disc before enabling that title's player kit.
