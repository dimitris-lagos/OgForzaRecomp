# Any natively written function against its lifted version, on the memory of a
# real race (src/replay_capture.c writes it): the same registers, the same bytes.
# To add a function, add its line to functions.def.
#
#   cmake -S forza/tests/tree_replay -B <build> -A Win32 -D XBOXRECOMP_DIR=<runtime>
#         -D REPLAY_GEN=<lifted tree> -D REPLAY_XBE=<default.xbe> [-D REPLAY_CAPTURES=<folder of .fzr files>]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# REPLAY_GEN: a tree after host_sse and x87_locals, not after reg_liveness, which
# drops registers this test compares. Best one lifted without the inline leaves
# (x87_locals without --leaf): then the original code is all there is on that side.
# It is compiled once; a change of the native code links again in seconds.
cmake_minimum_required(VERSION 3.20)
project(forza_tree_replay C)

set(REPLAY_GEN "" CACHE PATH "Tree of lifted C (required)")
set(REPLAY_XBE "" CACHE FILEPATH "The title's default.xbe: its kernel imports, and the memory of the synthetic test")
set(REPLAY_CAPTURES "" CACHE PATH "Folder with captures of the game (.fzr); empty: the synthetic test only")
set(REPLAY_RAM_MB 64 CACHE STRING "Console RAM of the captures: 64, or 128 for a run with FZ_RAM_MB=128")
set(REPLAY_STEPS 4 CACHE STRING "Simulation frames to run from each capture")
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
if(NOT REPLAY_GEN OR NOT EXISTS "${REPLAY_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "REPLAY_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Win32 and MSVC only: the arithmetic is the x87's (configure with -A Win32)")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

# As the XP build has them, but for the mask: RAM is folded to its size, so that
# a mirror needs no second mapping (memory with a write watch cannot have one).
math(EXPR _mask "0x80000000 + ${REPLAY_RAM_MB} * 1048576 - 1" OUTPUT_FORMAT HEXADECIMAL)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX RECOMP_ADDR_MASK=${_mask}u RECOMP_FIXED_BASE=0x10010000u)
add_compile_options(/arch:SSE /bigobj)
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)

# The lifted functions. /hotpatch: every one begins with an instruction the test
# can turn into a jump, and callers assume nothing about it. /Ob1: none is inlined.
file(GLOB LIFTED CONFIGURE_DEPENDS "${REPLAY_GEN}/recomp_*.c")
set(REPLAY_LIFTED_LIB "" CACHE FILEPATH "lifted.lib of another build of the same REPLAY_GEN: spares compiling the tree again")
if(REPLAY_LIFTED_LIB)
    add_library(lifted STATIC IMPORTED)
    set_target_properties(lifted PROPERTIES IMPORTED_LOCATION "${REPLAY_LIFTED_LIB}")
else()
    add_library(lifted STATIC ${LIFTED})
    target_include_directories(lifted PRIVATE ${REPLAY_GEN})
    target_compile_options(lifted PRIVATE /w /MP4 /GS- $<$<CONFIG:Release>:/O2 /Ob1> /hotpatch)
    # Three long vector routines crash VS2019's optimiser (C1001): their file goes without.
    foreach(_file ${LIFTED})
        file(STRINGS ${_file} _long REGEX "^void sub_(002E5930|002E64A0|002E7BC0)\\(void\\)$" LIMIT_COUNT 1)
        if(_long)
            set_source_files_properties(${_file} PROPERTIES COMPILE_OPTIONS "/Od")
        endif()
    endforeach()
endif()

# The native functions: src/native/*.c and the marked part of recomp_manual.c.
file(GLOB NATIVE CONFIGURE_DEPENDS "${SRC}/native/*.c")
set(GLUE ${CMAKE_CURRENT_BINARY_DIR}/glue.c)
set(HOT ${CMAKE_CURRENT_BINARY_DIR}/hot_part.c)
add_custom_command(OUTPUT ${GLUE} ${HOT}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/make_glue.py --gen ${REPLAY_GEN}
            --manual ${SRC}/recomp_manual.c --out-glue ${GLUE} --out-hot ${HOT} ${NATIVE}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_glue.py ${SRC}/recomp_manual.c ${NATIVE} ${LIFTED})
add_library(glue STATIC ${GLUE})
target_include_directories(glue PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${REPLAY_GEN})
target_compile_options(glue PRIVATE /w /hotpatch)

add_executable(tree_replay tree_replay.c ${SRC}/replay_capture.c ${HOT} ${NATIVE})
target_include_directories(tree_replay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${SRC}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src ${XBOXRECOMP_DIR}/src/kernel)
target_link_libraries(tree_replay PRIVATE lifted glue)
target_link_options(tree_replay PRIVATE /LARGEADDRESSAWARE /DYNAMICBASE:NO /INCREMENTAL:NO
    /FUNCTIONPADMIN:5 /OPT:NOICF /STACK:33554432 /MAP)
file(GLOB BATCHES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native_*.def")
set_property(SOURCE tree_replay.c APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/functions.def;${CMAKE_CURRENT_SOURCE_DIR}/stubs.def;${BATCHES}")

enable_testing()
if(REPLAY_XBE)
    set(SYN ${CMAKE_CURRENT_BINARY_DIR}/synthetic.fzr)
    add_test(NAME make_synthetic COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/make_synthetic.py --xbe ${REPLAY_XBE} --ram-mb ${REPLAY_RAM_MB} --out ${SYN})
    set_tests_properties(make_synthetic PROPERTIES FIXTURES_SETUP synthetic)
    # The functions make_synthetic.py has data for; rand (0x2F9026) against itself.
    set(_only --only 0xAF920,0xDD220,0xDD290,0xDD320,0x1D1650,0x1FA140,0x207C30,0x243F30,0x243E80,0x243F70,0x244030,0x250B60,0x2515A0,0xF20C0
        --identity 0x2F9026)
    foreach(_mode own tree root faults)
        add_test(NAME synthetic_${_mode} COMMAND tree_replay --xbe ${REPLAY_XBE} --mode ${_mode} ${_only} ${SYN})
        set_tests_properties(synthetic_${_mode} PROPERTIES FIXTURES_REQUIRED synthetic)
    endforeach()
    # The game's own writer, on made-up registers, then what it wrote.
    set(_again ${CMAKE_CURRENT_BINARY_DIR}/recaptured)
    file(MAKE_DIRECTORY ${_again})
    add_test(NAME recapture COMMAND tree_replay --xbe ${REPLAY_XBE} --recapture ${_again} ${SYN})
    set_tests_properties(recapture PROPERTIES FIXTURES_REQUIRED synthetic FIXTURES_SETUP recaptured)
    add_test(NAME recaptured COMMAND tree_replay --xbe ${REPLAY_XBE} --root 0x000DD220 --only 0x000DD220
        ${_again}/race-0-frame-000600.fzr)
    set_tests_properties(recaptured PROPERTIES FIXTURES_REQUIRED recaptured)
endif()
if(REPLAY_CAPTURES)
    file(GLOB _captures "${REPLAY_CAPTURES}/*.fzr")
    if(NOT _captures OR NOT REPLAY_XBE)
        message(FATAL_ERROR "REPLAY_CAPTURES needs .fzr files in it (${REPLAY_CAPTURES}) and REPLAY_XBE")
    endif()
    foreach(_mode own tree root)
        add_test(NAME race_${_mode} COMMAND tree_replay --xbe ${REPLAY_XBE} --mode ${_mode} --steps ${REPLAY_STEPS} ${_captures})
    endforeach()
    # The longest one, in three parts that can run side by side (ctest -j). Each part
    # takes every third capture: an early one alone does not reach every function.
    list(LENGTH _captures _n)
    set(_parts 0)
    if(_n GREATER 5)
        set(_parts 0 1 2)
    endif()
    foreach(_part ${_parts})
        set(_some)
        set(_i 0)
        foreach(_capture ${_captures})
            math(EXPR _mod "${_i} % 3")
            if(_n LESS 6 OR _mod EQUAL _part)
                list(APPEND _some ${_capture})
            endif()
            math(EXPR _i "${_i} + 1")
        endforeach()
        add_test(NAME race_faults_${_part} COMMAND tree_replay --xbe ${REPLAY_XBE} --mode faults --some --steps ${REPLAY_STEPS} ${_some})
    endforeach()
endif()
