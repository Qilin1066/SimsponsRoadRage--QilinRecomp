#!/bin/bash
# Builds the Android APK that recompiles the player's own discs on the phone,
# one APK for every game the project builds: the games' runtime and the recompiler cross-built for Android (ARM64), zig's
# compiler for ARM64 Linux to compile the generated code there, and the app
# (tools/player-kit/android) that runs them (DeviceBuild.java).
#
#   build-android-apk.sh <version> <output folder>
#
# Writes <PACKAGE>-<version>-android.apk (ARM64, release, signed when
# QILIN_KEYSTORE is set) and <PACKAGE>-<version>-android-selftest.apk (x86_64,
# debug: CI's emulator check, LauncherActivity's qilin.selftest extra, which
# runs without ARM translation; under it zig's static compiler doesn't start)
# to the output folder.
#
# Environment:
#   ANDROID_HOME   the Android SDK, with build-tools 35.0.0 and platform 35
#   ANDROID_NDK    NDK r29 (29.0.14206865), the one the runtime is built with
#   DEVICE_ZIG     zig 0.17.1's executable for aarch64 Linux (checked by package-android.py)
#   DEVICE_ZIG_X86_64  the same for x86_64 Linux, for the self-test APK
#   QILIN_KEYSTORE, QILIN_KEYSTORE_PASSWORD, QILIN_KEY_ALIAS, QILIN_KEY_PASSWORD
#                  the release key (app/build.gradle); unset, the release APK is unsigned
set -euo pipefail
[ $# = 2 ] || { echo "usage: $0 <version> <output folder>" >&2; exit 2; }
version=$1; out=$(mkdir -p "$2" && cd "$2" && pwd)
root=$(CDPATH= cd "$(dirname "$0")/../.." && pwd)
here=$root/tools/player-kit
builds=${QILIN_ANDROID_BUILD:-$root/build-android}

. "$here/games.sh"
# This project's part: the archives of the runtime and of each game's start-up,
# those linked with a stand-in for the game's code, and the program the APK carries.
kit_targets="roadrage_kit roadrage_kit_link_check qilin"
case $version in
    *[!0-9.]*|"") code=2 ;;  # a development build (the previews were 2)
    *) IFS=. read -r major minor patch <<< "$version"
       code=$(( major * 1000000 + minor * 1000 + ${patch:-0} )) ;;
esac

stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

# Gradle in $project, twice more a minute apart where what it fetches was refused:
# Maven Central answers 429 when many share an address. An error of its own ends it at once.
run_gradle() {
    local try
    for try in 1 2 3; do
        (cd "$project" && ./gradlew --no-daemon --max-workers 2 -PqilinVersion="$version" -PqilinVersionCode="$code" \
            -PqilinNdk="$ANDROID_NDK" -PqilinAbi="$abi" "$@") 2>&1 | tee "$stage/gradle.log" && return
        [ "$try" != 3 ] && grep -qE 'Could not (GET|HEAD|resolve)|status code (429|5[0-9][0-9])|[Tt]imed out|Connection (reset|refused)|UnknownHostException' "$stage/gradle.log" || return 1
        echo "Gradle couldn't fetch what it needs: again in a minute" >&2
        sleep 60
    done
}

# The Android project for one ABI, built with gradle's tasks: build_apk <abi> <zig> <tasks...>
build_apk() {
    abi=$1; zig=$2; shift 2
    build=$builds/$abi
    configure -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-33 -DANDROID_STL=c++_static \
        -DQILIN_PLAYER_KIT=ON -DQILIN_WERROR=ON
    # shellcheck disable=SC2086
    cmake --build "$build" --target $kit_targets --parallel "$(nproc)"
    rm -rf "$stage/licences-$abi"
    common_licenses "$stage/licences-$abi" "$build" "$root"
    project=$stage/project-$abi
    # SDL's source as CMake has it: a local checkout (FETCHCONTENT_SOURCE_DIR_SDL3,
    # for an offline build) or the fetched one, as common_licenses reads it.
    sdl=$(sed -n 's/^FETCHCONTENT_SOURCE_DIR_SDL3:PATH=//p' "$build/CMakeCache.txt")
    [ -n "$sdl" ] || sdl="$build/_deps/sdl3-src"
    python3 "$here/package-android.py" "$build" --sdl "$sdl" --licenses "$stage/licences-$abi" \
        --ndk "$ANDROID_NDK" --device-zig "$zig" --abi "$abi" --output "$project"
    if [ "$abi" = x86_64 ]; then  # the self-test APK: its tracer, for a program the system call filter stops
        "$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android33-clang" -O2 -Wall -Werror \
            "$here/android/selftest-trace.c" -o "$(find "$project" -type d -path "*jniLibs/x86_64")/libqilin_trace.so"
    fi
    # Each game's stand-in, linked by CMake: a library the app can load.
    python3 "$here/check-android-libs.py" --ndk "$ANDROID_NDK" --abi "$abi" "$build"/lib*_runner_link_check.so
    # The same with the app's own commands and the kit it carries, for the phones' processor.
    if [ "$abi" = arm64-v8a ] && [ -n "${DEVICE_ZIG_X86_64:-}" ]; then
        "$root/tools/tests/android/run.sh" "$sdl" "$ANDROID_HOME/platforms/android-35/android.jar" "$stage/tests" \
            "$project/device-builder/assets/device-kit.zip" "$DEVICE_ZIG_X86_64"
        python3 "$here/check-android-libs.py" --ndk "$ANDROID_NDK" --abi "$abi" --soname "$stage/tests/kit/libs"/*.so
    fi
    cp "$sdl/android-project/gradlew" "$project/"
    chmod +x "$project/gradlew"
    run_gradle "$@"
}

build_apk arm64-v8a "$DEVICE_ZIG" assembleRelease
apks=$stage/project-arm64-v8a/app/build/outputs/apk
release=$apks/release/app-release.apk
[ -f "$release" ] || release=$apks/release/app-release-unsigned.apk
cp "$release" "$out/$PACKAGE-$version-android.apk"
build_apk x86_64 "$DEVICE_ZIG_X86_64" assembleDebug
cp "$stage/project-x86_64/app/build/outputs/apk/debug/app-debug.apk" "$out/$PACKAGE-$version-android-selftest.apk"
"$ANDROID_HOME/build-tools/35.0.0/zipalign" -c -P 16 4 "$out/$PACKAGE-$version-android.apk"
if [ -n "${QILIN_KEYSTORE:-}" ]; then
    "$ANDROID_HOME/build-tools/35.0.0/apksigner" verify --print-certs "$out/$PACKAGE-$version-android.apk"
fi
ls -l "$out"
