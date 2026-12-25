#!/bin/sh
# Checks the iOS kit as the Mac app's "Play on iPad" uses it (CI, on a Mac
# with Xcode), as Toy Commander's (ToyCommander--QilinRecomp) does:
#   tools/player-kit/check-ios-kit.sh <ios-kit> [<simulator ios-kit>]
# The kit's layout and archives; then each game's app built as README-ios.txt
# says, with tools/player-kit/link_check.cpp (an empty function table) as
# the lifted code: compiled with build-flags.txt, archived with the runner, and linked by the
# kit's Xcode project for a device, unsigned. With a Simulator kit, the same
# for the Simulator, and the app installed on an iPad Simulator and started
# in its self test (QILIN_IOS_SELFTEST=1): with no game data it must reach
# the "no game data" message, then, on the game's 16 MB stack, map the
# guest's memory (4 GB reserved, RAM at its three addresses), open its window
# and draw with MoltenVK.
set -eu
[ $# -eq 1 ] || [ $# -eq 2 ] || { echo "usage: $0 <ios-kit> [<simulator ios-kit>]" >&2; exit 2; }
kit=$(CDPATH= cd "$1" && pwd)
sim=
[ $# -ge 2 ] && sim=$(CDPATH= cd "$2" && pwd)
here=$(CDPATH= cd "$(dirname "$0")" && pwd)
. "$here/games.sh"
. "$here/smoke-flags.sh"
EXE=${EXE%.exe}
fail() { echo "check-ios-kit: $*" >&2; exit 1; }
scratch=$(mktemp -d)
udid=
booted_here=false
cleanup() {
    if $booted_here; then xcrun simctl shutdown "$udid" >/dev/null 2>&1 || true; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
default_game=$game
game_keys="$default_game $extra_games"
mkdir "$scratch/profiles"
GAME_TXT_IOS=1 write_desktop_game_profiles "$scratch/profiles"

# The layout.
layout() {  # <kit>
    for f in lib/lib${default_game}_ios_kit.a include/guest.hpp include/x87_math.hpp build-flags.txt README-ios.txt VERSION \
             xcode/QilinGame.xcodeproj/project.pbxproj xcode/QilinGame.xcodeproj/xcshareddata/xcschemes/QilinGame.xcscheme \
             xcode/Info.plist xcode/Game.xcconfig xcode/QilinGame.xcconfig xcode/app.c \
             xcode/Assets.xcassets/Contents.json xcode/Assets.xcassets/AppIcon.appiconset/Contents.json \
             xcode/Assets.xcassets/AppIcon.appiconset/AppIcon.png; do
        [ -f "$1/$f" ] || fail "missing: $1/$f"
    done
    plutil -lint "$1/xcode/Info.plist" >/dev/null
    if grep -q '^native' "$1/build-flags.txt"; then fail "build-flags.txt has a native line"; fi
    grep -q '^cxxflags = -target arm64-apple-ios16.0' "$1/build-flags.txt" || fail "build-flags.txt: no iOS 16 target"
    grep -qx "kit_lib = lib/lib${default_game}_ios_kit.a" "$1/build-flags.txt" || fail "wrong shared archive"
    grep -Fxq 'game_lib = lib/lib$game_ios.a' "$1/build-flags.txt" || fail "wrong runner archive setting"
    for key in $game_keys; do
        archive="$1/lib/lib${key}_ios.a"
        [ -f "$archive" ] || fail "missing: $archive"
        [ "$(lipo -archs "$archive")" = arm64 ] || fail "$archive isn't arm64 only"
        nm -g "$archive" 2>/dev/null | grep -q ' T _main$' || fail "no main in $archive"
    done
    shared="$1/lib/lib${default_game}_ios_kit.a"
    [ "$(lipo -archs "$shared")" = arm64 ] || fail "the shared archive isn't arm64 only"
    # MoltenVK is in it, and what volk is given from it.
    nm -g "$shared" 2>/dev/null | grep -q ' T _vkGetInstanceProcAddr$' || fail "no MoltenVK in the archive"
}
layout "$kit"
grep -qx 'sdk = iphoneos' "$kit/build-flags.txt" || fail "the device kit's sdk isn't iphoneos"

# The app, built as the launcher builds it. Sets $app.
build_app() {  # <kit> <sdk> <destination> <name> <game>
    # (A folder with a space: the player's work folder is in Application Support.)
    k=$1 sdk=$2 destination=$3 game=$5 work="$scratch/$4 $5 build"
    profile="$scratch/profiles/games/$game.txt"
    app_title=$(sed -n 's/^title=//p' "$profile")
    app_exe=$(sed -n 's/^exe=//p' "$profile")
    app_exe=${app_exe:-$EXE}
    mkdir -p "$work"
    ios_cxxflags=$(smoke_flag_value cxxflags "$k/build-flags.txt") || fail "build-flags.txt has no cxxflags"
    ios_clang() { xcrun --sdk "$sdk" clang++ "$@"; }
    cp "$here/link_check.cpp" "$work/stand_in.cpp"
    echo "> xcrun --sdk $sdk clang++ $ios_cxxflags -c stand_in.cpp"
    (cd "$work" && smoke_build "$k" "$game" "$ios_cxxflags" '' ios_clang '' -c stand_in.cpp -o stand_in.o)
    xcrun --sdk "$sdk" libtool -static -o "$work/liblifted.a" "$work/stand_in.o" "$k/lib/lib${game}_ios.a"
    cp -R "$k/xcode" "$work/xcode"  # as the launcher does: the app's own copy is read-only
    xcodebuild -project "$work/xcode/QilinGame.xcodeproj" -scheme QilinGame -configuration Release \
        -destination "$destination" -derivedDataPath "$work/derived" \
        CODE_SIGNING_ALLOWED=NO DEVELOPMENT_TEAM= PRODUCT_BUNDLE_IDENTIFIER="io.github.qilin1066.$game-check" \
        QILIN_GAME="$game" QILIN_DISPLAY_NAME="$app_title" PRODUCT_NAME="$app_exe" \
        QILIN_LIFTED_LIB="$work/liblifted.a" QILIN_KIT_LIB="$k/lib/lib${default_game}_ios_kit.a" QILIN_IOS_KIT="$k" build
    app="$work/derived/Build/Products/Release-$sdk/$app_exe.app"
    [ -d "$app" ] || fail "no $app"
    [ -f "$app/$app_exe" ] || fail "the app has no program $app_exe"
    lipo -archs "$app/$app_exe" | grep -qx arm64 || fail "the app's program isn't arm64"
    plist="$app/Info.plist"
    [ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$plist")" = "$app_exe" ] || fail "CFBundleExecutable"
    [ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$plist")" = "io.github.qilin1066.$game-check" ] || fail "CFBundleIdentifier"
    [ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleDisplayName' "$plist")" = "$app_title" ] || fail "CFBundleDisplayName"
    [ "$(/usr/libexec/PlistBuddy -c 'Print :UIFileSharingEnabled' "$plist")" = true ] || fail "UIFileSharingEnabled"
    [ "$(/usr/libexec/PlistBuddy -c 'Print :MinimumOSVersion' "$plist")" = 16.0 ] || fail "MinimumOSVersion"
    /usr/libexec/PlistBuddy -c 'Print :CFBundleIcons' "$plist" >/dev/null 2>&1 || fail "no icon in the app"
    [ -f "$app/Assets.car" ] || fail "no Assets.car (the icon)"
    otool -L "$app/$app_exe"
    # MoltenVK and SDL are inside: no library of theirs is loaded at run time.
    if otool -L "$app/$app_exe" | grep -qi 'moltenvk\|libvulkan\|libSDL'; then fail "the app loads MoltenVK, Vulkan or SDL from outside"; fi
    echo "check-ios-kit: built $app ($(du -sh "$app" | cut -f1))"
}
for key in $game_keys; do
    build_app "$kit" iphoneos "generic/platform=iOS" device "$key"
done

[ -n "$sim" ] || { echo "check-ios-kit: $kit is good (no Simulator kit given)"; exit 0; }
layout "$sim"
grep -qx 'sdk = iphonesimulator' "$sim/build-flags.txt" || fail "the Simulator kit's sdk isn't iphonesimulator"

# An iPad Simulator: the newest iOS runtime's first available iPad.
udid=$(xcrun simctl list devices available -j | python3 -c '
import json, re, sys
devices = json.load(sys.stdin)["devices"]
def version(runtime):
    m = re.search(r"iOS-(\d+)-(\d+)(?:-(\d+))?$", runtime)
    return tuple(int(part or 0) for part in m.groups()) if m else (0, 0, 0)
for runtime in sorted((r for r in devices if "iOS" in r), key=version, reverse=True):
    for d in devices[runtime]:
        if d["name"].startswith("iPad"):
            print(d["udid"])
            sys.exit(0)
')
[ -n "$udid" ] || fail "no iPad Simulator here"
xcrun simctl list devices | grep "$udid"
if xcrun simctl boot "$udid" 2>/dev/null; then booted_here=true; fi
xcrun simctl bootstatus "$udid" -b
self_test() {
build_app "$sim" iphonesimulator "generic/platform=iOS Simulator" simulator "$1"
bundle="io.github.qilin1066.$game-check"
xcrun simctl install "$udid" "$app"
# The self test: started with no game data in its Documents. It logs to its data
# folder's log.txt (Documents/qilin/<game>), read here from the app's
# container (a console attached by simctl was found to end before the app);
# it ends by itself, or the check stops it after 3 minutes.
container=$(xcrun simctl get_app_container "$udid" "$bundle" data)
[ -n "$container" ] && [ -d "$container" ] || fail "could not find the self-test data container"
data=$game
# (The two releases of Hit & Run keep their saves together, in the PAL one's
# folder: runner_data_folder, run.cpp.)
[ "$game" != hit-and-run-usa ] || data=hit-and-run
log="$container/Documents/qilin/$data/log.txt"
rm -f "$log"
SIMCTL_CHILD_QILIN_IOS_SELFTEST=1 xcrun simctl launch --terminate-running-process "$udid" "$bundle"
echo "check-ios-kit: the self test's log is $log"
waited=0
until [ -f "$log" ] && grep -qE '^QILIN_IOS_SELFTEST: (passed|ended by)' "$log"; do
    [ "$waited" -ge 180 ] && break
    sleep 2
    waited=$((waited + 2))
done
sleep 2
xcrun simctl terminate "$udid" "$bundle" 2>/dev/null || true
if ! [ -f "$log" ]; then
    find "$container/Documents" -maxdepth 4 2>/dev/null | sed 's/^/check-ios-kit: there is /'
    fail "the self test wrote no log"
fi
cp "$log" "$scratch/run.txt"
cat "$scratch/run.txt"
if ! grep -q '^QILIN_IOS_SELFTEST: passed' "$scratch/run.txt"; then
    # A crash: the Simulator's report is the Mac's (DiagnosticReports).
    sleep 5
    f=$(python3 - "$HOME/Library/Logs/DiagnosticReports" "$app_exe" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])
latest = None
for path in (*root.glob("*.ips"), *root.glob("*/*.ips")):
    if path.name.startswith(sys.argv[2]):
        try:
            rank = (path.stat().st_mtime_ns, str(path))
        except OSError:
            continue
        if latest is None or rank > latest:
            latest = rank
print(latest[1] if latest else "")
PY
)
    if [ -n "$f" ]; then
        echo "check-ios-kit: crash report $f"
        python3 - "$f" <<'PY' || head -c 20000 "$f"
import json, sys
text = open(sys.argv[1]).read()
body = json.loads(text[text.index("\n") + 1:])
print("exception:", json.dumps(body.get("exception")), "termination:", json.dumps(body.get("termination")))
images = body.get("usedImages", [])
thread = body["threads"][body.get("faultingThread", 0)]
for frame in thread["frames"][:40]:
    image = images[frame["imageIndex"]].get("name", "?") if frame.get("imageIndex", -1) < len(images) else "?"
    print(f'  {image}: {frame.get("symbol", "?")} +{frame.get("symbolLocation", frame.get("imageOffset"))}')
PY
    fi
    xcrun simctl spawn "$udid" log show --last 5m --style compact --predicate "process == \"$app_exe\"" 2>/dev/null | tail -60 || true
fi
grep -q '^QILIN_IOS_SELFTEST: no game data: No game data here yet' "$scratch/run.txt" || fail "the self test didn't reach the no-game-data message"
grep -q '^QILIN_IOS_SELFTEST: guest memory: 4 GB reserved' "$scratch/run.txt" || fail "the self test didn't map the guest's memory"
grep -q '^QILIN_IOS_SELFTEST: drawing with ' "$scratch/run.txt" || fail "the self test didn't make a Vulkan device (MoltenVK)"
grep -q '^QILIN_IOS_SELFTEST: passed' "$scratch/run.txt" || fail "the self test didn't finish"
echo "check-ios-kit: $game passed its Simulator self test"
}
for key in $game_keys; do
    self_test "$key"
done
