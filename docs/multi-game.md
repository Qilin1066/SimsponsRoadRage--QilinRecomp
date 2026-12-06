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

## Current lift results

The counts cover functions selected by each build's current profile. Call-target stubs record dependencies that still need a body or runtime binding. A successful lift is a step toward a runnable build.

| Game | Functions lifted | Call-target stubs |
|---|---:|---:|
| Crash Tag Team Racing | 18,920 of 18,920 | 171 |
| Dark Summit | 11,349 of 11,349 | 100 |
| Scarface: The World Is Yours | 23,081 of 23,081 | 160 |
| The Simpsons: Hit & Run | 18,568 of 18,568 | 145 |

The counts can change as each build's code regions and entry points are established. Review the local `failures.txt` and coverage for each title.

## Runtime bring-up

### Dark Summit

The separate `dark_summit` target runs headlessly with the shared Xbox kernel and Vulkan renderer. Its default data directory is `qilin/dark-summit` under the platform's per-user data directory.

```sh
qilin lift "<extracted Dark Summit folder>" --any-build --out "$PWD/analysis-out/dark-summit/gen"
cmake -S . -B build -DQILIN_DARK_SUMMIT_GEN_DIR="$PWD/analysis-out/dark-summit/gen"
cmake --build build --config Release --target dark_summit
dark_summit --headless "<extracted Dark Summit folder>"
```

The generated directory contains a build marker written after a complete lift. The runner also checks that the XBE matches the Dark Summit profile before entering guest code.

The Windows headless test entered the title, ran the CRT initializers and started its worker thread. The shared `Direct3D_CreateDevice` creates a 640×480 Vulkan device with two back buffers and D24S8 depth using Dark Summit's D3D globals and startup routines. Guest framebuffer transfers preserve the RGB565 layout requested by Dark Summit. The renderer uses its existing RGBA8 images internally.

On Windows, the runner rendered the copyright screen and completed a 16-frame headless run on the default host clock. Startup now runs the guest texture swizzle and palette routines, initialises the shared DirectSound mixer and loads the game's effect image. A longer host-clock run passed frame 20 and stopped at `D3DDevice_SetRenderState_DoNotCullUncompressed` (`0x15B0C0`) before reaching the title screen. Dark Summit's 3D voice path still needs its own bindings.

Use the default host clock for startup past the copyright screen. Virtual performance-counter queries now advance by at least one ACPI timer tick per call, which removed the repeated clock warnings. The virtual-time probe still timed out after two frames.

### Crash Tag Team Racing

Set `QILIN_CRASH_TAG_TEAM_RACING_GEN_DIR` to the output of a complete experimental lift of the registered Crash XBE, then build the `crash_tag_team_racing` target. The runner accepts only the matching USA XBE. The Windows probe passed XAPI setup and the CRT initializers, then stopped at the `XInitDevices` entry at `0x2B2BDC`.

### The Simpsons: Hit & Run and Scarface

Configure `QILIN_HIT_AND_RUN_GEN_DIR` or `QILIN_SCARFACE_GEN_DIR` with the corresponding complete experimental lift, then build `hit_and_run` or `scarface`. Both Windows headless runners passed the XPP static initializers. Hit & Run reached the Xbox kernel's `NtCreateSemaphore` (ordinal 193) after starting a worker thread. Scarface reached the D3D adapter-mode count query at `0x329550`.

### Remaining game bindings

The Road Rage host registers replacements at addresses specific to its XBE and XDK libraries. Each added title needs its own XDK symbol and calling-convention analysis, then verified graphics, audio, input and game bindings. A shared engine or SDK routine can be reused once its interface and behaviour are verified for the new build. Give each title separate generated sources, settings and saves when its runtime target is added. Check startup, menus and gameplay from the matching disc before enabling that title's player kit.
