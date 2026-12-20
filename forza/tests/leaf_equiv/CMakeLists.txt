# Leaf equivalence test: the inline C of forza/src/recomp_leaf.h against the
# lifted functions it replaces, bit for bit (test_main.c).
#
#   cmake -S forza/tests/leaf_equiv -B <build> -A Win32 -D LEAF_GEN=<lifted tree>
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# LEAF_GEN is the reference: a tree of lifted C after the same passes as the
# game's build (host_sse, x87_locals, reg_liveness). It is read at build time
# and nothing from it is written outside the build directory. Built like the
# game's XP target: 32-bit, /arch:SSE, the fixed guest base and address fold.
cmake_minimum_required(VERSION 3.20)
project(forza_leaf_equiv C)

set(LEAF_GEN "" CACHE PATH "Reference tree of lifted C (required)")
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(LEAF_ITERATIONS 20000 CACHE STRING "Runs per leaf and floating-point mode")
# Leaves known not to give every register as the lifted code (2026-12-20):
# _ftol2 (002F8078) leaves ecx unset, and in a caller that keeps eax and edx in
# the globals those too; ceil and floor (002F8F46, 002F95E7) are the C
# runtime's, whose lifted form changes eax, ecx, ebx and esi and reaches the
# runtime's error handler through a pointer for a NaN.
set(LEAF_SKIP "002F8078;002F8F46;002F95E7" CACHE STRING "Leaves not tested")
if(NOT LEAF_GEN OR NOT EXISTS "${LEAF_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "LEAF_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
set(GEN_C ${CMAKE_CURRENT_BINARY_DIR}/leaf_equiv_gen.c)
file(GLOB _gen_chunks "${LEAF_GEN}/recomp_*.c")
add_custom_command(
    OUTPUT ${GEN_C}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_leaf_test.py
            --gen ${LEAF_GEN} --leaf ${SRC}/recomp_leaf.h --runtime ${XBOXRECOMP_DIR} --out ${GEN_C}
            "--skip=${LEAF_SKIP}"
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_leaf_test.py ${SRC}/recomp_leaf.h
            ${XBOXRECOMP_DIR}/tools/recomp/x87_locals.py ${_gen_chunks}
    COMMENT "Leaf test from ${LEAF_GEN}")

add_executable(leaf_equiv test_main.c ${GEN_C})
target_include_directories(leaf_equiv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${SRC} ${LEAF_GEN}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src)
target_compile_definitions(leaf_equiv PRIVATE RECOMP_ADDR_MASK=0x8FFFFFFFu
    RECOMP_FIXED_BASE=0x10010000u WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(leaf_equiv PRIVATE /bigobj $<$<CONFIG:Release>:/O2 /Ob2>)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(leaf_equiv PRIVATE /arch:SSE)
    endif()
endif()

enable_testing()
add_test(NAME leaf_equiv COMMAND leaf_equiv ${LEAF_ITERATIONS})
