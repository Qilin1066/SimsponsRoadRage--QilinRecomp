#!/usr/bin/env python3
"""Check that libraries linked for the Android app are ones it can load.

Each is one game's start-up and the shared runtime, with a stand-in for the
game's code (CMakeLists.txt's roadrage_kit_link_check, or the app's own
self-test and builds). For every one: a shared library for the ABI, laid out
for 16 KB pages, needing only the system libraries every Android 13 has, with
SDL's entry points and one SDL_main, and nothing left to fix in its code. The
game it is for is read from the library itself, and there must be one library
for each of games.sh's games (--any: a few are enough).

  check-android-libs.py --ndk <NDK> [--abi <ABI>] [--soname] [--any] <library>...
"""
import argparse
import importlib.util
from pathlib import Path
import re
import subprocess
import sys

NEEDED = {"libandroid.so", "liblog.so", "libOpenSLES.so", "libdl.so", "libm.so", "libc.so"}
MACHINES = {"arm64-v8a": "AArch64", "x86_64": "Advanced Micro Devices X86-64"}


def games():
    spec = importlib.util.spec_from_file_location("package_android", Path(__file__).with_name("package-android.py"))
    package = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(package)
    return set(package.games())


def check(readelf, library, machine, soname):
    text = subprocess.run([readelf, "--wide", "--file-header", "--program-headers", "--dynamic", "--dyn-syms", library],
                          check=True, capture_output=True, text=True).stdout
    problems = []

    def want(true, problem):
        if not true:
            problems.append(problem)

    want(re.search(r"Type:\s+DYN", text), "not a shared library")
    want(machine in text, f"not for {machine}")
    loads = [line.split() for line in text.splitlines() if line.split()[:1] == ["LOAD"]]
    want(loads and all(int(load[-1], 16) >= 0x4000 for load in loads), "not laid out for 16 KB pages")
    extra = set(re.findall(r"\(NEEDED\).*\[(.+?)\]", text)) - NEEDED
    want(not extra, f"needs {', '.join(sorted(extra))}, which the app doesn't have")
    want("(TEXTREL)" not in text, "its code would have to be changed as it loads, which Android refuses")
    if soname:
        want(re.search(r"\(SONAME\).*\[libmain\.so\]", text), "not named libmain.so")
    # Num, value, size, type, bind, visibility, section, name.
    symbols = {}
    for line in text.splitlines():
        words = line.split()
        if len(words) == 8 and re.fullmatch(r"\d+:", words[0]) and words[6] != "UND":
            symbols[words[7]] = (int(words[1], 16), int(words[2]))
    for name in ("SDL_main", "JNI_OnLoad", "qilin_runner_game"):
        want(name in symbols, f"has no {name}")
    game = ""
    if "qilin_runner_game" in symbols:
        address, size = symbols["qilin_runner_game"]
        for load in loads:  # LOAD, offset, address, physical address, size in the file...
            offset, start, length = int(load[1], 16), int(load[2], 16), int(load[4], 16)
            if start <= address < start + length:
                data = Path(library).read_bytes()[offset + address - start:][:size]
                game = data.rstrip(b"\0").decode("ascii", "replace")
    return game, problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ndk", type=Path, required=True)
    parser.add_argument("--abi", choices=sorted(MACHINES), default="arm64-v8a")
    parser.add_argument("--soname", action="store_true", help="linked by the app itself, as libmain.so")
    parser.add_argument("--any", action="store_true", help="not every game's library is given")
    parser.add_argument("libraries", nargs="+")
    args = parser.parse_args()
    readelf = next((args.ndk / "toolchains/llvm/prebuilt").glob("*/bin/llvm-readelf*"), None)
    if not readelf:
        parser.error(f"no llvm-readelf in {args.ndk}")
    failed, found = False, set()
    for library in args.libraries:
        game, problems = check(readelf, library, MACHINES[args.abi], args.soname)
        if game in found:
            problems.append(f"another library is {game}'s too")
        found.add(game)
        print(f"{Path(library).name}: {game or 'no game'}: {'; '.join(problems) or 'ok'}")
        failed |= bool(problems)
    found.discard("")
    known = games()
    wrong = found - known if args.any else found ^ known
    if wrong:
        print(f"libraries of {', '.join(sorted(found))}, not one for each of {', '.join(sorted(known))}")
    return 1 if failed or wrong else 0


if __name__ == "__main__":
    sys.exit(main())
