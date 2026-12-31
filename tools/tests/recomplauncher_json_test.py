"""recomplauncher.json agrees with itself and with the games there are.

A frontend reads it, nothing here does: a game added without its disc's known
dump or its save folder would only show as a missing mark on a player's screen,
or as saves that aren't backed up.
"""
import json
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parents[2]
manifest = json.loads((root / "recomplauncher.json").read_text(encoding="utf-8"))
builds = (root / "recomp/src/game_builds.hpp").read_text(encoding="utf-8")
failed = []


def check(ok, what):
    if not ok:
        failed.append(what)


inputs = {i["id"]: i for i in manifest["inputs"] if i["role"] == "disc"}  # not the folder for the big files
keys = {m[1]: m[0] for m in re.findall(r'"([A-Z]{2}-\d{3}|E3 2001)", 0x\w+, \d+u,\s*"([a-z0-9-]+)"', builds)}
check(len(keys) == 7 and set(inputs) == set(keys), f"the discs asked for {sorted(inputs)} aren't the builds' {sorted(keys)}")
seen = set()
for key, disc in inputs.items():
    check(keys.get(key, "?") in disc["label"], f"{key}: its label hasn't the disc's serial")
    check(f"--disc={key}:{{input:{key}}}" in manifest["prepare"]["args"], f"{key}: not passed to the setup")
    # (No dump of the E3 demo is recorded.)
    check((len(disc.get("dumps", [])) > 0) == (key != "roadrage-e3"), f"{key}: no known dump")
    for dump in disc.get("dumps", []):
        # A whole Xbox disc, both layers and the video partition: what Redump hashes.
        check(dump.get("size") == 7825162240 and re.fullmatch(r"[0-9a-f]{8}", dump["crc32"]), f"{key}: a dump's size or CRC-32")
        check(dump["crc32"] not in seen, f"{key}: another disc's CRC-32")
        seen.add(dump["crc32"])
saves = []
for game in manifest["games"]:
    check(all(i in inputs for i in game["inputs"]), f"{game['id']}: a disc there isn't")
    check(f"--game={game['inputs'][0]}" in game["args"], f"{game['id']}: starts another game than its disc's")
    check(len(game.get("saves", [])) > 0, f"{game['id']}: no save folder")
    # Where the game started so keeps them: QILIN_SAVE_DIR is {data}/<its key>.
    check(game.get("saves") == [f"{{data}}/{game['inputs'][0]}/partition1"], f"{game['id']}: another game's save folder")
    saves += [s for s in game.get("saves", []) if s not in saves]
check(sorted(i for g in manifest["games"] for i in g["inputs"]) == sorted(inputs), "a disc no game or two games ask for")
configs = [c["file"][0]["path"] for c in manifest["config"]]
check(sorted(configs) == sorted(f"{{data}}/{g['inputs'][0]}/roadrage.ini" for g in manifest["games"]), f"the games' settings files aren't theirs: {configs}")
check(manifest.get("saves") == saves, "the release's saves aren't its games', in their order")
for line in failed:
    print("recomplauncher.json:", line)
sys.exit(1 if failed else 0)
