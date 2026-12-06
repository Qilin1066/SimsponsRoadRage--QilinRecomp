# Local route regression checks

`play_routes.py` runs extracted discs through the normal native runners with virtual time and isolated hard disks. It requires a successful exit at the requested final frame, rejects clock warnings, and compares SHA-256 hashes of the final PNG and complete WAV dump.

Record a reference from a build you have inspected.

```powershell
python tools/regression/play_routes.py --runner-dir D:/build --disc "roadrage=D:/discs/road-rage" --baseline work/routes-baseline.json --record
```

Run the same command without `--record` after a change. A mismatch, crash, timeout, missing output, or clock warning produces a nonzero exit code. Logs, audio, screenshots, and the temporary hard disks stay under `work/regression` so a failure can be inspected. The repository ignores `/work/`, including these disc-derived outputs and local reference files. Recording updates the baseline only when every selected route succeeds.

Use `--routes` to supply a JSON file, `--route` to select one or more named routes, and repeat `--disc GAME=PATH` for each game. Each route supplies `name`, `game`, `runner`, `frames`, and `timeout`. Optional `press` and `press_port_2` use the runtime's frame-based controller scripts. The runner directory contains `qilin_run`, `dark_summit`, `crash_tag_team_racing`, `hit_and_run`, and `scarface`, with `.exe` added automatically on Windows.

The checked-in route reaches Road Rage's Evergreen Terrace race with Homer. Additional levels, drivers, modes, and the other four games need verified virtual-time routes before this becomes a complete release gate. Frame and audio comparisons are intended for the same hardware and runtime settings. The baseline also records the route definition so changing a script requires an explicit reference recording.
