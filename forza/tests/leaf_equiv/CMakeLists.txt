# Leaf equivalence test: the inline C of forza/src/recomp_leaf.h against the
# lifted functions it replaces, bit for bit (test_main.c).
#
#   cmake -S forza/tests/leaf_equiv -B <build> -A x64 -D LEAF_GEN=<lifted tree>
#         -D LEAF_HEADER=<the leaf header of that build>
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V -j 3
#
# LEAF_GEN is the reference: a tree of lifted C after the passes of the game's
# build up to x87_locals (host_sse where the build has it), with x87_locals run
# WITHOUT --leaf and reg_liveness not run: that one drops registers nobody
# reads, which the leaves still write. It is read at build time and nothing
# from it is written outside the build directory.
#
# Built like the game: -A x64 as the PC's (whole-program optimisation, a memory
# base in a variable), -A Win32 as the XP's (/arch:SSE, the fixed guest base and
# address fold).
cmake_minimum_required(VERSION 3.20)
project(forza_leaf_equiv C)

set(LEAF_GEN "" CACHE PATH "Reference tree of lifted C (required)")
set(LEAF_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/../../src/recomp_leaf.h" CACHE FILEPATH "Leaf header under test")
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(LEAF_ITERATIONS 5000 CACHE STRING "Inputs per leaf and floating-point mode")
# ceil and floor (002F8F46, 002F95E7) are the C runtime's, whose lifted form
# reaches the runtime's error handler through a pointer for a NaN. The PC's
# header does not have them (pc_leaves in build.py).
set(LEAF_SKIP "002F8F46;002F95E7" CACHE STRING "Leaves not tested")
# Registers the lifted function changes, the leaf does not, and no caller reads
# (the workspace's leaf_liveness.py), beside those the header declares dead.
set(LEAF_DEAD "002F8078:ecx;000F57C0:xmm0;000F57E0:xmm0;000F5800:xmm0+xmm1+xmm2;000F5960:xmm0+xmm1+xmm2;000F62B0:ecx+status;0026DB9F:status;0026DBCF:status;0026DCE6:status" CACHE STRING "ADDR:reg+reg;...")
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
            --gen ${LEAF_GEN} --leaf ${LEAF_HEADER} --runtime ${XBOXRECOMP_DIR} --out ${GEN_C}
            "--skip=${LEAF_SKIP}" "--dead=${LEAF_DEAD}"
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_leaf_test.py ${LEAF_HEADER}
            ${XBOXRECOMP_DIR}/tools/recomp/x87_locals.py ${_gen_chunks}
    COMMENT "Leaf test from ${LEAF_GEN}"
    VERBATIM)

add_executable(leaf_equiv test_main.c ${GEN_C})
target_include_directories(leaf_equiv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${LEAF_GEN} ${SRC}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src)
target_compile_definitions(leaf_equiv PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_definitions(leaf_equiv PRIVATE RECOMP_ADDR_MASK=0x8FFFFFFFu RECOMP_FIXED_BASE=0x10010000u)
endif()
if(MSVC)
    target_compile_options(leaf_equiv PRIVATE /bigobj $<$<CONFIG:Release>:/O2 /Ob2 /GL /GS->)
    target_link_options(leaf_equiv PRIVATE $<$<CONFIG:Release>:/LTCG /INCREMENTAL:NO>)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(leaf_equiv PRIVATE /arch:SSE)
    endif()
endif()

enable_testing()
foreach(word 7F 27F 37F)
    add_test(NAME leaf_equiv_${word} COMMAND leaf_equiv ${LEAF_ITERATIONS} ${word})
endforeach()
