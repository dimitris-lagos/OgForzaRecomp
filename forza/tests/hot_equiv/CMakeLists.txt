# The hot functions of recomp_manual.c (between its hot-equiv marks) against the
# lifted functions they replace: same results bit for bit, and the time of each.
#
#   cmake -S forza/tests/hot_equiv -B <build> -A x64 (or Win32) -D HOT_GEN=<lifted tree>
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_hot_equiv C)

set(HOT_GEN "" CACHE PATH "Tree of lifted C (required)")
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
if(NOT HOT_GEN OR NOT EXISTS "${HOT_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "HOT_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(MANUAL ${CMAKE_CURRENT_SOURCE_DIR}/../../src/recomp_manual.c)
set(GEN_C ${CMAKE_CURRENT_BINARY_DIR}/hot_lifted.c ${CMAKE_CURRENT_BINARY_DIR}/hot_manual.c)
file(GLOB _gen_chunks "${HOT_GEN}/recomp_*.c")
add_custom_command(OUTPUT ${GEN_C}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_hot_test.py
            --gen ${HOT_GEN} --manual ${MANUAL}
            --out-lifted ${CMAKE_CURRENT_BINARY_DIR}/hot_lifted.c --out-manual ${CMAKE_CURRENT_BINARY_DIR}/hot_manual.c
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_hot_test.py ${MANUAL} ${_gen_chunks})

add_executable(hot_equiv test_main.c ${GEN_C})
target_include_directories(hot_equiv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src ${HOT_GEN}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src)
target_compile_definitions(hot_equiv PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(hot_equiv PRIVATE /bigobj $<$<CONFIG:Release>:/O2 /Ob2>)
endif()
enable_testing()
add_test(NAME hot_equiv COMMAND hot_equiv)
