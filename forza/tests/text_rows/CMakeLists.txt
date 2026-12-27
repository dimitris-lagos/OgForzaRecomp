# The rows of a wrapped text (fz_measure_row in recomp_manual.c) against the
# title's own way, with the lifted functions down to the glyph cache: the same
# rows, height and glyph cache, and the time of each way.
#
#   cmake -S forza/tests/text_rows -B <build> -A x64 (or Win32) -D TEXT_GEN=<lifted tree>
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_text_rows C)

set(TEXT_GEN "" CACHE PATH "Tree of lifted C (required)")
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
if(NOT TEXT_GEN OR NOT EXISTS "${TEXT_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "TEXT_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(MANUAL ${CMAKE_CURRENT_SOURCE_DIR}/../../src/recomp_manual.c)
set(GEN_C ${CMAKE_CURRENT_BINARY_DIR}/text_lifted.c ${CMAKE_CURRENT_BINARY_DIR}/text_manual.c)
file(GLOB _gen_chunks "${TEXT_GEN}/recomp_*.c")
add_custom_command(OUTPUT ${GEN_C}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_text_test.py
            --gen ${TEXT_GEN} --manual ${MANUAL}
            --out-lifted ${CMAKE_CURRENT_BINARY_DIR}/text_lifted.c --out-manual ${CMAKE_CURRENT_BINARY_DIR}/text_manual.c
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_text_test.py ${MANUAL} ${_gen_chunks})

add_executable(text_rows test_main.c ${GEN_C})
target_include_directories(text_rows PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src ${TEXT_GEN}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src)
target_compile_definitions(text_rows PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_options(text_rows PRIVATE /arch:SSE)
endif()
enable_testing()
add_test(NAME text_rows COMMAND text_rows)
