# The iOS kit's CMake side (iPadOS and iOS; tools/player-kit/package-ios-kit.sh
# lays the kit out), as Toy Commander's (ToyCommander--QilinRecomp, the
# launcher's master copy) has it: included from CMakeLists.txt when
# CMAKE_SYSTEM_NAME is iOS, for a device (CMAKE_OSX_SYSROOT=iphoneos) or the
# Simulator (iphonesimulator), arm64 only.

# MoltenVK's static library for the SDK being built for, from its release
# (MoltenVK.xcframework's ios-arm64 or ios-arm64_x86_64-simulator folder):
# merged into the kit's archive, so the app needs no framework of its own.
set(QILIN_MOLTENVK_STATIC "" CACHE FILEPATH "MoltenVK's libMoltenVK.a for this SDK (its release's static MoltenVK.xcframework)")

# The iOS kit (called from CMakeLists.txt's player kit, with kit_libraries
# set there): a shared static archive, libroadrage_ios_kit.a (dispatch, the host layer, the
# renderer, audio, platform layer, settings menu, XBE loader, SDL3, volk and
# MoltenVK), a separate start-up archive per game, and build-flags.txt, which the Mac launcher compiles the
# player's lifted code with (xcrun --sdk iphoneos clang++). The app around
# them is the kit's Xcode project (tools/player-kit/ios).
function(qilin_player_kit_ios)
    if(NOT TARGET SDL3-static)
        message(FATAL_ERROR "the iOS kit needs SDL3 built statically (-DQILIN_SYSTEM_SDL=OFF)")
    endif()
    if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
        message(FATAL_ERROR "the iOS kit is arm64 only: configure it with -DCMAKE_OSX_ARCHITECTURES=arm64")
    endif()
    if(NOT QILIN_MOLTENVK_STATIC OR NOT EXISTS "${QILIN_MOLTENVK_STATIC}")
        message(FATAL_ERROR "the iOS kit needs MoltenVK's static library: -DQILIN_MOLTENVK_STATIC=<MoltenVK.xcframework/.../libMoltenVK.a>")
    endif()
    # The device's SDK or the Simulator's: the lifted code's target.
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        set(target "arm64-apple-ios${CMAKE_OSX_DEPLOYMENT_TARGET}-simulator")
        set(sdk iphonesimulator)
    else()
        set(target "arm64-apple-ios${CMAKE_OSX_DEPLOYMENT_TARGET}")
        set(sdk iphoneos)
    endif()
    # Apple's libtool merges archives (Apple's ar has no MRI scripts), as for macOS.
    find_program(QILIN_APPLE_LIBTOOL NAMES libtool PATHS /usr/bin NO_DEFAULT_PATH REQUIRED)
    set(ios_kit_dir "${CMAKE_BINARY_DIR}/ios-kit")
    set(ios_kit_archive "${ios_kit_dir}/lib/libroadrage_ios_kit.a")
    set(inputs)
    foreach(library IN LISTS kit_libraries)
        list(APPEND inputs "$<TARGET_FILE:${library}>")
    endforeach()
    add_custom_command(OUTPUT "${ios_kit_archive}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${ios_kit_dir}/lib"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${ios_kit_archive}"
        COMMAND "${QILIN_APPLE_LIBTOOL}" -static -no_warning_for_no_symbols -o "${ios_kit_archive}" ${inputs} "${QILIN_MOLTENVK_STATIC}"
        DEPENDS ${kit_libraries} "${QILIN_MOLTENVK_STATIC}"
        COMMENT "Merging the iOS kit (${sdk})" VERBATIM)
    set(runners)
    foreach(game IN LISTS ios_games)
        string(REPLACE "_" "-" game_key "${game}")
        set(runner_archive "${ios_kit_dir}/lib/lib${game_key}_ios.a")
        add_custom_command(OUTPUT "${runner_archive}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${ios_kit_dir}/lib"
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${game}_runner>" "${runner_archive}"
            DEPENDS ${game}_runner VERBATIM)
        list(APPEND runners "${runner_archive}")
    endforeach()
    add_custom_target(roadrage_ios_kit ALL DEPENDS "${ios_kit_archive}" ${runners})
    # Read by the Mac launcher: `name = value` lines, $kit the ios-kit folder.
    # The player's lifted code is compiled with these (xcrun --sdk <sdk>
    # clang++), the same flags as the desktop kits' but for the target, and
    # archived into one static library, which the Xcode project links with
    # the kit's (QILIN_LIFTED_LIB, QILIN_KIT_LIB). No native line: the code is
    # built for every arm64 iPad and iPhone the iOS version runs on.
    file(WRITE "${ios_kit_dir}/build-flags.txt"
        "# Written by CMake for the iOS kit (QILIN_PLAYER_KIT, CMAKE_SYSTEM_NAME=iOS): ${sdk}, arm64.\n"
        "sdk = ${sdk}\n"
        "cxxflags = -target ${target} ${QILIN_KIT_CXXFLAGS} -I$kit/include\n"
        "kit_lib = lib/libroadrage_ios_kit.a\n"
        "game_lib = lib/lib$game_ios.a\n")
endfunction()
