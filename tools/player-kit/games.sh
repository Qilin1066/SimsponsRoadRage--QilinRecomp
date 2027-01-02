# The game's details for the packaging scripts (sourced), as Toy Commander's
# games.sh (ToyCommander--QilinRecomp, the launcher's master copy) has them.
# Everything game-specific in a download comes from here: the README
# templates' @NAME@ places (fill) and kit/game.txt (write_game_txt), which
# is all the launcher knows about the game (tools/player-kit/launcher/ADOPTING.md).
game=roadrage   # the data folder (qilin/roadrage, the runtime's own)
extra_games="roadrage-e3 crash-tag-team-racing dark-summit hit-and-run hit-and-run-usa scarface"
REPO="Qilin1066/SimsponsRoadRage--QilinRecomp"
# TITLE names files (Play <TITLE>.exe, <TITLE>.app), so it has no colon;
# FULL_TITLE is the game's whole name, for the READMEs' prose.
TITLE="Road Rage"; FULL_TITLE="The Simpsons: Road Rage"
PACKAGE="SimsponsRoadRage--QilinRecomp"; EXE="RoadRage.exe"; BOOT="default.xbe"
BUILD_TITLE="The Simpsons: Road Rage (USA)"; RELEASE="the USA release, EA-019"; PRODUCT="EA-019"
STUDIO="Radical Entertainment / Electronic Arts / Fox Interactive, Xbox, 2001"
# Fills a template's @NAME@ places with the game's details.
fill() {
    sed -e "s|@GAME@|$game|g" -e "s|@FULL_TITLE@|$FULL_TITLE|g" -e "s|@TITLE@|$TITLE|g" -e "s|@PACKAGE@|$PACKAGE|g" \
        -e "s|@EXE@|$EXE|g" -e "s|@BOOT@|$BOOT|g" -e "s|@BUILD_TITLE@|$BUILD_TITLE|g" -e "s|@RELEASE@|$RELEASE|g" \
        -e "s|@STUDIO@|$STUDIO|g" -e "s|@REPO@|$REPO|g" "$1"
}
# Writes kit/game.txt, one name=value a line:
#   write_game_txt <file> <exe> <compiler> [<compiler_args>]
# with Windows line ends where GAME_TXT_CRLF=1. Every key is written, the
# launcher's defaults too, so the file says the whole story: the game's
# names; the data it builds from (an extracted disc, a folder: the runtime
# reads the disc's files from it while the game runs; `build` is
# recomp/src/identify.hpp's supported build, which `qilin identify --build`
# checks); how it is recompiled (one step: qilin lift of the folder, which
# finds its default.xbe whatever its case); what one compile needs at its
# peak (500 MB: the largest lifted file, lifted_060.cpp, took 316 MB with
# zig 0.17.1's Clang at the kit's flags for ARM64 and 81 MB with
# LLVM-MinGW's; the launcher compiles as many files at once as fit, so a
# figure too high keeps a Raspberry Pi's cores idle); how the game
# starts (the disc's folder, as qilin_run takes it); and where releases are
# published (tags vX.Y.Z). This project had no downloads before the
# launcher, so there is no old_files or old_input_file.
write_game_txt() {
    {
        printf 'game=%s\ntitle=%s\nexe=%s\nboot=%s\n' "$game" "$TITLE" "$2" "$BOOT"
        printf 'build=%s\nproduct=%s\nrelease=%s\n' "$BUILD_TITLE" "$PRODUCT" "$RELEASE"
        printf 'package=%s\nrepo=%s\nrelease_tag_prefix=v\nrelease_asset_prefix=%s-\n' "$PACKAGE" "$REPO" "$PACKAGE"
        write_xbox_disc_input
        printf 'step.1={qilin} lift {input} --out {gen}\n'
        printf 'compile_memory_mb=500\nbuild_space_mb=2048\ncache_mb=2048\n'
        printf 'run_args={input}\n'
        # Launcher 16's optional features, which Road Rage's own launcher had:
        # a shader warm-up after a build, the crash report (with the newest F9
        # capture from the game's data folder) and the disc library scan.
        printf 'prepare_shaders=1\ncrash_report=1\ncrash_captures=captures\nlibrary_scan=1\n'
        printf 'compiler=%s\n' "$3"
        if [ -n "${4:-}" ]; then printf 'compiler_args=%s\n' "$4"; fi
    } | if [ "${GAME_TXT_CRLF:-0}" = 1 ]; then sed 's/$/\r/'; else cat; fi > "$1"
}

# (simpsons.xbe: the E3 2001 demo's program. Every game takes both names, as a
# disc dropped on the window is looked at before it is known whose it is.)
write_xbox_disc_input() {
    printf 'input=either\ninput_extensions=iso,xiso,001\ninput_inside=default.xbe;simpsons.xbe\ninput_noun=disc\nextract_disc_images=1\n'
    printf 'input_hint=Choose your Xbox ISO or XISO, the extracted default.xbe, or the folder containing default.xbe and the disc files. Disc images are extracted locally on first use.\n'
    printf 'identify={qilin} identify {input} --json --build {game:build} --allow-disc-image\n'
    # (--list-saves and its like, save_box.hpp: the launcher's More page takes the saves out and in.)
    printf 'saves_commands=1\n'
}

# The download's games (launcher 16's "several games in one download",
# tools/player-kit/launcher/ADOPTING.md): game.txt's `games` lists them, and
# each kit/games/<key>.txt goes over game.txt's keys. Road Rage's own file
# only names it (title); the others say what differs.
write_windows_game_profile() (
    profile_dir=$1 key=$2 title=$3 build=$4 product=$5 exe=$6 archive=$7
    {
        printf 'game=%s\ntitle=%s\nbuild=%s\nproduct=%s\nexe=%s\nrunner_lib=lib/%s\n' \
               "$key" "$title" "$build" "$product" "$exe" "$archive"
        printf 'release=%s, %s\n' "$build" "$product"
        write_xbox_disc_input
        printf 'step.1={qilin} lift {input} --any-build --out {gen}\n'
        # Hit & Run's largest took 258 MB as above. The others are divided the
        # same way, a file for each 16 KB of code, but not measured with zig.
        printf 'compile_memory_mb=500\n'
        printf 'ios=%s\n' "${GAME_TXT_IOS:-0}"
        if [ "${GAME_TXT_IOS:-0}" = 1 ]; then
            printf 'ios_settings=QILIN_GAME=%s "QILIN_DISPLAY_NAME=%s" PRODUCT_NAME=%s\n' "$key" "$title" "${exe%.exe}"
        fi
    } | if [ "${GAME_TXT_CRLF:-0}" = 1 ]; then sed 's/$/\r/'; else cat; fi > "$profile_dir/$key.txt"
)

write_windows_game_profiles() (
    profiles_dir=$1/games
    mkdir -p "$profiles_dir"
    printf 'games=%s\n' "$game; $(printf '%s' "$extra_games" | sed 's/ /; /g')" \
        | if [ "${GAME_TXT_CRLF:-0}" = 1 ]; then sed 's/$/\r/'; else cat; fi >> "$1/game.txt"
    printf 'title=%s\n' "$TITLE" | if [ "${GAME_TXT_CRLF:-0}" = 1 ]; then sed 's/$/\r/'; else cat; fi > "$profiles_dir/$game.txt"
    write_windows_game_profile "$profiles_dir" roadrage-e3 'Road Rage (E3 2001 demo)' \
        'The Simpsons: Road Rage (E3 2001 demo)' 'E3 2001' RoadRageE3.exe libroadrage_e3_runner.a
    write_windows_game_profile "$profiles_dir" crash-tag-team-racing 'Crash Tag Team Racing' \
        'Crash Tag Team Racing (USA)' VU-065 CrashTagTeamRacing.exe libcrash_tag_team_racing_runner.a
    write_windows_game_profile "$profiles_dir" dark-summit 'Dark Summit' \
        'Dark Summit (USA)' TQ-004 DarkSummit.exe libdark_summit_runner.a
    write_windows_game_profile "$profiles_dir" hit-and-run 'The Simpsons: Hit & Run' \
        'The Simpsons: Hit & Run (PAL)' VU-021 SimpsonsHitAndRun.exe libhit_and_run_runner.a
    write_windows_game_profile "$profiles_dir" hit-and-run-usa 'The Simpsons: Hit & Run (USA, Japan)' \
        'The Simpsons: Hit & Run (USA, Japan)' VU-021 SimpsonsHitAndRunUSA.exe libhit_and_run_usa_runner.a
    write_windows_game_profile "$profiles_dir" scarface 'Scarface: The World Is Yours' \
        'Scarface: The World Is Yours (USA, Europe)' VU-063 Scarface.exe libscarface_runner.a
)

# Desktop packaging uses the same profile keys and runner libraries. Keep the
# Windows functions for existing packaging callers and use native executable names.
write_desktop_game_profiles() (
    write_windows_game_profiles "$1"
    for profile in "$1"/games/*.txt; do
        sed 's/\.exe$//' "$profile" > "$profile.tmp"
        mv "$profile.tmp" "$profile"
    done
)
# CMake's configure step, which fetches SDL: twice more where the download, not
# the project, was at fault.
#   configure <cmake's arguments>   ($stage: a folder of this run's own)
configure() {
    for try in 1 2 3; do
        if cmake "$@" > "$stage/configure.log" 2>&1; then cat "$stage/configure.log"; return 0; fi
        cat "$stage/configure.log" >&2
        [ "$try" != 3 ] && grep -qiE 'download.*failed|status_code|timed? ?out|could not resolve' "$stage/configure.log" || return 1
        sleep 30
    done
}

# What the launcher and the player's compiler will look for: fail here, not on
# a player's computer.
#   check_kit <the download's folder> <.exe or nothing>
check_kit() {
    for f in "kit/qilin$2" kit/build-flags.txt kit/lib/libroadrage_kit.a kit/include/guest.hpp kit/include/x87_math.hpp \
             $(for g in $extra_games; do echo "kit/lib/lib$(printf '%s' "$g" | tr - _)_runner.a"; done); do
        [ -f "$1/$f" ] || { echo "$f is missing from the kit" >&2; exit 1; }
    done
    if [ "$2" = .exe ] && [ ! -f "$1/kit/lib/icon.o" ]; then echo "kit/lib/icon.o is missing from the kit" >&2; exit 1; fi
    python3 "$here/check-kit-includes.py" "$1/kit/include"
}

# Copies the licences every download shares into <LICENSES folder>, by
# component: this project's own (LICENSE); SDL3 (fetched by CMake into <build>);
# and the vendored third_party/ code the kit's library and the launcher are
# built from (third_party/README.md): Dear ImGui, Vulkan-Headers, volk,
# Zydis with Zycore (qilin), FidelityFX FSR 1, FidelityFX FSR 3 and SMAA
# (the renderer's passes), nxdk's kernel export list (CC0-1.0) and XbSymbolDatabase
# (compiled into qilin: its library MIT, its signature database ODbL-1.0).
#   common_licenses <LICENSES folder> <build folder> <repository root>
common_licenses() {
    lic=$1 build=$2 root=$3
    mkdir -p "$lic/$PACKAGE" "$lic/SDL3" "$lic/Dear ImGui" "$lic/Vulkan-Headers" "$lic/volk" "$lic/Zydis" \
             "$lic/FidelityFX FSR" "$lic/FidelityFX FSR 3" "$lic/SMAA" "$lic/nxdk" "$lic/XbSymbolDatabase"
    cp "$root/LICENSE" "$lic/$PACKAGE/LICENSE.txt"
    sdl=$(sed -n 's/^FETCHCONTENT_SOURCE_DIR_SDL3:PATH=//p' "$build/CMakeCache.txt")
    [ -n "$sdl" ] || sdl="$build/_deps/sdl3-src"
    cp "$sdl/LICENSE.txt" "$lic/SDL3/"
    cp "$root/third_party/imgui/LICENSE.txt" "$lic/Dear ImGui/"
    cp -R "$root/third_party/vulkan-headers/LICENSE.md" "$root/third_party/vulkan-headers/LICENSES" "$lic/Vulkan-Headers/"
    cp "$root/third_party/volk/LICENSE.md" "$lic/volk/"
    cp "$root/third_party/zydis/LICENSE" "$lic/Zydis/LICENSE.txt"
    cp "$root/third_party/zydis/dependencies/zycore/LICENSE" "$lic/Zydis/Zycore-LICENSE.txt"
    cp "$root/third_party/fsr1/LICENSE.txt" "$lic/FidelityFX FSR/"
    cp "$root/third_party/fsr3/LICENSE.txt" "$lic/FidelityFX FSR 3/"
    cp "$root/third_party/smaa/LICENSE.txt" "$lic/SMAA/"
    cp "$root/third_party/xbsymboldatabase/LICENSE" "$lic/XbSymbolDatabase/LICENSE.txt"
    cp "$root/third_party/xbsymboldatabase/ODbL-1.0.txt" "$lic/XbSymbolDatabase/ODbL-1.0.txt"
    cat > "$lic/nxdk/README.txt" <<'NXDK'
The runtime's Xbox kernel export list (names, ordinals and argument sizes)
was made from nxdk's lib/xboxkrnl/xboxkrnl.exe.def
(https://github.com/XboxDev/nxdk, commit
fafbe41b48fa00a31b79dd49ad1f86a30adcdd9e), whose header says:

    SPDX-License-Identifier: CC0-1.0
    SPDX-FileCopyrightText: 2017 Stefan Schmidt

CC0 1.0 Universal: https://creativecommons.org/publicdomain/zero/1.0/
NXDK
    cat > "$lic/XbSymbolDatabase/README.txt" <<XBSDB
qilin, the recompiler in this download, includes XbSymbolDatabase
(https://github.com/Cxbx-Reloaded/XbSymbolDatabase, commit
20eced544726f5558c5a408458f38a086cc4e543), compiled in. When the game is
built, it names the XDK library functions in your copy's default.xbe.

Its library code is under the MIT licence: LICENSE.txt.

Contains information from XbSymbolDatabase's signature database (its
src/OOVPADatabase and include/xref files), which is made available here
under the Open Database License (ODbL) 1.0: ODbL-1.0.txt. The database is
included unchanged, compiled into qilin; in its original form it is at the
address above, and in this project's source as third_party/xbsymboldatabase
(https://github.com/$REPO).
XBSDB
}
