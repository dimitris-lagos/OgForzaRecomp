# DirectSound mixer test: forza/src/dsound_hle.c's light path (the old PCs'
# setting) on a synthetic race-like scene, with each of the mixer's switches
# off and on (test_main.c). The switches that keep the sound must give
# bit-identical output; FZ_DSOUND_BLOCKS may differ by a float rounding, under
# a bound. Prints each one's time, split by stage.
#
#   cmake -S forza/tests/dsound_mix -B <build> -A Win32
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# Built like the game's XP target: 32-bit, /arch:SSE (SSE1, no SSE2). No game
# data: the sounds, the direction table and the title's calls are made up.
cmake_minimum_required(VERSION 3.20)
project(forza_dsound_mix C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(DSOUND_MIX_PERIODS 3750 CACHE STRING "Periods of 256 frames mixed per run")
if(NOT EXISTS "${XBOXRECOMP_DIR}/templates/runtime/recomp_types.h")
    message(FATAL_ERROR "XBOXRECOMP_DIR must name an xboxrecomp checkout (templates/runtime/recomp_types.h not found)")
endif()

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
add_executable(dsound_mix test_main.c)
target_include_directories(dsound_mix PRIVATE ${SRC} ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/src/platform
    ${XBOXRECOMP_DIR}/src/apu ${XBOXRECOMP_DIR}/src/kernel ${XBOXRECOMP_DIR}/src ${XBOXRECOMP_DIR}/include)
target_compile_definitions(dsound_mix PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(dsound_mix PRIVATE winmm)
if(MSVC)
    target_compile_options(dsound_mix PRIVATE $<$<CONFIG:Release>:/O2 /Ob2>)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(dsound_mix PRIVATE /arch:SSE)
    endif()
endif()

enable_testing()
add_test(NAME dsound_mix COMMAND dsound_mix --periods ${DSOUND_MIX_PERIODS} --repeat 1)
