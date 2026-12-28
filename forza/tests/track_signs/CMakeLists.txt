# Test of the track menu with more than 50 track signs: the wrappers around
# 0x141DC0 and 0x168A30 (recomp_manual.c). It runs the title's
# own lifted functions, so it needs a lifted tree; it does not need the game.
#
#   cmake -S forza/tests/track_signs -B <build> -D TRACK_SIGNS_GEN=<lifted tree> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_track_signs_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(TRACK_SIGNS_GEN "" CACHE PATH "Tree of lifted C")
if(NOT EXISTS "${TRACK_SIGNS_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "TRACK_SIGNS_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MANUAL ${CMAKE_CURRENT_SOURCE_DIR}/../../src/recomp_manual.c)
set(LIFTED_C ${CMAKE_CURRENT_BINARY_DIR}/lifted.c)
set(WRAPPER_C ${CMAKE_CURRENT_BINARY_DIR}/wrapper.c)
file(GLOB _gen_chunks "${TRACK_SIGNS_GEN}/recomp_*.c")
add_custom_command(OUTPUT ${LIFTED_C} ${WRAPPER_C}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_test.py
            --gen ${TRACK_SIGNS_GEN} --manual ${MANUAL} --out ${LIFTED_C} --wrappers ${WRAPPER_C}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_test.py ${CMAKE_CURRENT_SOURCE_DIR}/../car_list/gen_bits_test.py
            ${MANUAL} ${_gen_chunks})
add_executable(track_signs_test test_main.c ${LIFTED_C} ${WRAPPER_C})
target_include_directories(track_signs_test PRIVATE ${TRACK_SIGNS_GEN}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(track_signs_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_options(track_signs_test PRIVATE /arch:SSE)
endif()

enable_testing()
add_test(NAME track_signs COMMAND track_signs_test)
add_test(NAME track_signs_without_wrapper COMMAND track_signs_test raw)
