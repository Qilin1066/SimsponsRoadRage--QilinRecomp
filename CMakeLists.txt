cmake_minimum_required(VERSION 3.25)
# iPadOS and iOS (-DCMAKE_SYSTEM_NAME=iOS, tools/player-kit/ios.cmake): iOS
# 16, the oldest the iOS kit is built for (docs/platforms.md, the iPad).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 16.0 CACHE STRING "oldest iOS the runtime runs on")
endif()
# macOS: what players run (the runtime, qilin_run) is built for macOS 10.15,
# the oldest macOS a Vulkan 1.3 MoltenVK runs on; so it avoids std::format,
# which Apple's libc++ only has from 13.3 (recomp/runtime/strf.hpp). The
# developer tools (qilin, the tests) need 13.3 and are built for it.
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 10.15 CACHE STRING "oldest macOS the runtime runs on")
endif()
# The single source of the version number (see CHANGELOG.md for the scheme).
project(SimsponsRoadRage--QilinRecomp VERSION 0.9.0 LANGUAGES C CXX)

# ---- Language: C++23 everywhere (recompiler, runtime, generated code) ----
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++ modules anywhere: without this, Ninja builds scan every C++ source
# for them with clang-scan-deps, which zig's Clang (the Linux download's
# compiler, and a Windows PC's without LLVM) doesn't have, and the build
# stops at the first one.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Minimum compilers for the C++23 language and library features we use:
# GCC 14, Clang 19, Xcode 16 (AppleClang 16), Visual Studio 2022 17.10
# (std::expected, std::print, std::ranges::to, std::string::contains).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "GCC ${CMAKE_CXX_COMPILER_VERSION} is too old: C++23 <print> needs GCC 14 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    # Clang 18 lacks the C++20 concepts level libstdc++ requires for std::expected.
    message(FATAL_ERROR "Clang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Clang 19 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
    message(FATAL_ERROR "AppleClang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Xcode 16 or newer")
elseif(MSVC AND MSVC_VERSION LESS 1940)
    message(FATAL_ERROR "MSVC ${MSVC_VERSION} is too old: needs Visual Studio 2022 17.10 or newer")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "64-bit hosts only (see docs/roadmap-and-design-targets.md)")
endif()

# ---- Clang on x86-64: LLVM's X86FixupBWInsts pass off ----
# The pass turns a byte load that fills a register's low byte into movzx of
# the whole register when that register is also the address, losing its
# upper bits (docs/recompiler-core.md, round 10: `mov al, [eax+0x18]`).
# guest.hpp's set_lo8/set_lo16 already keep it from that pattern; this is
# the second line of defence, for every file Clang compiles for x86-64
# here (QILIN_CLANG_X86_64_FLAGS) and on the player's computer (the kits'
# build-flags.txt). AArch64, GCC and MSVC have no such pass. A universal
# macOS build here (arm64 and x86_64 in one compile) can't give it to one
# architecture only, so goes without; the macOS kit gives it to an Intel
# Mac's compile (cxxflags.x86_64, tools/player-kit/macos.cmake).
set(QILIN_CLANG_X86_64_FLAGS "")
if(CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
    if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID)  # clang-cl: the target, by MSVC's name
        set(qilin_target_processor "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
    elseif(APPLE AND CMAKE_OSX_ARCHITECTURES)
        set(qilin_target_processor "${CMAKE_OSX_ARCHITECTURES}")  # a list when universal: no match below
    else()
        set(qilin_target_processor "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(qilin_target_processor MATCHES "^(x86_64|AMD64|amd64|x64)$")
        set(QILIN_CLANG_X86_64_FLAGS "-mllvm -fixup-byte-word-insts=false")
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:${QILIN_CLANG_X86_64_FLAGS}>")
    endif()
endif()

option(QILIN_WERROR "Treat warnings in our own code as errors" OFF)
# iPadOS and iOS: the game's runtime only (the iOS kit), for a device or the
# Simulator, as Toy Commander's (ToyCommander--QilinRecomp) is. QILIN_IOS is
# defined for every compile: the platform layer's iOS side
# (recomp/runtime/platform/ios.cpp), the game from the app's Documents
# (recomp/runtime/host/run.cpp).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(QILIN_IOS ON)
    add_compile_definitions(QILIN_IOS=1)
else()
    set(QILIN_IOS OFF)
endif()
option(QILIN_REQUIRE_LAUNCHER_TESTS "Require the launcher's build test (CI): a native build, not a cross-compile" OFF)

# ---- Zydis (vendored, MIT) ----
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_MAN OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_ENCODER OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_AVX512 OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_KNC OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/zydis EXCLUDE_FROM_ALL)

# ---- Warnings for our own targets ----
add_library(qilin_warnings INTERFACE)
if(MSVC)
    target_compile_options(qilin_warnings INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor)
    # fopen/strerror etc. are standard C++; MSVC's "use the _s variants" advice is not.
    target_compile_definitions(qilin_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(qilin_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE -Werror)
    endif()
endif()

# ---- Sanitizers for the hand-written runtime (developer option) ----
# -DQILIN_SANITIZE=address,undefined (or thread) builds the runtime's own
# libraries and tests with those sanitizers and links every program with
# them. The generated code in qilin_run is left as it is: it's far too
# large to instrument, and its memory is the guest's, which it checks itself.
set(QILIN_SANITIZE "" CACHE STRING "Sanitizers for the runtime's own code (GCC/Clang), e.g. address,undefined")
add_library(qilin_sanitize INTERFACE)
if(QILIN_SANITIZE AND NOT MSVC)
    # (GCC's instrumented builds raise false array-bounds and overflow warnings.)
    target_compile_options(qilin_sanitize INTERFACE -fsanitize=${QILIN_SANITIZE} -fno-omit-frame-pointer -g -Wno-error)
    add_link_options(-fsanitize=${QILIN_SANITIZE})
endif()
target_link_libraries(qilin_warnings INTERFACE qilin_sanitize)

# ---- Guest runtime (header-only) and the floating-point rules lifted code needs ----
# Lifted SSE code must be bit-exact IEEE single precision: no multiply-add
# contraction and no fast-math. guest.hpp also sets the pragmas Clang and MSVC
# honour; GCC only has the command-line switch, so link anything that compiles
# lifted code against this target.
add_library(qilin_runtime INTERFACE)
target_include_directories(qilin_runtime INTERFACE recomp/runtime)
if(MSVC)
    target_compile_options(qilin_runtime INTERFACE /fp:precise)
else()
    target_compile_options(qilin_runtime INTERFACE -ffp-contract=off -fno-fast-math)
endif()

# Developer tools on macOS: macOS 13.3 or later (std::format).
function(qilin_tool target)
    if(APPLE)
        target_compile_options(${target} PRIVATE -mmacosx-version-min=13.3)
        target_link_options(${target} PRIVATE -mmacosx-version-min=13.3)
    endif()
endfunction()

# ---- The XBE loader, the disc image reader and SHA-256: runtime code too (no std::format) ----
add_library(qilin_xbe STATIC recomp/src/xbe.cpp recomp/src/xiso.cpp recomp/src/sha256.cpp recomp/src/game_file.cpp)
target_include_directories(qilin_xbe PUBLIC recomp/src recomp/runtime)
target_link_libraries(qilin_xbe PRIVATE qilin_warnings)

# ---- XbSymbolDatabase (vendored; library MIT, signature database ODbL-1.0): the XDK symbol scan `qilin lift` runs ----
# Its library and signature database only (third_party/xbsymboldatabase), C11.
set(QILIN_XBSDB third_party/xbsymboldatabase)
add_library(qilin_xbsdb STATIC
    ${QILIN_XBSDB}/src/lib/libXbSymbolDatabase.c
    ${QILIN_XBSDB}/src/OOVPADatabase/D3D8_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/D3D8LTCG_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/DSound_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/JVS_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/XActEng_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/XGraphic_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/XNet_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/XOnline_OOVPA.c
    ${QILIN_XBSDB}/src/OOVPADatabase/Xapi_OOVPA.c)
target_include_directories(qilin_xbsdb PUBLIC ${QILIN_XBSDB}/include PRIVATE ${QILIN_XBSDB}/src/OOVPADatabase)
target_compile_definitions(qilin_xbsdb PRIVATE _CRT_SECURE_NO_WARNINGS)
set_target_properties(qilin_xbsdb PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
if(MSVC)
    target_compile_options(qilin_xbsdb PRIVATE /W0)
else()
    target_compile_options(qilin_xbsdb PRIVATE -w)
endif()
qilin_tool(qilin_xbsdb)

# ---- Recompiler core ----
add_library(qilin_core STATIC
    recomp/src/xbe_json.cpp
    recomp/src/decoder.cpp
    recomp/src/cfg.cpp
    recomp/src/vrange.cpp
    recomp/src/lifter.cpp
    recomp/src/identify.cpp
    recomp/src/xdk_scan.cpp
    recomp/src/shape.cpp
    recomp/src/build_facts.cpp
)
target_include_directories(qilin_core PUBLIC recomp/src)
target_link_libraries(qilin_core PUBLIC qilin_xbe Zydis qilin_runtime PRIVATE qilin_xbsdb qilin_warnings)
qilin_tool(qilin_core)

add_executable(qilin recomp/src/main.cpp)
target_link_libraries(qilin PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin)
target_compile_definitions(qilin PRIVATE QILIN_VERSION="${PROJECT_VERSION}")

# ---- Tests (no game files needed) ----
enable_testing()
add_executable(qilin_file_io_tests recomp/runtime/host/file_io_tests.cpp)
target_link_libraries(qilin_file_io_tests PRIVATE qilin_warnings)
add_test(NAME qilin_file_io_tests COMMAND qilin_file_io_tests)
add_executable(qilin_precise_wait_test recomp/runtime/host/precise_wait_test.cpp
               recomp/runtime/host/precise_wait.cpp recomp/runtime/host/clock.cpp)
target_include_directories(qilin_precise_wait_test PRIVATE recomp/runtime)
target_link_libraries(qilin_precise_wait_test PRIVATE qilin_file_store qilin_warnings)
add_test(NAME qilin_precise_wait_test COMMAND qilin_precise_wait_test)
set_tests_properties(qilin_precise_wait_test PROPERTIES TIMEOUT 60)
# The threads a picture waits for, ahead of the rest (host/include/qilin/host/thread_priority.hpp).
add_executable(qilin_thread_priority_test host/tests/thread_priority_test.cpp host/src/thread_priority.cpp)
target_include_directories(qilin_thread_priority_test PRIVATE host/include)
target_link_libraries(qilin_thread_priority_test PRIVATE qilin_warnings Threads::Threads ${CMAKE_DL_LIBS})
add_test(NAME qilin_thread_priority_test COMMAND qilin_thread_priority_test)
add_test(NAME qilin_thread_priority_off_test COMMAND qilin_thread_priority_test off)
set_tests_properties(qilin_thread_priority_off_test PROPERTIES ENVIRONMENT "QILIN_PRIORITY=normal")
add_executable(qilin_fine_condition_test recomp/runtime/host/fine_condition_test.cpp recomp/runtime/host/fine_condition.cpp)
target_link_libraries(qilin_fine_condition_test PRIVATE qilin_warnings)
add_test(NAME qilin_fine_condition_test COMMAND qilin_fine_condition_test)
set_tests_properties(qilin_fine_condition_test PROPERTIES TIMEOUT 60)
add_executable(qilin_tsc_test recomp/runtime/host/tsc_test.cpp
               recomp/runtime/host/tsc.cpp recomp/runtime/host/clock.cpp)
target_include_directories(qilin_tsc_test PRIVATE recomp/runtime)
target_link_libraries(qilin_tsc_test PRIVATE qilin_warnings)
add_test(NAME qilin_tsc_test COMMAND qilin_tsc_test)
add_executable(qilin_capture_archive_test recomp/runtime/gfx/capture_archive_test.cpp)
target_include_directories(qilin_capture_archive_test PRIVATE recomp/runtime)
target_link_libraries(qilin_capture_archive_test PRIVATE qilin_file_store qilin_warnings)
add_test(NAME qilin_capture_archive_test COMMAND qilin_capture_archive_test)
set_tests_properties(qilin_capture_archive_test PROPERTIES TIMEOUT 60)
add_executable(qilin_tests recomp/tests/tests.cpp)
target_link_libraries(qilin_tests PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin_tests)
# The real qilin too (its identify on a Unicode folder name, through the command line).
target_compile_definitions(qilin_tests PRIVATE QILIN_EXE="$<TARGET_FILE:qilin>")
add_dependencies(qilin_tests qilin)
add_test(NAME qilin_tests COMMAND qilin_tests)

# The downloads' launcher, `Play Road Rage` (tools/player-kit/launcher:
# the same files in every Qilin project, copied from Toy Commander's, which
# is the master; ADOPTING.md there says what a project provides): its core
# and tests here, its program further down (qilin_launcher_program, where
# SDL3 and Dear ImGui are known). Its build test runs the real build with
# stand-in children, and qilin's identify.
if(QILIN_REQUIRE_LAUNCHER_TESTS AND CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "the launcher's build test needs a native build")
endif()
set(QILIN_LAUNCHER_QILIN qilin)
include(tools/player-kit/launcher/launcher.cmake)

# The qilin tool itself, on the tests' synthetic XBE written out as a file.
set(QILIN_TEST_XBE ${CMAKE_BINARY_DIR}/synthetic.xbe)
add_test(NAME qilin_tool_write_xbe COMMAND qilin_tests --write-xbe ${QILIN_TEST_XBE})
set_tests_properties(qilin_tool_write_xbe PROPERTIES FIXTURES_SETUP qilin_xbe_file)
function(qilin_tool_test name expect)
    add_test(NAME qilin_tool_${name} COMMAND qilin ${ARGN})
    set_tests_properties(qilin_tool_${name} PROPERTIES FIXTURES_REQUIRED qilin_xbe_file PASS_REGULAR_EXPRESSION "${expect}")
endfunction()
qilin_tool_test(info "sha256: [0-9a-f]+" info ${QILIN_TEST_XBE} --any-build)
qilin_tool_test(imports "AvGetSavedDataAddress" imports ${QILIN_TEST_XBE} --any-build)
qilin_tool_test(cfg "functions" cfg ${QILIN_TEST_XBE} --any-build)
qilin_tool_test(align "\\.text" align ${QILIN_TEST_XBE} --any-build)
qilin_tool_test(lift "lifted [0-9]+ of [0-9]+ functions" lift ${QILIN_TEST_XBE} --out ${CMAKE_BINARY_DIR}/synthetic-gen --any-build)
# Unknown bytes in a lifted region are an error: the synthetic XBE has seven.
qilin_tool_test(coverage "unknown bytes in lifted regions: [1-9]" coverage ${QILIN_TEST_XBE} --list --any-build)
# An executable that is not the supported build is refused unless --any-build is given.
qilin_tool_test(other_build "this is not the supported build" info ${QILIN_TEST_XBE})
# Not an XBE and not a disc image: refused, with the reason.
qilin_tool_test(not_a_game "not an Xbox disc image" info ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE)
# Command lines that are wrong say how: no game, the game after an option,
# an --out that is a file, an --only where no function starts, identify's
# --build without its title.
qilin_tool_test(no_game "info needs the game" info)
qilin_tool_test(unknown_command "unknown command: infoo" infoo)
qilin_tool_test(game_first "the game comes right after the command" info --any-build ${QILIN_TEST_XBE})
qilin_tool_test(lift_out_file "is a file, not a folder" lift ${QILIN_TEST_XBE} --out ${QILIN_TEST_XBE} --any-build)
qilin_tool_test(lift_only_nowhere "no function starts there" lift ${QILIN_TEST_XBE} --out ${CMAKE_BINARY_DIR}/synthetic-only --only 11001 --any-build)
qilin_tool_test(identify_build_value "--build needs a build's title" identify ${QILIN_TEST_XBE} --json --build)
# An output path naming the game's own file is refused, not written over
# (a copy of its own, so a failure can't spoil the other tests' file).
set(QILIN_TEST_VICTIM ${CMAKE_BINARY_DIR}/synthetic-own.xbe)
add_test(NAME qilin_tool_write_own_xbe COMMAND qilin_tests --write-xbe ${QILIN_TEST_VICTIM})
set_tests_properties(qilin_tool_write_own_xbe PROPERTIES FIXTURES_SETUP qilin_own_xbe_file)
qilin_tool_test(no_overwrite "refusing to write over the game's own file" info ${QILIN_TEST_VICTIM} --any-build --json ${QILIN_TEST_VICTIM})
set_property(TEST qilin_tool_no_overwrite APPEND PROPERTY FIXTURES_REQUIRED qilin_own_xbe_file)
# A disc image of it: listed, extracted (--only from the root, as listed),
# and read as the game by any command.
set(QILIN_TEST_DISC ${CMAKE_BINARY_DIR}/synthetic.iso)
add_test(NAME qilin_tool_write_disc COMMAND qilin_tests --write-disc ${QILIN_TEST_DISC})
set_tests_properties(qilin_tool_write_disc PROPERTIES FIXTURES_SETUP qilin_disc_file)
qilin_tool_test(disc "4 files, [0-9]+ bytes; the game partition starts at 0x0" disc ${QILIN_TEST_DISC})
qilin_tool_test(extract "extracted 1 files" extract ${QILIN_TEST_DISC} --out ${CMAKE_BINARY_DIR}/synthetic-extract --only /default.xbe)
qilin_tool_test(info_disc "sha256: [0-9a-f]+" info ${QILIN_TEST_DISC} --any-build)
foreach(name disc extract info_disc)
    set_property(TEST qilin_tool_${name} APPEND PROPERTY FIXTURES_REQUIRED qilin_disc_file)
endforeach()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME qilin_command_validation COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/command_validation_test.py tool $<TARGET_FILE:qilin> ${QILIN_TEST_XBE})
    set_tests_properties(qilin_command_validation PROPERTIES FIXTURES_REQUIRED qilin_xbe_file)
endif()

# x87 transcendentals: fast paths against slow paths on each CI platform's compiler and CPU.
add_executable(qilin_x87_consistency tools/check/x87/consistency.cpp)
target_link_libraries(qilin_x87_consistency PRIVATE qilin_runtime qilin_warnings)
add_test(NAME qilin_x87_consistency COMMAND qilin_x87_consistency 200000)

# ---- Renderer: Vulkan 1.3, loaded at run time through volk (no SDK or link-time Vulkan needed) ----
if(NOT QILIN_IOS)
    add_library(qilin_volk STATIC third_party/volk/volk.c)
    target_include_directories(qilin_volk PUBLIC third_party/volk third_party/vulkan-headers/include)
else()
    # iPadOS and iOS: MoltenVK is linked in statically (an app can't load a
    # library of its own), and its library defines every Vulkan function
    # under its own name, which volk's pointers share. So volk is compiled as
    # C++ with its pointers in namespace volk (VOLK_NAMESPACE, which the
    # vendored volk predates: the release Toy Commander's iOS kit uses is
    # fetched, with the Vulkan headers of the same release), and given
    # MoltenVK's vkGetInstanceProcAddr (platform/window.cpp).
    include(FetchContent)
    include(cmake/fetch_file.cmake)
    qilin_declare_archive(qilin_ios_volk https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz
        1547d8d74395d4048fb3f4a6313da56db626e89b55db238d0d7e8944c8a645f3
        DOWNLOAD_EXTRACT_TIMESTAMP ON SOURCE_SUBDIR no-cmake)
    qilin_declare_archive(qilin_ios_vulkan_headers https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz
        4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e
        DOWNLOAD_EXTRACT_TIMESTAMP ON SOURCE_SUBDIR no-cmake)
    FetchContent_MakeAvailable(qilin_ios_volk qilin_ios_vulkan_headers)
    add_library(qilin_volk STATIC ${qilin_ios_volk_SOURCE_DIR}/volk.c)
    set_source_files_properties(${qilin_ios_volk_SOURCE_DIR}/volk.c PROPERTIES LANGUAGE CXX)
    target_include_directories(qilin_volk PUBLIC ${qilin_ios_volk_SOURCE_DIR} ${qilin_ios_vulkan_headers_SOURCE_DIR}/include)
    target_compile_definitions(qilin_volk PUBLIC VOLK_NAMESPACE VK_NO_PROTOTYPES)
endif()
target_link_libraries(qilin_volk PUBLIC ${CMAKE_DL_LIBS})
# The player's files (settings, pipeline cache, save history), replaced whole
# through a checked, synced temporary (recomp/runtime/platform/file_store.hpp).
add_library(qilin_file_store STATIC host/src/thread_priority.cpp recomp/runtime/platform/file_store.cpp)
target_include_directories(qilin_file_store PUBLIC host/include recomp/runtime/platform)
target_link_libraries(qilin_file_store PRIVATE qilin_warnings ${CMAKE_DL_LIBS})
add_library(qilin_gfx STATIC recomp/runtime/gfx/renderer.cpp recomp/runtime/gfx/threaded_renderer.cpp recomp/runtime/sent_messages.cpp recomp/runtime/gfx/fsr/fsr_constants.cpp recomp/runtime/gfx/fsr3/fsr3_inputs.cpp recomp/runtime/gfx/fsr3/fsr3_upscale.cpp recomp/runtime/gfx/fsr3/fsr3_fg.cpp recomp/runtime/gfx/png.cpp recomp/runtime/gfx/capture.cpp recomp/runtime/gfx/vsh.cpp
    recomp/runtime/gfx/spirv.cpp recomp/runtime/gfx/nv2a_vs.cpp recomp/runtime/gfx/nv2a_ps.cpp recomp/runtime/gfx/shader_cache.cpp recomp/runtime/gfx/texture.cpp)
target_include_directories(qilin_gfx PUBLIC recomp/runtime/gfx PRIVATE recomp/runtime tools/player-kit/launcher)
target_link_libraries(qilin_gfx PUBLIC qilin_volk qilin_file_store PRIVATE qilin_warnings)
# An update to the translation inputs or SPIR-V builder invalidates only the
# translated sidecar. The original pipeline library still has the instructions.
set(qilin_shader_translator_sources nv2a_vs.cpp nv2a_ps.cpp nv2a_shaders.hpp spirv.cpp spirv.hpp vsh.hpp)
set(qilin_shader_translator_hashes "")
foreach(source IN LISTS qilin_shader_translator_sources)
    set(path "${CMAKE_CURRENT_SOURCE_DIR}/recomp/runtime/gfx/${source}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SHA256 "${path}" hash)
    string(APPEND qilin_shader_translator_hashes "${hash}")
endforeach()
string(SHA256 qilin_shader_translator_id "${qilin_shader_translator_hashes}")
target_compile_definitions(qilin_gfx PRIVATE QILIN_SHADER_TRANSLATOR_ID="${qilin_shader_translator_id}")
# Developer tool for regenerating the checked-in fixed runtime shaders.
add_executable(qilin_generate_runtime_spirv EXCLUDE_FROM_ALL
    tools/gen/runtime_spirv.cpp recomp/runtime/gfx/spirv.cpp)
target_include_directories(qilin_generate_runtime_spirv PRIVATE recomp/runtime/gfx)
target_link_libraries(qilin_generate_runtime_spirv PRIVATE qilin_warnings)
add_executable(qilin_gfx_tests recomp/runtime/gfx/gfx_tests.cpp)
target_link_libraries(qilin_gfx_tests PRIVATE qilin_gfx qilin_warnings)
add_test(NAME qilin_gfx_tests COMMAND qilin_gfx_tests)
set_tests_properties(qilin_gfx_tests PROPERTIES SKIP_RETURN_CODE 77)
# As on a graphics chip whose occlusion queries only say whether anything was seen.
add_test(NAME qilin_gfx_tests_unprecise COMMAND qilin_gfx_tests)
set_tests_properties(qilin_gfx_tests_unprecise PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT QILIN_NO_PRECISE_QUERIES=1)
# As on AMD's cards and Apple's, which have the 32-bit float depth buffer alone.
add_test(NAME qilin_gfx_tests_float_depth COMMAND qilin_gfx_tests)
set_tests_properties(qilin_gfx_tests_float_depth PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT QILIN_NO_D24=1 FAIL_REGULAR_EXPRESSION "the depth buffer is 24 bits")
add_test(NAME qilin_gfx_tests_threaded COMMAND qilin_gfx_tests)
set_tests_properties(qilin_gfx_tests_threaded PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT QILIN_TEST_THREADED=1)
add_executable(qilin_shader_cache_tests recomp/runtime/gfx/shader_cache_tests.cpp)
target_link_libraries(qilin_shader_cache_tests PRIVATE qilin_gfx qilin_warnings)
add_test(NAME qilin_shader_cache_tests COMMAND qilin_shader_cache_tests)

# ---- Audio engine: voices and the software mixer ----
add_library(qilin_audio STATIC recomp/runtime/audio/voice.cpp recomp/runtime/audio/reverb.cpp recomp/runtime/audio/audio_math.cpp)
target_include_directories(qilin_audio PUBLIC recomp/runtime/audio PRIVATE recomp/runtime)
target_link_libraries(qilin_audio PRIVATE qilin_warnings)
# The mix is exact on every processor only without fused multiply-adds (GCC
# fuses by default in GNU mode; Clang is also held by voice.cpp's pragma)
# and without the C library's maths (audio_math.cpp has the engine's own).
if(MSVC)
    target_compile_options(qilin_audio PRIVATE /fp:precise)
else()
    target_compile_options(qilin_audio PRIVATE -ffp-contract=off -fno-fast-math)
endif()
add_executable(qilin_audio_tests recomp/runtime/audio/audio_tests.cpp)
target_link_libraries(qilin_audio_tests PRIVATE qilin_audio qilin_warnings)
add_test(NAME qilin_audio_tests COMMAND qilin_audio_tests)

# ---- Platform: the window, input and audio output, through SDL3 ----
# A system SDL3 (3.4 or later) is used if CMake finds one; otherwise a pinned
# release is fetched and built static, with only what the runtime uses.
# 3.4, not 3.2: the texture packs read and write PNG files with SDL's own
# coder (SDL_LoadPNG_IO, SDL_SavePNG_IO: host/texture_packs.cpp), new in
# 3.4.0, so an older system SDL (Debian 13's 3.2) failed the build there;
# now it is passed over for the pinned release.
option(QILIN_SYSTEM_SDL "Use an installed SDL3 if there is one" ON)
if(QILIN_SYSTEM_SDL)
    find_package(SDL3 3.4 CONFIG QUIET COMPONENTS SDL3)
endif()
if(NOT TARGET SDL3::SDL3)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    # The runtime draws with its own Vulkan renderer; SDL's renderer (its
    # Vulkan, Direct3D, Metal or software driver) and file dialogs are the
    # downloads' launcher's.
    set(SDL_GPU OFF CACHE BOOL "" FORCE)
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)  # synthetic input: not needed
    if(QILIN_IOS)
        # Not used on iPadOS: OpenGL ES (no OpenGL anywhere), and HIDAPI,
        # whose Bluetooth controllers would need a Bluetooth permission;
        # controllers come through Apple's GameController.
        set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
        set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    elseif(ANDROID)
        # The game draws with Vulkan. SDL's OpenGL ES renderer would need
        # libGLESv2 and libEGL in the link the phone makes of the game
        # (DeviceBuild.java), which the APK's kit doesn't carry.
        set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
    endif()
    FetchContent_Declare(SDL3
        URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz
        URL_HASH SHA256=f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f
        DOWNLOAD_EXTRACT_TIMESTAMP ON
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(SDL3)
    # SDL's Wayland protocol headers, made from its own XML, before the
    # system's: SDL adds them as a system folder, and zig's compiler (the
    # Linux download's) searches the system's /usr/include first, whose
    # older wayland-client-protocol.h lacks what SDL uses
    # (WL_KEYBOARD_KEY_STATE_REPEATED). SDL includes them in quotes, and
    # -iquote folders come before every -I and -isystem one (as Toy
    # Commander's CMakeLists.txt does).
    if(TARGET SDL3-static AND EXISTS "${sdl3_BINARY_DIR}/wayland-generated-protocols" AND NOT MSVC)
        target_compile_options(SDL3-static BEFORE PRIVATE "-iquote${sdl3_BINARY_DIR}/wayland-generated-protocols")
    endif()
endif()
find_package(Threads REQUIRED)
add_library(qilin_platform STATIC host/src/thread_priority_desktop.cpp recomp/runtime/platform/window.cpp recomp/runtime/platform/input.cpp recomp/runtime/platform/settings.cpp
    recomp/runtime/platform/audio_out.cpp recomp/runtime/platform/earlier_saves.cpp
    recomp/runtime/platform/moved_saves.cpp)
target_include_directories(qilin_platform PUBLIC recomp/runtime/platform PRIVATE recomp/runtime)
if (APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")  # window.cpp makes its Vulkan surface itself there
    target_include_directories(qilin_platform PRIVATE third_party/vulkan-headers/include)
endif()
target_link_libraries(qilin_platform PUBLIC SDL3::SDL3 qilin_file_store PRIVATE qilin_warnings)
if(ANDROID)
    target_link_libraries(qilin_platform PRIVATE android)  # power_saving.hpp's word on the heat
endif()
if(QILIN_IOS)
    # The iPad's side (ios.hpp): the data folder in Documents, the log, the
    # messages, the game's stack; the window's surface needs Vulkan's types.
    target_sources(qilin_platform PRIVATE recomp/runtime/platform/ios.cpp)
    target_include_directories(qilin_platform PRIVATE recomp/src)  # game_file.hpp: the names of a disc's program
    target_link_libraries(qilin_platform PRIVATE qilin_volk)
endif()

# ---- The settings menu: Dear ImGui (MIT, vendored as ApbArcade--QilinRecomp has it) over the window ----
add_library(qilin_imgui STATIC
    third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_sdl3.cpp
    third_party/imgui/backends/imgui_impl_vulkan.cpp)
target_include_directories(qilin_imgui PUBLIC third_party/imgui third_party/imgui/backends)
target_compile_definitions(qilin_imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_link_libraries(qilin_imgui PUBLIC qilin_volk SDL3::SDL3)
if(MSVC)
    target_compile_options(qilin_imgui PRIVATE /W0)
else()
    target_compile_options(qilin_imgui PRIVATE -w)
endif()
add_library(qilin_ui STATIC recomp/runtime/ui/menu.cpp)
target_include_directories(qilin_ui PUBLIC recomp/runtime/ui PRIVATE recomp/runtime)
target_link_libraries(qilin_ui PUBLIC qilin_gfx qilin_platform qilin_imgui PRIVATE qilin_warnings)
target_compile_definitions(qilin_ui PRIVATE QILIN_VERSION="${PROJECT_VERSION}")
# The menu on a test card, without the game: for trying the menu and the picture settings.
add_executable(qilin_menu_preview recomp/runtime/ui/menu_preview.cpp)
target_include_directories(qilin_menu_preview PRIVATE recomp/runtime)
target_link_libraries(qilin_menu_preview PRIVATE qilin_ui qilin_warnings)
# Run for a few frames with the menu open, where there is a display and Vulkan (else skipped):
# in a hidden window, drawn and presented as a shown one, so a test run never
# puts a window on the desktop or takes the focus.
add_test(NAME qilin_menu_preview COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-data --frames 30 --open-menu --hidden)
# The window's surface replaced, and the new one lost again at once, twice: the next is asked for, and the run goes on.
add_test(NAME qilin_menu_preview_surfaces COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-surfaces --frames 30 --open-menu --hidden)
set_tests_properties(qilin_menu_preview_surfaces PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT QILIN_LOSE_SURFACES=2)
# The surface lost before a graphics card was chosen: made again. (It ended the start.)
add_test(NAME qilin_menu_preview_first_surfaces COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-first-surfaces --frames 30 --open-menu --hidden)
set_tests_properties(qilin_menu_preview_first_surfaces PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60 ENVIRONMENT QILIN_LOSE_FIRST_SURFACES=3)
# Full screen there and back at every third frame, with the menu open and shut, on a thread of its own as in the game;
# the validation layer listens where it is installed.
add_test(NAME qilin_menu_preview_switch COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-switch --frames 240 --open-menu --hidden --threaded
         --press Escape,F1,Escape,F1)
set_tests_properties(qilin_menu_preview_switch PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "QILIN_SWITCH_WINDOW=3;QILIN_VK_VALIDATION=1;VK_LAYER_VALIDATE_SYNC=1")
# The window gone to a screen another graphics card drives: all is made again, as after a lost device.
add_test(NAME qilin_menu_preview_elsewhere COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-elsewhere --frames 40 --open-menu --hidden --threaded)
set_tests_properties(qilin_menu_preview_elsewhere PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60 ENVIRONMENT QILIN_SURFACE_ELSEWHERE=1)
# A list opened with the keyboard: the menu's drawing grows while frames are on
# their way, which once lost the device.
add_test(NAME qilin_menu_preview_list COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-list --frames 60 --open-menu --hidden
         --size 800x600 --page 1 --press Down,Down,Down,Down,Return,Down,Down,Return)
# Fingers, as SDL's own events, on a phone's screen (2.625 pixels to a 160th of
# an inch): the first touch brings the controls up, then one steers and one
# holds A, a third the right trigger; the app left lets go of them all.
add_test(NAME qilin_touch_controls COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-touch --frames 40 --hidden --phone
         --size 2400x1080 --screen-scale 2.625
         --touch 5:1:0.5:0.5,8:1:up,10:1:0.12:0.75,12:1:0.2:0.75,14:2:0.89:0.905,16:3:0.94:0.45,24:0:leave)
set_tests_properties(qilin_touch_controls PROPERTIES PASS_REGULAR_EXPRESSION
                     "analog 255 0 0 0 0 0 0 255 sticks 32767 0 0 0.*pad at frame 25: connected 1 buttons 00 analog 0 0 0 0 0 0 0 0 sticks 0 0 0 0")
# The menu worked by one alone: opened by the cog, a list opened and an entry chosen, closed; and saved.
add_test(NAME qilin_touch_menu COMMAND qilin_menu_preview --data-dir ${CMAKE_BINARY_DIR}/preview-touch-menu --frames 90 --hidden --phone
         --size 2400x1080 --screen-scale 2.625
         --touch 5:1:0.5:0.5,8:1:up,12:1:0.408:0.058,14:1:up,24:1:0.225:0.394,26:1:up,40:1:0.05:0.57,42:1:up,60:1:0.8367:0.0593,62:1:up)
set_tests_properties(qilin_touch_menu PROPERTIES PASS_REGULAR_EXPRESSION "controls on the screen: always.*the menu is shut")
set_tests_properties(qilin_menu_preview qilin_menu_preview_list qilin_touch_controls qilin_touch_menu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
# The menu's logic without a window: the controller shortcut and the frame-time figures (header-only).
# The settings menu in its languages: every text has its phrase (menu_text.hpp), and every page fits a
# computer's window and, drawn as a phone or tablet has it, theirs. No window and no graphics card.
if(NOT QILIN_IOS AND NOT ANDROID)
    add_executable(qilin_menu_text_test recomp/runtime/ui/menu_text_test.cpp)
    target_include_directories(qilin_menu_text_test PRIVATE recomp/runtime/ui)
    target_link_libraries(qilin_menu_text_test PRIVATE qilin_imgui qilin_warnings)
    add_test(NAME qilin_menu_text_test COMMAND qilin_menu_text_test ${CMAKE_CURRENT_SOURCE_DIR}/recomp/runtime/ui ${CMAKE_CURRENT_SOURCE_DIR}/recomp/runtime)
    foreach(test qilin_menu_layout_test qilin_menu_layout_phone_test)
        add_executable(${test} recomp/runtime/ui/menu_layout_test.cpp)
        target_include_directories(${test} PRIVATE recomp/runtime)
        target_compile_definitions(${test} PRIVATE QILIN_VERSION="${PROJECT_VERSION}")
        target_link_libraries(${test} PRIVATE qilin_gfx qilin_platform qilin_imgui qilin_warnings)
        add_test(NAME ${test} COMMAND ${test})
    endforeach()
    target_compile_definitions(qilin_menu_layout_phone_test PRIVATE QILIN_MENU_HANDHELD=1)
    set_tests_properties(qilin_menu_text_test qilin_menu_layout_test qilin_menu_layout_phone_test PROPERTIES TIMEOUT 60)
endif()
add_executable(qilin_ui_logic_tests recomp/runtime/ui/ui_logic_tests.cpp)
target_include_directories(qilin_ui_logic_tests PRIVATE recomp/runtime/ui recomp/runtime/platform)
target_link_libraries(qilin_ui_logic_tests PRIVATE qilin_warnings)
add_test(NAME qilin_ui_logic_tests COMMAND qilin_ui_logic_tests)
add_executable(qilin_settings_tests recomp/runtime/platform/settings_tests.cpp)
target_include_directories(qilin_settings_tests PRIVATE recomp/runtime)
target_link_libraries(qilin_settings_tests PRIVATE qilin_platform qilin_warnings)
add_test(NAME qilin_settings_tests COMMAND qilin_settings_tests)
# The scripts a player double-clicks through the .bat files, parsed on every
# machine with PowerShell: a syntax error there is found here, not by a player.
find_program(QILIN_POWERSHELL NAMES pwsh powershell)
if(QILIN_POWERSHELL)
    add_test(NAME qilin_powershell_syntax_test COMMAND ${QILIN_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
             -File ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/powershell_syntax_test.ps1)
endif()
# The shell scripts (build-roadrage.sh, the packaging) parsed by sh and bash.
if(Python3_Interpreter_FOUND)
    # The Android app's texts: every one has a phrase in each language (tools/player-kit/android, Say.java).
    add_test(NAME qilin_android_text_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_text_test.py)
    add_test(NAME qilin_shell_syntax_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shell_syntax_test.py)
    set_tests_properties(qilin_shell_syntax_test PROPERTIES SKIP_RETURN_CODE 77)
    # The pinned files' downloads, against a server of the test's own: refused, wrong, gone.
    add_test(NAME qilin_fetch_file_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/fetch_file_test.py --cmake ${CMAKE_COMMAND})
    set_tests_properties(qilin_fetch_file_test PROPERTIES TIMEOUT 300)
    add_test(NAME qilin_shader_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shader_build_test.py)
    # What RecompLauncher reads: every game with its disc, its known dump and its saves.
    add_test(NAME qilin_recomplauncher_json_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/recomplauncher_json_test.py)
endif()
# The player's files replaced whole, rumble stopped, a fifth controller taking a
# freed port, the sound output through an outage (SDL's virtual controllers and
# dummy audio: no window, device or game files).
add_executable(qilin_platform_tests recomp/runtime/platform/platform_tests.cpp)
target_include_directories(qilin_platform_tests PRIVATE recomp/runtime)
target_link_libraries(qilin_platform_tests PRIVATE qilin_platform qilin_warnings)
add_test(NAME qilin_platform_tests COMMAND qilin_platform_tests)

# The downloads' launcher, `Play Road Rage` (Windows: .exe; macOS: the
# app's program): Dear ImGui over SDL_Renderer, with the vendored Dear ImGui's
# SDL_Renderer backend (tools/player-kit/launcher/launcher.cmake).
qilin_launcher_program(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui LIBRARIES qilin_imgui qilin_volk SDL3::SDL3 Threads::Threads)
if(WIN32)
    # The launcher's icon for the game too, which the player's PC links
    # (the player kit's icon.o; QILIN_WINDOWS_RESOURCES is launcher.cmake's).
    if(QILIN_WINDOWS_RESOURCES)
        add_library(qilin_game_icon OBJECT tools/player-kit/game_icon.rc)
    elseif(QILIN_PLAYER_KIT)
        message(FATAL_ERROR "the player kit needs QILIN_WINDOWS_RESOURCES=ON (the game's icon)")
    endif()
endif()

# ---- Runtime host side: the kernel, natively (roadmap step 3) ----
# The replacement registry, guest RAM, the scheduler, the kernel and its I/O
# manager: the console's, the same for every game. Direct3D, DirectSound, the
# controller library, the game's own replacements and qilin_run follow the
# analysis (they are registered at addresses in the game's XBE).
add_library(qilin_host STATIC recomp/runtime/host/host.cpp recomp/runtime/host/kernel.cpp recomp/runtime/host/kernel_crypto.cpp
                              recomp/runtime/host/sched.cpp recomp/runtime/host/kernel_io.cpp recomp/runtime/host/call_guest.cpp
                              recomp/runtime/host/guest_ram.cpp recomp/runtime/host/crash.cpp recomp/runtime/host/tsc.cpp recomp/runtime/host/clock.cpp recomp/runtime/host/game_native.cpp recomp/runtime/host/xinput.cpp recomp/runtime/host/input_script.cpp recomp/runtime/host/dsound.cpp
                              recomp/runtime/host/d3d.cpp recomp/runtime/host/aspect.cpp recomp/runtime/host/texture_packs.cpp recomp/runtime/host/png_read.cpp recomp/runtime/host/save_box.cpp
                              recomp/runtime/host/game_hooks.cpp recomp/runtime/host/crash_fibers.cpp
                              recomp/runtime/host/profiler.cpp recomp/runtime/host/precise_wait.cpp recomp/runtime/host/fine_condition.cpp
                              recomp/runtime/host/short_memory.cpp recomp/runtime/host/start_up.cpp)
target_include_directories(qilin_host PUBLIC recomp/runtime/host PRIVATE recomp/src)
target_compile_definitions(qilin_host PRIVATE QILIN_VERSION="${PROJECT_VERSION}")  # the build's line (host/crash.cpp)
target_link_libraries(qilin_host PUBLIC qilin_runtime qilin_gfx qilin_audio qilin_platform qilin_ui PRIVATE qilin_warnings)
if(WIN32)
    target_link_libraries(qilin_host PRIVATE dbghelp)  # QILIN_PROFILE's names (host/profiler.cpp)
endif()
# The fast PNG reader against SDL's.
add_executable(qilin_png_read_test recomp/runtime/host/png_read_test.cpp recomp/runtime/host/png_read.cpp)
target_link_libraries(qilin_png_read_test PRIVATE SDL3::SDL3 qilin_warnings)
add_test(NAME qilin_png_read_test COMMAND qilin_png_read_test)
add_executable(qilin_save_box_test recomp/runtime/host/save_box_test.cpp recomp/runtime/dispatch.cpp tools/player-kit/link_check.cpp)
target_link_libraries(qilin_save_box_test PRIVATE qilin_host qilin_warnings)
target_include_directories(qilin_save_box_test PRIVATE recomp/runtime recomp/runtime/platform recomp/src)
add_test(NAME qilin_save_box_test COMMAND qilin_save_box_test)
add_executable(qilin_host_tests recomp/runtime/host/host_tests.cpp recomp/runtime/dispatch.cpp tools/player-kit/link_check.cpp)
target_link_libraries(qilin_host_tests PRIVATE qilin_host qilin_warnings)
target_compile_definitions(qilin_host_tests PRIVATE QILIN_VERSION="${PROJECT_VERSION}")  # the build's line
if(MSVC)
    target_link_options(qilin_host_tests PRIVATE /DEBUG /OPT:REF /OPT:ICF)  # a fall's calls by name (host/test_crash.hpp); the code as without
endif()
add_test(NAME qilin_host_tests COMMAND qilin_host_tests)
add_test(NAME qilin_host_real_time_tests COMMAND qilin_host_tests --real-time)
set_tests_properties(qilin_host_real_time_tests PROPERTIES TIMEOUT 60)

add_executable(qilin_d3d_vertex_cache_tests recomp/runtime/host/d3d_vertex_cache_tests.cpp
    recomp/runtime/dispatch.cpp tools/player-kit/link_check.cpp)
target_compile_definitions(qilin_d3d_vertex_cache_tests PRIVATE QILIN_VERSION="${PROJECT_VERSION}")
target_include_directories(qilin_d3d_vertex_cache_tests PRIVATE recomp/src)  # d3d.cpp reads build.hpp
target_link_libraries(qilin_d3d_vertex_cache_tests PRIVATE qilin_host qilin_warnings)
add_test(NAME qilin_d3d_vertex_cache_tests COMMAND qilin_d3d_vertex_cache_tests)
set_tests_properties(qilin_d3d_vertex_cache_tests PROPERTIES SKIP_RETURN_CODE 77)

# qilin_run: the game, from `qilin lift` output (needs your own default.xbe):
#   qilin lift <game> --out gen && cmake -B build -DQILIN_GEN_DIR=$PWD/gen
# Bounds-check every guest memory access in lifted code (bring-up): off, an
# access outside guest memory faults instead, and guest_ram.cpp's fault
# handler stops the runtime naming the guest address, at no cost per access.
option(QILIN_CHECKED_MEMORY "Bounds-check every guest memory access in lifted code" OFF)
if(QILIN_CHECKED_MEMORY)
    # The kernel's suspicious-but-survivable calls (a free of something that
    # isn't an allocation's base) stop the runtime in a checked build; a
    # release build logs them once.
    target_compile_definitions(qilin_host PRIVATE QILIN_CHECKED_BUILD)
endif()
function(qilin_runner target)   # ARGN: the generated sources
    add_executable(${target} recomp/runtime/host/run.cpp recomp/runtime/dispatch.cpp ${ARGN})
    target_include_directories(${target} PRIVATE recomp/src)
    if(QILIN_CHECKED_MEMORY)
        target_compile_definitions(${target} PRIVATE QILIN_CHECKED_MEMORY)
    endif()
    target_link_libraries(${target} PRIVATE qilin_host qilin_platform qilin_audio qilin_xbe)
    if(MSVC)
        # The generated files are large: room for their sections (/bigobj),
        # the conformance switches the rest of the project builds with, and
        # under Visual Studio's own generator the files compiled in parallel.
        target_compile_options(${target} PRIVATE /bigobj /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        # QILIN_MSVC_MP caps the files compiled at once: each lifted file
        # takes about a gigabyte to compile, and an unbounded /MP on a
        # 16-thread machine ran a 32 GB one out of memory.
        set(QILIN_MSVC_MP 6 CACHE STRING "Lifted files MSVC compiles at once (/MP<n>)")
        if(CMAKE_GENERATOR MATCHES "Visual Studio")
            target_compile_options(${target} PRIVATE /MP${QILIN_MSVC_MP})
        endif()
    endif()
endfunction()
set(QILIN_GEN_DIR "" CACHE PATH "qilin lift output directory to build qilin_run from")
if(QILIN_GEN_DIR)
    if(EXISTS "${QILIN_GEN_DIR}/lift-game.txt")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${QILIN_GEN_DIR}/lift-game.txt")
        file(STRINGS "${QILIN_GEN_DIR}/lift-game.txt" QILIN_RUN_GAME LIMIT_COUNT 1)
        if(NOT QILIN_RUN_GAME STREQUAL "roadrage")
            message(FATAL_ERROR "QILIN_GEN_DIR is for Road Rage. Use the game-specific build option for ${QILIN_RUN_GAME}.")
        endif()
    endif()
    file(GLOB QILIN_GEN_SOURCES CONFIGURE_DEPENDS "${QILIN_GEN_DIR}/*.cpp")
    qilin_runner(qilin_run ${QILIN_GEN_SOURCES})
    target_include_directories(qilin_run PRIVATE "${QILIN_GEN_DIR}")
    if(Python3_Interpreter_FOUND)
        # The game's own runner refuses bad options before loading anything.
        add_test(NAME qilin_run_command_validation COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/command_validation_test.py runner $<TARGET_FILE:qilin_run>)
    endif()
endif()

function(qilin_bringup_runner target game_key title)
    string(TOUPPER "${target}" game_suffix)
    set(game_option "QILIN_${game_suffix}_GEN_DIR")
    set(${game_option} "" CACHE PATH "Complete ${title} lift for its runtime target")
    set(game_dir "${${game_option}}")
    if(NOT game_dir)
        return()
    endif()
    set(marker "${game_dir}/lift-game.txt")
    if(NOT EXISTS "${marker}")
        message(FATAL_ERROR "Lift the registered ${title} XBE before setting ${game_option}.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${marker}")
    file(STRINGS "${marker}" actual_game LIMIT_COUNT 1)
    if(NOT actual_game STREQUAL game_key)
        message(FATAL_ERROR "${game_option} must point to a complete ${title} lift.")
    endif()
    file(GLOB lifted_sources CONFIGURE_DEPENDS "${game_dir}/lifted_*.cpp")
    qilin_runner(${target} ${lifted_sources} "${game_dir}/table.cpp" "${game_dir}/stubs.cpp" "${game_dir}/build.cpp")
    target_include_directories(${target} PRIVATE "${game_dir}")
    target_compile_definitions(${target} PRIVATE QILIN_${game_suffix}_BRINGUP)
    set_property(TARGET ${target} PROPERTY QILIN_RUNNER_KEY "${game_key}")
endfunction()

qilin_bringup_runner(roadrage_e3 roadrage-e3 "The Simpsons: Road Rage (E3 2001 demo)")
qilin_bringup_runner(dark_summit dark-summit "Dark Summit")
qilin_bringup_runner(crash_tag_team_racing crash-tag-team-racing "Crash Tag Team Racing")
qilin_bringup_runner(hit_and_run hit-and-run "The Simpsons: Hit & Run")
qilin_bringup_runner(hit_and_run_usa hit-and-run-usa "The Simpsons: Hit & Run (USA, Japan)")
if(Python3_Interpreter_FOUND AND TARGET hit_and_run)
    add_test(NAME qilin_runner_command_validation COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/command_validation_test.py runner $<TARGET_FILE:hit_and_run>)
endif()
qilin_bringup_runner(scarface scarface "Scarface: The World Is Yours")

# The profile key affects only the runtime entry point. Keep it off lifted
# translation units so changing the entry point does not invalidate them.
set_property(SOURCE recomp/runtime/host/run.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "QILIN_RUNNER_KEY=\"$<IF:$<BOOL:$<TARGET_PROPERTY:QILIN_RUNNER_KEY>>,$<TARGET_PROPERTY:QILIN_RUNNER_KEY>,roadrage>\"")

# ---- The player kit: everything qilin_run needs but the code lifted from default.xbe ----
# For the downloads (tools/player-kit; the launcher builds the game from it,
# tools/player-kit/launcher), as GBTGhoulies--QilinRecomp's: the runtime's
# start-up and dispatch and every library they link (the host layer,
# renderer, audio, platform, settings menu, XBE loader, SDL3, volk), merged
# into one archive, libroadrage_kit.a, with the headers the lifted code
# includes, qilin, and build-flags.txt: how the player's computer compiles
# the code it lifts from its own default.xbe and links it with the rest.
# Windows: cross-compiled on Linux with llvm-mingw
# (tools/player-kit/package.sh). Linux: built with the zig the download
# bundles, so the archive's libc++ is the one the player's link uses
# (package-linux.sh). macOS: universal, merged by Apple's libtool
# (tools/player-kit/macos.cmake, package-macos.sh). SDL3 must be the fetched
# one, built statically (-DQILIN_SYSTEM_SDL=OFF).
option(QILIN_PLAYER_KIT "Build the player kit (tools/player-kit)" OFF)
# What the lifted code is compiled with, here and on the player's computer:
# the same floating-point rules as qilin_runtime (bit-exact SSE), and guest
# memory accessed as qilin_run accesses it (QILIN_CHECKED_MEMORY). -g0: zig
# writes debug information unless told not to, which nothing reads and which
# took a fifth to a third of the compile time; the other kits' compilers write
# none anyway.
set(QILIN_KIT_CXXFLAGS "-O2 -g0 -DNDEBUG -std=c++23 -ffp-contract=off -fno-fast-math -w")
if(QILIN_CHECKED_MEMORY)
    string(APPEND QILIN_KIT_CXXFLAGS " -DQILIN_CHECKED_MEMORY")
endif()
if(QILIN_IOS)
    include(tools/player-kit/ios.cmake)  # the Mac download's iOS kit, built for iOS
elseif(APPLE)
    include(tools/player-kit/macos.cmake)
endif()
function(qilin_add_game_runner game)
    set(runner "${game}_runner")
    string(REPLACE "_" "-" game_key "${game}")
    add_library(${runner} STATIC recomp/runtime/host/run.cpp)
    set_property(TARGET ${runner} PROPERTY QILIN_RUNNER_KEY "${game_key}")
    target_include_directories(${runner} PRIVATE recomp/src)
    if(NOT game STREQUAL "roadrage")
        string(TOUPPER "${game}" game_suffix)
        target_compile_definitions(${runner} PRIVATE QILIN_${game_suffix}_BRINGUP)
    endif()
    if(QILIN_CHECKED_MEMORY)
        target_compile_definitions(${runner} PRIVATE QILIN_CHECKED_MEMORY)
    endif()
    target_link_libraries(${runner} PRIVATE qilin_host qilin_xbe qilin_warnings)
endfunction()

if(QILIN_PLAYER_KIT)
    if(NOT TARGET SDL3-static)
        message(FATAL_ERROR "the player kit needs SDL3 built statically (-DQILIN_SYSTEM_SDL=OFF)")
    endif()
    # The start-up (run.cpp, with main) and the dispatch, as a library of
    # their own: the player's link takes them from the archive. On iOS and
    # Android the start-up is in each game's own archive, Road Rage's too:
    # their links take every object of the shared one, where a second game's
    # main would clash with Road Rage's.
    add_library(roadrage_kit_main STATIC recomp/runtime/dispatch.cpp)
    if(NOT QILIN_IOS AND NOT ANDROID)
        target_sources(roadrage_kit_main PRIVATE recomp/runtime/host/run.cpp)
    endif()
    target_include_directories(roadrage_kit_main PRIVATE recomp/src)
    if(QILIN_CHECKED_MEMORY)
        target_compile_definitions(roadrage_kit_main PRIVATE QILIN_CHECKED_MEMORY)
    endif()
    target_link_libraries(roadrage_kit_main PRIVATE qilin_host qilin_xbe qilin_warnings)
    set(kit_libraries roadrage_kit_main qilin_host qilin_ui qilin_imgui qilin_gfx qilin_audio qilin_platform qilin_file_store qilin_xbe qilin_volk SDL3-static)
    set(kit_dir "${CMAKE_BINARY_DIR}/kit")
    set(kit_archive "${kit_dir}/libroadrage_kit.a")
    set(extra_games roadrage_e3 dark_summit crash_tag_team_racing hit_and_run hit_and_run_usa scarface)
    if(QILIN_IOS)
        set(ios_games roadrage ${extra_games})
        foreach(game IN LISTS ios_games)
            qilin_add_game_runner("${game}")
        endforeach()
        qilin_player_kit_ios()  # tools/player-kit/ios.cmake
    elseif(APPLE)
        qilin_player_kit_macos()  # tools/player-kit/macos.cmake
    else()
        set(mri "CREATE ${kit_archive}\n")
        foreach(library IN LISTS kit_libraries)
            string(APPEND mri "ADDLIB $<TARGET_FILE:${library}>\n")
        endforeach()
        string(APPEND mri "SAVE\nEND\n")
        file(GENERATE OUTPUT "${kit_dir}/roadrage_kit.mri" CONTENT "${mri}")
        add_custom_command(OUTPUT "${kit_archive}"
            COMMAND "${CMAKE_COMMAND}" "-DAR=${CMAKE_AR}" "-DMRI=${kit_dir}/roadrage_kit.mri" "-DOUT=${kit_archive}"
                    -P "${CMAKE_SOURCE_DIR}/tools/player-kit/merge.cmake"
            DEPENDS ${kit_libraries} "${kit_dir}/roadrage_kit.mri"
            COMMENT "Merging the player kit's libraries" VERBATIM)
        add_custom_target(roadrage_kit ALL DEPENDS "${kit_archive}")
        set(kit_target "")
        if(WIN32)
            # The system libraries SDL3 and the runtime need (MinGW names).
            # Lifted calls nest as deeply as the guest's: a 16 MB main stack.
            set(kit_system_libraries -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32
                -lsetupapi -lshell32 -ldinput8 -lwinspool -lcomdlg32 -lbcrypt -ldbghelp)  # (dbghelp: QILIN_PROFILE's names)
            set(kit_ldflags "-static -O2 -Wl,--stack,16777216")
            set(kit_link_options -static -Wl,--stack,16777216)
            set(kit_icon " $kit/lib/icon.o")
            set(kit_native "")  # the launcher's default, -march=native
        elseif(ANDROID)
            set(kit_system_libraries android log OpenSLES dl m)
            set(kit_ldflags "")
            set(kit_link_options -Wl,--no-undefined -Wl,-z,max-page-size=16384)
            set(kit_icon "")
            set(kit_native "")
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # SDL3 loads X11, Wayland, the sound servers and Vulkan at run
            # time: the game links only glibc's own libraries (and zig's libc++).
            set(kit_system_libraries -lm -ldl -lpthread -lrt)
            set(kit_ldflags "-O2")
            set(kit_link_options)
            set(kit_icon "")
            # x86-64: for the player's processor. ARM64: for any.
            # Portable, as the packaged runtime is: -mcpu=native can turn on SVE on ARM cores (Snapdragon's) whose
            # firmware or kernel doesn't provide it. zig builds its C++ libraries at link time, so the link gets the
            # same target (MetropolisStreetRacer--QilinRecomp#4).
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
                set(kit_native "native = -mcpu=generic\n")
                string(APPEND kit_ldflags " -mcpu=generic")
            else()
                set(kit_native "native = -march=native\n")
            endif()
            # The system the game is compiled for, named: the C library this kit was built on, not the player's. Left
            # out, zig looks at the player's system (/usr/bin/env, its libc, /usr/include) at each call, and the game
            # asks for that C library's newest parts: it then stops starting where another one is in place (a Flatpak's
            # or Steam's container, Bazzite and Silverblue gone back to an earlier image).
            if(CMAKE_CXX_COMPILER MATCHES "zig")
                execute_process(COMMAND getconf GNU_LIBC_VERSION OUTPUT_VARIABLE kit_glibc ERROR_QUIET)
                if(NOT kit_glibc MATCHES "^glibc ([0-9]+\\.[0-9]+)")
                    message(FATAL_ERROR "getconf names no glibc version (${kit_glibc}): the player kit's compiler needs it")
                endif()
                string(REPLACE arm64 aarch64 kit_target "-target ${CMAKE_SYSTEM_PROCESSOR}-linux-gnu.${CMAKE_MATCH_1}")
                string(PREPEND kit_ldflags "${kit_target} ")
            endif()
        else()
            message(FATAL_ERROR "no player kit for ${CMAKE_SYSTEM_NAME}")
        endif()
        string(JOIN " " kit_system_text ${kit_system_libraries})
        # The player compiles with the kit's own compiler family (llvm-mingw
        # or zig's Clang for Windows, zig's for Linux): on x86-64, Clang's
        # byte-load pass off, as here (QILIN_CLANG_X86_64_FLAGS).
        set(kit_cxxflags "${QILIN_KIT_CXXFLAGS}")
        if(kit_target)  # (Linux: the system it is compiled for, above)
            string(PREPEND kit_cxxflags "${kit_target} ")
        endif()
        if(QILIN_CLANG_X86_64_FLAGS)
            string(APPEND kit_cxxflags " ${QILIN_CLANG_X86_64_FLAGS}")
        endif()
        # Read by the launcher (tools/player-kit/launcher/build.cpp): `name =
        # value` lines, $kit the kit's folder. The launcher adds -Igen and
        # the native line.
        file(WRITE "${kit_dir}/build-flags.txt"
            "# Written by CMake for the player kit (QILIN_PLAYER_KIT).\n"
            "cxxflags = ${kit_cxxflags} -I$kit/include\n"
            "${kit_native}"
            "ldflags = ${kit_ldflags}\n"
            "libs = $kit/lib/libroadrage_kit.a${kit_icon} ${kit_system_text}\n")
        # Linked with stand-ins for the lifted code: the kit is complete.
        if(ANDROID)
            # Each game's start-up beside the shared archive (package-android.py
            # puts them in the app's kit), linked as the app links it: a library
            # it can load, with every object of both archives.
            add_custom_target(roadrage_kit_link_check)
            foreach(game IN ITEMS roadrage ${extra_games})
                set(runner "${game}_runner")
                qilin_add_game_runner("${game}")
                set(check "${runner}_link_check")
                add_library(${check} SHARED tools/player-kit/link_check.cpp)
                target_include_directories(${check} PRIVATE recomp/runtime)
                target_link_libraries(${check} PRIVATE "-Wl,--whole-archive" "$<TARGET_FILE:${runner}>" "${kit_archive}"
                                      "-Wl,--no-whole-archive" ${kit_system_libraries})
                target_link_options(${check} PRIVATE ${kit_link_options})
                add_dependencies(${check} roadrage_kit ${runner})
                add_dependencies(roadrage_kit_link_check ${check})
            endforeach()
        else()
            add_executable(roadrage_kit_link_check tools/player-kit/link_check.cpp)
            target_link_libraries(roadrage_kit_link_check PRIVATE "${kit_archive}" ${kit_system_libraries})
            target_include_directories(roadrage_kit_link_check PRIVATE recomp/runtime)
            target_link_options(roadrage_kit_link_check PRIVATE ${kit_link_options})
        endif()
        add_dependencies(roadrage_kit_link_check roadrage_kit)
        if(WIN32)
            # The game's icon (the launcher's), linked into it on the player's PC.
            add_dependencies(roadrage_kit qilin_game_icon)
            install(FILES $<TARGET_OBJECTS:qilin_game_icon> DESTINATION kit/lib RENAME icon.o COMPONENT player)
        endif()
    endif()
    if(NOT QILIN_IOS AND NOT ANDROID)
        get_target_property(runner_shared_libraries roadrage_kit_link_check LINK_LIBRARIES)
        get_target_property(runner_link_options roadrage_kit_link_check LINK_OPTIONS)
        # Each optional profile links its own entry point ahead of the
        # shared kit. The selected entry point replaces Road Rage's main
        # while dispatch and the runtime still come from the shared kit.
        foreach(game IN LISTS extra_games)
            set(runner "${game}_runner")
            qilin_add_game_runner("${game}")
            add_dependencies(roadrage_kit ${runner})
            install(TARGETS ${runner} ARCHIVE DESTINATION kit/lib COMPONENT player)

            # Link the same archive order the launcher uses, without game data.
            set(check "${runner}_link_check")
            add_executable(${check} EXCLUDE_FROM_ALL tools/player-kit/link_check.cpp)
            target_include_directories(${check} PRIVATE recomp/runtime)
            target_link_libraries(${check} PRIVATE "$<TARGET_FILE:${runner}>" ${runner_shared_libraries})
            if(runner_link_options)
                target_link_options(${check} PRIVATE ${runner_link_options})
            endif()
            add_dependencies(${check} roadrage_kit)
            add_dependencies(roadrage_kit_link_check ${check})
        endforeach()
        install(TARGETS qilin RUNTIME DESTINATION kit COMPONENT player)
        install(FILES "${kit_archive}" DESTINATION kit/lib COMPONENT player)
        install(FILES "${kit_dir}/build-flags.txt" DESTINATION kit COMPONENT player)
        install(FILES recomp/runtime/guest.hpp recomp/runtime/x87_math.hpp DESTINATION kit/include COMPONENT player)
    endif()
endif()

# ---- End to end, without the game: small hand-assembled Xbox programs ----
# Each is written as an XBE (recomp/tests/make_test_xbe.cpp), lifted by
# `qilin lift`, built with the runtime exactly as the game is, and run: the
# whole path from an executable to a native program, on every CI compiler.
add_executable(qilin_make_test_xbe recomp/tests/make_test_xbe.cpp)
target_link_libraries(qilin_make_test_xbe PRIVATE qilin_warnings)
function(qilin_add_program name expect)
    set(dir ${CMAKE_BINARY_DIR}/programs/${name})
    set(gen ${dir}/gen)
    set(sources ${gen}/lifted_000.cpp ${gen}/stubs.cpp ${gen}/table.cpp ${gen}/build.cpp)
    add_custom_command(OUTPUT ${dir}/disc/default.xbe ${sources} ${gen}/functions.hpp
        COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}/disc
        COMMAND qilin_make_test_xbe ${name} ${dir}/disc/default.xbe
        COMMAND qilin lift ${dir}/disc/default.xbe --out ${gen} --any-build
        DEPENDS qilin_make_test_xbe qilin
        COMMENT "Lifting the test program ${name}" VERBATIM)
    qilin_runner(qilin_program_${name} ${sources})
    target_include_directories(qilin_program_${name} PRIVATE ${gen})
    file(WRITE ${dir}/disc/HELLO.TXT "Hello from the disc.")
    add_test(NAME qilin_program_${name} COMMAND qilin_program_${name} --any-build --data-dir ${dir}/data ${dir}/disc)
    set_tests_properties(qilin_program_${name} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}" TIMEOUT 60 ENVIRONMENT "QILIN_EXIT_AFTER_ENTRY=1")
endfunction()
qilin_add_program(hello "the entry point returned 42")
# The x87 stack in locals across calls: 1 + 2.25 and 2.25, stored as integers (3 + 2), plus 82.
qilin_add_program(x87 "the entry point returned 87")
# "Hello from the disc.": 20 bytes, which add up to 1818.
qilin_add_program(files "the entry point returned 1818")
# A kernel function the runtime doesn't provide stops it, named, with its caller.
qilin_add_program(missing "no replacement for kernel DbgPrompt \\(ordinal 10\\), called from 0001100B")
if(Python3_Interpreter_FOUND)
    # Options that would be ignored or replaced, unsaid, are refused (any runner: here a test program's).
    add_test(NAME qilin_run_option_refusals COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/command_validation_test.py runner-options $<TARGET_FILE:qilin_program_hello>)
endif()

