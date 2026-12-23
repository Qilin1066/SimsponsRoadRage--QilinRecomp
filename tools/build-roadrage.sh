#!/bin/sh
# Builds the game in one go on Linux or macOS, as ApbArcade--QilinRecomp's
# build script does: the recompiler, the lift of your disc's default.xbe,
# then the game. Run it again after a `git pull`: only what changed is
# rebuilt (the lift leaves unchanged files alone).
#
#   tools/build-roadrage.sh [disc] [--run]
#
# disc is your extracted disc, the folder holding default.xbe, the .rcf files
# and the art, movies and sound folders, or its disc image (.iso, .xiso or .001),
# which is extracted to build-game/disc. With none it uses the one it used last (build-game/disc-folder.txt). The lifted code goes to
# build-game/gen, which git ignores: it's made from your disc and never
# leaves your computer. Needs CMake 3.25 and GCC 14 or Clang 19 (Xcode 16 on macOS);
# the README lists the Linux packages SDL needs for a window and sound.
set -eu
# (CDPATH cleared for each cd below: with it set, cd prints the folder and
# root, or the disc's folder, would hold it twice.)
root=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
build="$root/build-game"
disc=""
run=0
for arg in "$@"; do
    case "$arg" in
        --run) run=1 ;;
        -h|--help)
            echo "usage: tools/build-roadrage.sh [disc-folder or image] [--run]"
            exit 0 ;;
        -*)
            # A mistyped option (--rnu) was taken for the disc folder, and
            # the error then blamed the disc.
            echo "unknown option $arg (usage: tools/build-roadrage.sh [disc-folder or image] [--run])" >&2
            exit 2 ;;
        *)
            if [ -n "$disc" ]; then
                echo "one disc only: \"$disc\" and \"$arg\" (a path with spaces in its name needs quotes)" >&2
                exit 2
            fi
            disc=$arg ;;
    esac
done
if ! command -v cmake >/dev/null 2>&1; then
    echo "cmake isn't installed (or not on PATH): this script needs CMake 3.25 or later and GCC 14 or Clang 19; see Building in README.md" >&2
    exit 1
fi

if [ -z "$disc" ] && [ -f "$build/disc-folder.txt" ]; then
    disc=$(cat "$build/disc-folder.txt")
fi
if [ -z "$disc" ]; then
    echo "usage: tools/build-roadrage.sh <disc> [--run]   (your extracted disc, the folder holding default.xbe, or its .iso)" >&2
    exit 2
fi
# In any case, as qilin and the game read it: an extraction may change the
# disc's capitals (DEFAULT.XBE, MOVIES), and Linux and macOS tell them apart
# (such a folder was refused here, though qilin identify takes it).
has_entry() {
    for entry in "$disc"/* "$disc"/.[!.]*; do
        [ -e "$entry" ] || continue
        name=$(basename "$entry" | tr '[:upper:]' '[:lower:]')
        [ "$name" = "$1" ] && return 0
    done
    return 1
}
image=
if [ -f "$disc" ]; then
    case $(printf '%s' "$disc" | tr '[:upper:]' '[:lower:]') in
        *.iso|*.xiso|*.001) image=$(CDPATH= cd "$(dirname "$disc")" && pwd)/$(basename "$disc") ;;
        */default.xbe|default.xbe) disc=$(dirname "$disc") ;;
    esac
fi
if [ -z "$image" ]; then
    if [ ! -d "$disc" ]; then
        echo "$disc isn't a folder or a disc image (.iso, .xiso, .001): give the folder you extracted your disc into (it holds default.xbe and the art, movies and sound folders)" >&2
        exit 1
    fi
    for needed in default.xbe art movies sound; do
        if ! has_entry "$needed"; then
            echo "$disc has no $needed: extract the whole disc image (for example with extract-xiso or xdvdfs) and give the folder that holds default.xbe" >&2
            exit 1
        fi
    done
    disc=$(CDPATH= cd "$disc" && pwd)
fi

# How many files to compile at once: one for each processor, and no more than
# the memory holds at a gigabyte each. (`cmake --build --parallel` alone has
# make start all the game's files at once, which took tens of gigabytes.)
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-}
if [ -z "$jobs" ]; then
    jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
    if [ -r /proc/meminfo ]; then
        room=$(awk '/^MemAvailable:/ { print int($2 / 1048576) }' /proc/meminfo)
    else
        room=$(sysctl -n hw.memsize 2>/dev/null | awk '{ print int($1 / 1073741824) - 2 }')
    fi
    if [ -n "$room" ] && [ "$room" -lt "$jobs" ]; then jobs=$room; fi
    [ "$jobs" -ge 1 ] || jobs=1
fi

# A build folder made where the project no longer is (moved, renamed or
# copied since): CMake refuses it, so its configuration is made again.
if [ -f "$build/CMakeCache.txt" ] &&
   ! [ "$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "$build/CMakeCache.txt")" -ef "$build" ]; then
    echo "The project's folder has moved since the last build: configuring again."
    rm -rf "$build/CMakeCache.txt" "$build/CMakeFiles"
fi

step() { printf '\n== %s\n' "$1"; }
mkdir -p "$build/gen"
step "Configuring"
cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DQILIN_GEN_DIR="$build/gen"
step "Building the recompiler"
cmake --build "$build" --target qilin --parallel "$jobs"
step "Checking the disc"
# identify (recomp/src/identify.hpp) says what the folder is in a sentence
# for the player: another game or release, a damaged or incomplete copy, a
# folder it can't read. (Exit 0: the supported build; 3: another one; 2:
# unusable.) Its JSON's "message" is shown as it is. --build, as the
# launcher passes it: without it, another game the recompiler knows for
# analysis only (Crash Tag Team Racing, ...) answers 0 too, and the lift
# then failed with a research message.
identity=$("$build/qilin" identify "${image:-$disc}" --json --build roadrage --allow-disc-image) && status=0 || status=$?
if [ "$status" != 0 ]; then
    message=$(printf '%s\n' "$identity" | sed -n 's/.*"message": "\(.*\)"}$/\1/p' | sed 's/\\"/"/g; s/\\\\/\\/g')
    # (Not "${message:-... can't ...}": bash reads a quote inside ${...} as
    # opening one, even within double quotes, and the whole script failed
    # to parse here, after the recompiler's build.)
    [ -n "$message" ] || message="${image:-$disc} can't be used (qilin identify: $identity)"
    echo "$message" >&2
    echo "This port needs The Simpsons: Road Rage, the USA release (EA-019)." >&2
    exit 1
fi
# (Remembered now that it's known to be the right one.)
[ -n "$image" ] || printf '%s\n' "$disc" > "$build/disc-folder.txt"
if [ -n "$image" ]; then
    # Extracted once: again only for another image, or after an extraction
    # that didn't finish (the stamp is written after it).
    disc="$build/disc"
    stamp=$(ls -ln "$image")
    if [ ! -s "$disc/default.xbe" ] || [ "$(cat "$build/disc-image.txt" 2>/dev/null)" != "$stamp" ]; then
        step "Extracting the disc image (a minute or two)"
        rm -f "$build/disc-image.txt"
        "$build/qilin" extract "$image" --out "$disc"
        printf '%s\n' "$stamp" > "$build/disc-image.txt"
    fi
    printf '%s\n' "$disc" > "$build/disc-folder.txt"
fi
step "Recompiling default.xbe into C++"
"$build/qilin" lift "$disc" --out "$build/gen"
if [ -s "$build/gen/failures.txt" ]; then
    echo "qilin couldn't recompile all of default.xbe (see $build/gen/failures.txt)" >&2
    exit 1
fi
step "Configuring with the recompiled code"
cmake -S "$root" -B "$build"
step "Building the game (the first time compiles all of it: 10 to 40 minutes)"
cmake --build "$build" --target qilin_run --parallel "$jobs"

printf '\nBuilt: %s\nRun it with: "%s" "%s"\n' "$build/qilin_run" "$build/qilin_run" "$disc"
if [ "$run" = 1 ]; then exec "$build/qilin_run" "$disc"; fi
