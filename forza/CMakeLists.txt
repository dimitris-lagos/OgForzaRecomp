cmake_minimum_required(VERSION 3.20)

# ============================================================================
# YOUR_GAME_NAME - Static Recompilation
#
# Copy this template to your game project root and customize:
#   1. Change the project name below
#   2. Set XBOXRECOMP_DIR to where you cloned xboxrecomp
#   3. Adjust source file lists as you add game-specific code
#   4. Add any game-specific compile definitions or link libraries
# ============================================================================

project(forza_recomp C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Common definitions
add_compile_definitions(
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

# ── xboxrecomp toolkit ──────────────────────────────────────────
#
# Option A: xboxrecomp as a subdirectory (simplest)
#   Place xboxrecomp/ next to your game project and use a relative path.
#
# Option B: find_package (if you install xboxrecomp system-wide)
#   find_package(xboxrecomp REQUIRED)
#
# Adjust this path to point to your xboxrecomp clone:
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../xboxrecomp" CACHE PATH
    "Path to the xboxrecomp toolkit root directory")

# SDL3 game controllers (src/input/pad_host_win32.c). Found here,
# before the runtime, so the imported target is visible to both; the DLL and
# the community mapping database go next to the executable (below).
set(FORZA_SDL3_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../deps/SDL3-3.4.18/cmake" CACHE PATH "SDL3 cmake dir")
set(FORZA_PAD_DB "${CMAKE_CURRENT_SOURCE_DIR}/../deps/gamecontrollerdb.txt" CACHE FILEPATH "gamecontrollerdb.txt")
if(EXISTS "${FORZA_SDL3_DIR}/SDL3Config.cmake")
    set(SDL3_DIR "${FORZA_SDL3_DIR}")
    find_package(SDL3 CONFIG QUIET)
endif()

# Add xboxrecomp as a subdirectory -- this builds all 6 runtime libraries
# and provides the 'xboxrecomp' umbrella target to link against.
add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)

# ── Recompiled game executable ──────────────────────────────────

# Collect generated recompiled code.
# The recomp pipeline outputs files into src/recomp/gen/.
# With --split 1000, you get gen_0000.c, gen_0001.c, etc.
# CONFIGURE_DEPENDS so re-running the recompiler picks up added/removed files
# without a manual re-configure. A plain GLOB is evaluated once at configure
# time, so a newly generated file (an extra chunk, recomp_stubs_unresolved.c)
# is silently left out of the build and shows up as unresolved externals.
# Workspace layout: the lift pipeline writes the generated code to ../pipeline/gen.
set(RECOMP_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../work/pipeline/gen" CACHE PATH
    "Directory with the generated recomp sources (recomp --gen-dir)")
file(GLOB RECOMP_GEN_SOURCES CONFIGURE_DEPENDS "${RECOMP_GEN_DIR}/*.c")

# Core game sources
set(GAME_SOURCES
    src/main.c
    src/recomp_manual.c
    src/dsound_hle.c        # FZ_DSOUND: DirectSound in software
    src/car_list.c          # more than 300 cars (FZ_CAR_LIST)
    src/course_tyres.c      # tyres for a dirt or snow course (FZ_COURSE_TYRES)
    src/best_laps.c         # best laps of added courses
    src/best_laps_file.c
    src/gt4_cars.c          # cars drawn as Gran Turismo 4 does (FZ_GT4_CARS)
    src/replay_capture.c    # captures for tests/tree_replay (FZ_REPLAY_CAPTURE)
    src/guest_range.c       # is an address guest memory?
    src/quit_menu.c         # "Quit Game" in the title's menus (FZ_QUIT_MENU)
    src/pc_settings_menu.c  # "PC Settings" in the title's menus (FZ_PC_SETTINGS)
    # Add game-specific sources here, e.g.:
    # src/asset_loader.c
    # src/custom_renderer.c
)

# The recomp pipeline also generates a dispatch header and function declarations.
# These are included by the generated .c files:
#   src/recomp/gen/recomp_funcs.h    - extern declarations for all recompiled functions
#   src/recomp/recomp_dispatch.h     - binary search dispatch table
#   src/recomp/recomp_types.h        - register model, ICALL macros, MEM helpers

# Functions of the title written by hand: always in a 32-bit build (x87 and SSE1),
# by default in an x64 one; without them recomp_manual.c leads their wrappers to the lifted
# code. src/native/native_select.h names those that stay lifted all the same.
set(FORZA_NATIVE_ON OFF)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(FORZA_NATIVE_ON ON)
elseif(MSVC)
    option(FORZA_NATIVE "x64: build src/native in place of the lifted code" ON)
    set(FORZA_NATIVE_ON ${FORZA_NATIVE})
endif()
if(FORZA_NATIVE_ON)
    file(GLOB NATIVE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/native/*.c)
    set_source_files_properties(${NATIVE_SOURCES} PROPERTIES COMPILE_OPTIONS "/Oi;/GS-;/Gy")
    list(APPEND GAME_SOURCES ${NATIVE_SOURCES})
    set_property(SOURCE src/recomp_manual.c src/main.c APPEND PROPERTY COMPILE_DEFINITIONS FZ_NATIVE_FILES)
endif()

add_executable(${PROJECT_NAME} WIN32
    ${GAME_SOURCES}
    ${RECOMP_GEN_SOURCES}
)

# car_list.h tells callers apart by the return addresses in the lifted code; no
# build from a lift without them (a profile could be damaged).
set(LIFT_CHECKED ${CMAKE_CURRENT_BINARY_DIR}/check_lift.stamp)
add_custom_command(OUTPUT ${LIFT_CHECKED}
    COMMAND ${CMAKE_COMMAND} -D GEN=${RECOMP_GEN_DIR} -D STAMP=${LIFT_CHECKED}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lift.cmake
    DEPENDS ${RECOMP_GEN_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lift.cmake
    COMMENT "Checking the lifted code for the calls of car_list.h" VERBATIM)
add_custom_target(check_lift DEPENDS ${LIFT_CHECKED})
add_dependencies(${PROJECT_NAME} check_lift)

# The GP's effects program compiled ahead of time (src/gp/gp_effects.c,
# generated ahead of time from a race recording of the DSP; optional,
# main.c hands it to the APU). It includes the runtime's dsp56k.c.
option(FORZA_GP_EFFECTS "Compile src/gp/gp_effects.c when it is there" ON)
if(FORZA_GP_EFFECTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/gp/gp_effects.c)
    target_sources(${PROJECT_NAME} PRIVATE src/gp/gp_effects.c)
    set_source_files_properties(src/gp/gp_effects.c PROPERTIES
        INCLUDE_DIRECTORIES ${XBOXRECOMP_DIR}/src/apu)
    # Optimised on its own (minutes for MSVC); left out of /GL so that every
    # /LTCG link does not compile it again.
    if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        set_source_files_properties(src/gp/gp_effects.c PROPERTIES COMPILE_OPTIONS "/GL-")
    endif()
    target_compile_definitions(${PROJECT_NAME} PRIVATE FZ_HAVE_GP_AOT=1)
endif()

# Link against the xboxrecomp umbrella target (all 6 runtime libraries)
target_link_libraries(${PROJECT_NAME} PRIVATE xboxrecomp)

# The title's own run-log lines are the "Game log lines" of the settings
# window (src/platform/recomp_log.h: RECOMP_LOG_GAME = 3).
target_compile_definitions(${PROJECT_NAME} PRIVATE RECOMP_LOG_TU_CAT=3)

# "Quit Game" in the title's menus ends the program; in a build with this off a
# "yes" is logged and the menu comes back.
option(FORZA_QUIT_MENU_EXIT "Let Quit Game end the program" ON)
if(FORZA_QUIT_MENU_EXIT)
    target_compile_definitions(${PROJECT_NAME} PRIVATE FZ_QUIT_MENU_EXIT=1)
endif()

# Which lift this is (its passes and the start of a hash over the tree), for the run
# log: says of a measurement what was measured.
set(FORZA_LIFT "" CACHE STRING "Name of the lift in RECOMP_GEN_DIR, for the run log")
if(FORZA_LIFT)
    set_property(SOURCE src/main.c APPEND PROPERTY COMPILE_DEFINITIONS "FZ_LIFT=\"${FORZA_LIFT}\"")
endif()

# Include paths for generated recomp headers
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp
    ${RECOMP_GEN_DIR}
    ${XBOXRECOMP_DIR}/include
)

# SDL3.dll and gamecontrollerdb.txt beside the executable.
if(TARGET SDL3::SDL3)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FORZA_PAD_DB} $<TARGET_FILE_DIR:${PROJECT_NAME}>)
endif()

# trackvis.exe beside the executable: a helper of the converters behind the
# settings window's Gran Turismo 4 page (fz_import_page in main.c), which are not
# part of this project; made where their folder is there.
set(FORZA_GT4_TOOLS "${CMAKE_CURRENT_SOURCE_DIR}/../../../scripts/content" CACHE PATH
    "Folder of the Gran Turismo 4 converters (trackvis.c)")
if(EXISTS "${FORZA_GT4_TOOLS}/trackvis.c" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(trackvis "${FORZA_GT4_TOOLS}/trackvis.c")
    target_compile_definitions(trackvis PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(trackvis PRIVATE /fp:fast)
        target_link_options(trackvis PRIVATE /Brepro)
    endif()
    add_dependencies(${PROJECT_NAME} trackvis)
endif()

# Windows SDK libraries needed at link time
target_link_libraries(${PROJECT_NAME} PRIVATE
    d3d11
    dxgi
    dxguid
    $<IF:$<BOOL:${MINGW}>,xinput1_4,xinput>   # see src/input/CMakeLists.txt
    winmm
    # Lets the fault handler resolve the host RIP back to the generated
    # function's symbol, i.e. to the guest function that faulted.
    dbghelp
)

# MSVC-specific: large address aware, increase section limit for big generated files
if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE
        /LARGEADDRESSAWARE
        /MAP    # linker map, so tools/symbolize.py can name a crash address
        /DYNAMICBASE:NO   # fixed 0x140000000 base, so a crash RIP matches the map
        /Brepro           # no time of the build in it: the same sources give the same bytes
    )
    # The generated code files can be very large. Increase object file section limit.
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
    # compile the generated chunks in parallel. MSBuild otherwise
    # runs cl one file at a time inside a project. 6, not all 12 threads: each
    # ~1.3 MB chunk at /O2 can take a GB or two of RAM.
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")   # clang-cl ignores /MP
        target_compile_options(${PROJECT_NAME} PRIVATE /MP6)
    endif()
    # FORZA_LTCG=ON compiles the lifted code for whole-program
    # optimisation (/GL + /LTCG), so the many small functions inline across the
    # chunk files, and drops the per-function stack cookie (/GS-). Heavy to
    # link; built in its own directory to compare.
    option(FORZA_LTCG "Whole-program optimisation of the generated code" OFF)
    # clang-cl (build-clang, for benchmarking against MSVC).
    # -fwrapv: the lifted code relies on two's-complement wraparound;
    # clang-cl already defaults to -fno-strict-aliasing (said explicitly here).
    # FORZA_LTCG maps to ThinLTO; it needs lld-link and llvm-lib.
    if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
        target_compile_options(${PROJECT_NAME} PRIVATE
            /clang:-fwrapv /clang:-fno-strict-aliasing)
        if(FORZA_LTCG)
            # /volatile:iso is clang-cl's default on x64; stated for parity.
            target_compile_options(${PROJECT_NAME} PRIVATE -flto=thin /GS- /volatile:iso)
            set(FORZA_LTO_JOBS 4 CACHE STRING "ThinLTO backend threads at link time")
            target_link_options(${PROJECT_NAME} PRIVATE /opt:lldltojobs=${FORZA_LTO_JOBS})
        endif()
    elseif(FORZA_LTCG)
        target_compile_options(${PROJECT_NAME} PRIVATE /GL /GS-)
        # volatile:iso -- guest memory accesses stay volatile (performed, in
        # order among themselves) but stop being compiler fences for the lifted
        # register globals; x64 keeps the x86 store order in hardware.
        option(FORZA_VOLATILE_ISO "ISO volatile semantics for the generated code" OFF)
        if(FORZA_VOLATILE_ISO)
            target_compile_options(${PROJECT_NAME} PRIVATE /volatile:iso)
        endif()
        target_link_options(${PROJECT_NAME} PRIVATE /LTCG)
        # Profile-guided optimisation, in two links of the same objects:
        # FORZA_PGO=instrument makes a (slow) program that counts; play with it,
        # write the counts with pgosweep.exe (a killed program writes none) and
        # keep them beside FORZA_PGO_FILE as <name>!1.pgc. FORZA_PGO=use then
        # links with them: what ran is laid out together and optimised for
        # speed, the rest for size. Configure with
        # CMAKE_INTERPROCEDURAL_OPTIMIZATION=ON to cover the runtime as well.
        set(FORZA_PGO "" CACHE STRING "empty, instrument or use")
        set(FORZA_PGO_FILE "${CMAKE_BINARY_DIR}/forza.pgd" CACHE FILEPATH "Profile database")
        if(FORZA_PGO STREQUAL "instrument")
            # MEMMAX: left alone the counters reserve 260 MB, over the guest
            # memory's fixed address in a 32-bit program.
            target_link_options(${PROJECT_NAME} PRIVATE
                "/GENPROFILE:PGD=${FORZA_PGO_FILE},MEMMAX=67108864")
        elseif(FORZA_PGO STREQUAL "use")
            target_link_options(${PROJECT_NAME} PRIVATE "/USEPROFILE:PGD=${FORZA_PGO_FILE}")
        endif()
    endif()
endif()

# ── Game-specific additions ─────────────────────────────────────
#
# Add any game-specific libraries, loaders, or custom renderers below.
# Examples:
#
# # Custom texture loader for your game's format
# target_sources(${PROJECT_NAME} PRIVATE src/texture_loader.c)
#
# # If your game uses RenderWare, you may need a RW bridge layer
# target_sources(${PROJECT_NAME} PRIVATE src/rw_bridge.c)
#
# # Additional compile definitions for debugging
# target_compile_definitions(${PROJECT_NAME} PRIVATE
#     ENABLE_ICALL_TRACE=1
#     VERBOSE_KERNEL_LOG=1
# )
