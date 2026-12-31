# Local route regression checks

`play_routes.py` runs extracted discs through the normal native runners with virtual time and isolated hard disks. It requires a successful exit at the requested final frame, rejects clock warnings, and compares SHA-256 hashes of the final PNG and complete WAV dump.

Record a reference from a build you have inspected.

```powershell
python tools/regression/play_routes.py --runner-dir D:/build --disc "roadrage=D:/discs/road-rage" --baseline work/routes-baseline.json --record
```

Run the same command without `--record` after a change. A mismatch, crash, timeout, missing output, or clock warning produces a nonzero exit code. Logs, audio, screenshots, and the temporary hard disks stay under `work/regression` so a failure can be inspected. The repository ignores `/work/`, including these disc-derived outputs and local reference files. Recording updates the baseline only when every selected route succeeds.

Use `--routes` to supply a JSON file, `--route` to select one or more named routes, and repeat `--disc GAME=PATH` for each game. Each route supplies `name`, `game`, `runner`, `frames`, and `timeout`. Optional `press` and `press_port_2` use the runtime's frame-based controller scripts, and `settings` writes settings files into the route's data folder first (`{"roadrage.ini": "[display]\naspect = 16:9\n"}`). The runner directory contains `qilin_run`, `dark_summit`, `crash_tag_team_racing`, `hit_and_run`, `hit_and_run_usa`, `scarface`, and `roadrage_e3`, with `.exe` added automatically on Windows.

For routes that need unlocked progression, `--seed-saves GAME=PARTITION1_PATH` copies the supplied save folder into each route's private hard disk. The baseline records hashes of the starting save files. Set `"check_saves": true` on a route to also compare the final save files. Seed folders containing symbolic links are rejected. All game writes use the private copy.

To verify persistence across a process restart, add a `reload` object with its own `frames`, `timeout`, and controller script. It starts a new runner on the same private disk after the first phase succeeds. The second phase always clears `QILIN_POKE`, including any inherited setting. Frame and audio hashes from both phases are recorded independently. Either phase can require named save files with `"require_saves": ["UDATA/45410013/000000000041/A.SAV"]`; paths are relative to `partition1`, and their hashes are included in the baseline. An absent required save fails the route.

A baseline mismatch reports the differing fields, such as `audio_sha256` or `reload.frame_sha256`, and writes `actual.json` into that route's artifact folder. This records the route definition and actual frame, audio, and save hashes for inspection without replaying the game. Keep it with the other local regression artifacts.

`roadrage-save-route.json` exercises the stock save menus after a race expires, then boots a separate process, loads `A`, and drives in Entertainment District. The initial phase supplies a two-neighborhood unlock fixture; the reload uses the saved state with no RAM poke. Both phases passed with zero clock warnings and an unchanged `A.SAV` hash. Select this manifest with `--routes tools/regression/roadrage-save-route.json`.

`hit-and-run-routes.json` provides a separate PAL title-screen checkpoint at frame 1,500. Select it with `--routes tools/regression/hit-and-run-routes.json` and supply `--disc hit-and-run=PATH`. This checkpoint has matched both the PNG and WAV hashes in a fresh replay. A driving-mission route still needs virtual-time verification. `hit-and-run-usa-routes.json` is the same checkpoint for the USA/Japan release (`--disc hit-and-run-usa=PATH`).

`roadrage-unlocked-routes.json` exercises Bart in Entertainment District, Springfield Dam, Nuclear Power Plant, Downtown, and Springfield Mountains through frame 4,200. Its `debug_poke` field uses the runtime's existing `QILIN_POKE` facility to set the original neighborhood-count field to six in the isolated guest RAM. All five routes reached gameplay with zero clock warnings. The count's comparison at `0x73860` and the original all-unlock branch at `0x7BDE1` establish the field at `0x207A58`. These fixtures cover unlocked map rendering. Earning unlocks through normal progression remains open.

The routes in `routes.json` reach Road Rage's Evergreen Terrace race with Homer and Sunday Drive with Bart. The other four games need verified virtual-time routes before this becomes a complete release gate. Frame and audio comparisons are intended for the same hardware and runtime settings. The baseline also records the route definition so changing a script requires an explicit reference recording.

`roadrage-head-to-head-routes.json` provides a fresh-disk two-controller race with Homer and Marge in Evergreen Terrace. Both drivers move through frame 4,950 with zero clock warnings, and the final image matched an independent run. The `press_port_2` script confirms and drives the second player. `roadrage-results-routes.json` has a win.

`roadrage-menu-routes.json` covers what the race routes don't, on a fresh disk: Mission Mode's first mission (Newspaper Boxes) run out of time, retried and reloaded through frame 9,000; a race paused, its sound settings opened, quit from the pause menu, and a second race (Sunday Drive) loaded in the same process; and the front end's options pages (Load Game with no saves, Controls, Sound Settings, high scores). A recording and a fresh replay matched every final image and audio dump with zero clock warnings.

`roadrage-results-routes.json` covers what comes after a race and the wide pictures' special cases, each with its settings and, where play alone doesn't get there in a script, a `debug_poke`: a head-to-head win at 16:9 and the way back through loading to the next game's driver page; the side-by-side split at 21:9 with the custom HUD placement; the rating screen's television; a high score's name entry, a starting location unlocked and the game saved, then loaded in a second process; the vehicle unlock; a race with the map hidden; night with the draw distance at 16; the tenth mission; a holiday costume; the cars' shadows under FSR 3. The head-to-head win moves the passenger's pickup and destination onto the cars by pointers into the guest's heap, which hold only for that exact script. The delivery itself is the game's own.

`roadrage-e3-routes.json` plays Road Rage's E3 2001 demo with Homer in Evergreen Terrace: to the first passenger in the car (frame 4,920), and on through the pause menu until the round is over (frame 8,400). Select it with `--routes tools/regression/roadrage-e3-routes.json` and supply `--disc roadrage-e3=PATH`.

`dark-summit-routes.json` reaches playable First Cut at Lower Mountain East through frame 6,400. After fixing virtual GPU completion polling and gain ramps across short mix blocks, two fresh-disk runs matched their final images and entire 5,402,932-frame stereo audio dumps with zero clock warnings. This closes the sparse PCM differences found in the earlier diagnostic runs. Record a fresh baseline after the gain-ramp correction; it intentionally changes fades that span short mix blocks.

`dark-summit-extended-routes.json` continues First Cut through frame 12,000, including the later two-sided draw that previously stopped between frames 11,200 and 11,600. The native replay and a regression reference recording both passed with zero clock warnings after the fix, and their final images matched. The local reference includes the complete audio dump. It shows continued descent and in-game dialogue, without verified challenge completion. Keep this longer route separate from the existing frame-6,400 baseline.

`scarface-routes.json` covers the office tutorial, playable mansion balcony, and the combat tutorial in Cuba. The boot camp checkpoints exercise the water pass with the view fixed and after walking and turning. Select the manifest with `--routes tools/regression/scarface-routes.json` and supply `--disc scarface=PATH`. To check the same captures without the separate render thread, rerun against the same baseline with `QILIN_RENDER_THREAD=0`.
