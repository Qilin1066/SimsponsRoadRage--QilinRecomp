# Local route regression checks

`play_routes.py` runs extracted discs through the normal native runners with virtual time and isolated hard disks. It requires a successful exit at the requested final frame, rejects clock warnings, and compares SHA-256 hashes of the final PNG and complete WAV dump.

Record a reference from a build you have inspected.

```powershell
python tools/regression/play_routes.py --runner-dir D:/build --disc "roadrage=D:/discs/road-rage" --baseline work/routes-baseline.json --record
```

Run the same command without `--record` after a change. A mismatch, crash, timeout, missing output, or clock warning produces a nonzero exit code. Logs, audio, screenshots, and the temporary hard disks stay under `work/regression` so a failure can be inspected. The repository ignores `/work/`, including these disc-derived outputs and local reference files. Recording updates the baseline only when every selected route succeeds.

Use `--routes` to supply a JSON file, `--route` to select one or more named routes, and repeat `--disc GAME=PATH` for each game. Each route supplies `name`, `game`, `runner`, `frames`, and `timeout`. Optional `press` and `press_port_2` use the runtime's frame-based controller scripts. The runner directory contains `qilin_run`, `dark_summit`, `crash_tag_team_racing`, `hit_and_run`, and `scarface`, with `.exe` added automatically on Windows.

For routes that need unlocked progression, `--seed-saves GAME=PARTITION1_PATH` copies the supplied save folder into each route's private hard disk. The baseline records hashes of the starting save files. Set `"check_saves": true` on a route to also compare the final save files. Seed folders containing symbolic links are rejected. All game writes use the private copy.

`hit-and-run-routes.json` provides a separate PAL title-screen checkpoint at frame 1,500. Select it with `--routes tools/regression/hit-and-run-routes.json` and supply `--disc hit-and-run=PATH`. This checkpoint has matched both the PNG and WAV hashes in a fresh replay. A driving-mission route still needs virtual-time verification.

`roadrage-unlocked-routes.json` exercises Bart in Entertainment District through frame 4,200. Its `debug_poke` field uses the runtime's existing `QILIN_POKE` facility to set the original neighborhood-count field to six in the isolated guest RAM. The route completed with zero clock warnings. The count's comparison at `0x73860` and the original all-unlock branch at `0x7BDE1` establish the field at `0x207A58`. This fixture covers unlocked map rendering. Normal progression, saving, and reload verification remain open.

The checked-in routes reach Road Rage's Evergreen Terrace race with Homer and Sunday Drive with Bart. Additional levels, drivers, results screens, and the other four games need verified virtual-time routes before this becomes a complete release gate. Frame and audio comparisons are intended for the same hardware and runtime settings. The baseline also records the route definition so changing a script requires an explicit reference recording.
