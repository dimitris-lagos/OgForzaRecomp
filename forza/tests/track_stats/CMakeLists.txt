# Test of the wrapper around CRaceTableCollection_ReadIndex (recomp_manual.c):
# a Drivatar saved with fewer tracks than today's list has. It runs the title's
# own lifted functions, so it needs a lifted tree; it does not need the game.
#
#   cmake -S forza/tests/track_stats -B <build> -D TRACK_STATS_GEN=<lifted tree> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_track_stats_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(TRACK_STATS_GEN "" CACHE PATH "Tree of lifted C")
if(NOT EXISTS "${TRACK_STATS_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "TRACK_STATS_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MANUAL ${CMAKE_CURRENT_SOURCE_DIR}/../../src/recomp_manual.c)
set(LIFTED_C ${CMAKE_CURRENT_BINARY_DIR}/lifted.c)
set(WRAPPER_C ${CMAKE_CURRENT_BINARY_DIR}/wrapper.c)
file(GLOB _gen_chunks "${TRACK_STATS_GEN}/recomp_*.c")
add_custom_command(OUTPUT ${LIFTED_C} ${WRAPPER_C}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_test.py
            --gen ${TRACK_STATS_GEN} --manual ${MANUAL} --out ${LIFTED_C} --wrappers ${WRAPPER_C}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_test.py ${CMAKE_CURRENT_SOURCE_DIR}/../car_list/gen_bits_test.py
            ${MANUAL} ${_gen_chunks})
add_executable(track_stats_test test_main.c ${LIFTED_C} ${WRAPPER_C})
target_include_directories(track_stats_test PRIVATE ${TRACK_STATS_GEN}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(track_stats_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_options(track_stats_test PRIVATE /arch:SSE)
endif()

enable_testing()
add_test(NAME track_stats COMMAND track_stats_test)
add_test(NAME track_stats_without_wrapper COMMAND track_stats_test raw)
