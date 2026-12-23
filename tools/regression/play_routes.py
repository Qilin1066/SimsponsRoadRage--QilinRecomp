#!/usr/bin/env python3
"""Replay local game routes and compare frame/audio hashes without distributing disc data."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()

def save_files(folder):
    hashes = {}
    for path in sorted(folder.rglob("*")):
        if path.is_symlink():
            raise RuntimeError("save folders must contain regular files and directories")
        if path.is_file():
            hashes[path.relative_to(folder).as_posix()] = sha256(path)
    return hashes


def mismatch_paths(expected, actual, prefix=""):
    if isinstance(expected, dict) and isinstance(actual, dict):
        differences = []
        for key in sorted(expected.keys() | actual.keys()):
            path = f"{prefix}.{key}" if prefix else key
            if key not in expected or key not in actual:
                differences.append(path)
            else:
                differences.extend(mismatch_paths(expected[key], actual[key], path))
        return differences
    return [prefix or "<root>"] if expected != actual else []


def run_phase(executable, disc, disk, folder, phase, debug_poke=None):
    folder.mkdir(parents=True, exist_ok=True)
    frames = folder / "frames"
    frames.mkdir()
    audio, log = folder / "audio.wav", folder / "run.log"
    frame_count = int(phase["frames"])
    command = [
        str(executable), "--headless", "--virtual-time",
        "--data-dir", str(disk), "--frames", str(frame_count),
        "--dump-frames", str(frames), "--dump-every", str(frame_count),
        "--dump-audio", str(audio),
    ]
    if phase.get("press"):
        command.extend(["--press", phase["press"]])
    if phase.get("press_port_2"):
        command.extend(["--press-port", "2", phase["press_port_2"]])
    command.append(str(disc))
    environment = os.environ.copy()
    environment.pop("QILIN_POKE", None)
    if debug_poke:
        environment["QILIN_POKE"] = debug_poke
    with log.open("wb") as stream:
        completed = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT,
                                   timeout=float(phase["timeout"]), env=environment)
    if completed.returncode:
        raise RuntimeError(f"runner exited {completed.returncode}, log {log}")
    output = log.read_text(encoding="utf-8", errors="replace")
    if re.search(r"time going backwards|clock warnings?:\s*[1-9]", output, re.IGNORECASE):
        raise RuntimeError(f"clock warnings, log {log}")
    if f"{frame_count} frames presented" not in output:
        raise RuntimeError(f"runner exited before the final frame, log {log}")
    final_frame = frames / f"frame_{frame_count:05}.png"
    if not final_frame.is_file() or not audio.is_file() or audio.stat().st_size <= 44:
        raise RuntimeError(f"final frame or audio missing, log {log}")
    result = {"frame_sha256": sha256(final_frame), "audio_sha256": sha256(audio)}
    if phase.get("check_saves") or phase.get("require_saves"):
        hashes = save_files(disk / "partition1")
        missing = set(phase.get("require_saves", [])) - hashes.keys()
        if missing:
            raise RuntimeError("required saves missing: " + ", ".join(sorted(missing)))
        result["save_files_sha256"] = hashes
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--routes", type=Path, default=Path(__file__).with_name("routes.json"))
    parser.add_argument("--runner-dir", type=Path, required=True)
    parser.add_argument("--disc", action="append", default=[], metavar="GAME=PATH")
    parser.add_argument("--seed-saves", action="append", default=[], metavar="GAME=PARTITION1_PATH",
                        help="Copy existing progression into each isolated route disk")
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=Path("work/regression"))
    parser.add_argument("--route", action="append", help="Run only the named route, repeatable")
    parser.add_argument("--record", action="store_true", help="Record the selected routes after they all succeed")
    args = parser.parse_args()
    discs = {}
    for disc in args.disc:
        game, separator, path = disc.partition("=")
        if not separator or not game or not path:
            parser.error("--disc requires GAME=PATH")
        discs[game] = Path(path).resolve()
    seeds = {}
    for seed in args.seed_saves:
        game, separator, path = seed.partition("=")
        if not separator or not game or not path or not Path(path).is_dir():
            parser.error("--seed-saves requires GAME=PARTITION1_PATH pointing to a directory")
        seeds[game] = Path(path).resolve()
    seed_hashes = {}
    try:
        for game, folder in seeds.items():
            seed_hashes[game] = save_files(folder)
    except (OSError, RuntimeError) as error:
        parser.error(str(error))

    routes = json.loads(args.routes.read_text(encoding="utf-8"))["routes"]
    names = [route["name"] for route in routes]
    if len(names) != len(set(names)):
        parser.error("route names must be unique")
    selected = set(args.route or names)
    if selected - set(names):
        parser.error("unknown routes: " + ", ".join(sorted(selected - set(names))))
    routes = [route for route in routes if route["name"] in selected]
    if not routes:
        parser.error("no routes selected")
    baseline = json.loads(args.baseline.read_text(encoding="utf-8")) if args.baseline.exists() else {}
    if not args.record and selected - baseline.keys():
        parser.error("baseline has no entry for: " + ", ".join(sorted(selected - baseline.keys())))

    # Resolve every dependency before running a route.
    for route in routes:
        if route["game"] not in discs or not discs[route["game"]].exists():
            parser.error("provide an extracted disc with --disc " + route["game"] + "=PATH")
        executable = args.runner_dir / route["runner"]
        if not executable.is_file() and executable.with_suffix(".exe").is_file():
            executable = executable.with_suffix(".exe")
        if not executable.is_file():
            parser.error("runner missing: " + str(executable))
        route["executable"] = executable.resolve()
        for phase in [route] + ([route["reload"]] if "reload" in route else []):
            if int(phase["frames"]) <= 0 or float(phase["timeout"]) <= 0:
                parser.error("frame and timeout limits must be positive")
            required = phase.get("require_saves", [])
            if not isinstance(required, list) or any(not isinstance(path, str) for path in required):
                parser.error("require_saves must be a list of partition1-relative filenames")
        settings = route.get("settings", {})
        if not isinstance(settings, dict) or any(Path(name).name != name or not isinstance(text, str) for name, text in settings.items()):
            parser.error("settings must map plain filenames to their text")
        if "reload" in route and "debug_poke" in route["reload"]:
            parser.error("reload phases cannot use debug_poke")

    args.output.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="routes-", dir=args.output)).resolve()
    results = {}
    failed = False
    for index, route in enumerate(routes):
        folder = run / str(index)
        disk = folder / "disk"
        disk.mkdir(parents=True)
        try:
            if route["game"] in seeds:
                shutil.copytree(seeds[route["game"]], disk / "partition1")
                if save_files(disk / "partition1") != seed_hashes[route["game"]]:
                    raise RuntimeError("seed saves changed while copying")
            for name, text in route.get("settings", {}).items():
                (disk / name).write_text(text, encoding="utf-8")
            result = {
                "route": {key: value for key, value in route.items() if key != "executable"},
                **run_phase(route["executable"], discs[route["game"]], disk, folder,
                            route, route.get("debug_poke")),
            }
            if route["game"] in seeds:
                result["seed_saves_sha256"] = seed_hashes[route["game"]]
            if "reload" in route:
                result["reload"] = run_phase(route["executable"], discs[route["game"]], disk,
                                             folder / "reload", route["reload"])
            results[route["name"]] = result
            if not args.record and baseline[route["name"]] != result:
                actual = folder / "actual.json"
                actual.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
                fields = mismatch_paths(baseline[route["name"]], result)
                raise RuntimeError("baseline differs in " + ", ".join(fields) + "; actual result " + str(actual))
            print(route["name"] + ": passed", flush=True)
        except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
            print(f"{route['name']}: FAILED ({error}), artifacts {folder}", flush=True)
            failed = True
    if args.record and not failed:
        baseline.update(results)
        args.baseline.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=args.baseline.parent,
                                         prefix=args.baseline.name + ".", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(json.dumps(baseline, indent=2) + "\n")
        try:
            temporary.replace(args.baseline)
        finally:
            temporary.unlink(missing_ok=True)
    print("Artifacts " + str(run), flush=True)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
