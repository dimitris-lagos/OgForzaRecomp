# Two lifted trees on the memory of a race: does a late pass of the lifter change
# what a step of the simulation leaves? One program per tree (tree_twin.c), built
# with the game's own options; compare.py runs two of them and compares.
#
#   cmake -S forza/tests/tree_twin -B <build> -A x64 -D TWIN_GEN=<lifted tree>
#         -D XBOXRECOMP_DIR=<runtime> [-D TWIN_CALLS=ON] [-D TWIN_NATIVE=ON]
#   cmake --build <build> --config Release
#   py -3 compare.py --a <base build> --b <build> --xbe <default.xbe> --out <folder> <captures>
#
# TWIN_NATIVE: with src/native and the game's own routing to it, for a comparison
# (compare.py --native) with the program of the same tree that has none of it.
#
# A folder is configured for one tree; another tree gets another folder.
cmake_minimum_required(VERSION 3.20)
project(forza_tree_twin C)

set(TWIN_GEN "" CACHE PATH "Tree of lifted C, after --reg-cache at least (required)")
option(TWIN_CALLS "Count every call of a lifted function (RECOMP_CALL_PROFILE)" OFF)
option(TWIN_NATIVE "The native functions, routed as recomp_manual.c routes them with FORZA_NATIVE" OFF)
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
if(NOT TWIN_GEN OR NOT EXISTS "${TWIN_GEN}/recomp_funcs.h")
    message(FATAL_ERROR "TWIN_GEN must name a tree of lifted C (recomp_funcs.h not found)")
endif()
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "x64 and MSVC only (configure with -A x64); the 32-bit build has tests/tree_replay")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

file(GLOB LIFTED CONFIGURE_DEPENDS "${TWIN_GEN}/recomp_*.c")
set(GLUE ${CMAKE_CURRENT_BINARY_DIR}/glue.c)
set(MAKE_GLUE ${CMAKE_CURRENT_SOURCE_DIR}/../tree_replay/make_glue.py)
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
if(TWIN_NATIVE)
    file(GLOB NATIVE CONFIGURE_DEPENDS "${SRC}/native/*.c")
    set(SHIP ${CMAKE_CURRENT_BINARY_DIR}/ship_part.c)
    set(SHIP_OPTIONS --manual ${SRC}/recomp_manual.c --out-ship ${SHIP} ${NATIVE})
    set_source_files_properties(${NATIVE} PROPERTIES COMPILE_OPTIONS "/Oi;/GS-;/Gy")      # as forza/CMakeLists.txt
    set_source_files_properties(${SHIP} PROPERTIES COMPILE_DEFINITIONS FZ_NATIVE_FILES
        OBJECT_DEPENDS ${SRC}/native/native_select.h)
endif()
add_custom_command(OUTPUT ${GLUE} ${SHIP}
    COMMAND Python3::Interpreter ${MAKE_GLUE} --gen ${TWIN_GEN} --out-glue ${GLUE} --hooks-stop ${SHIP_OPTIONS}
    DEPENDS ${MAKE_GLUE} ${LIFTED} ${NATIVE} ${SRC}/recomp_manual.c VERBATIM)

add_executable(tree_twin tree_twin.c ${GLUE} ${LIFTED} ${SHIP} ${NATIVE})
# src first, as in the game: the native files take its recomp_leaf.h, a lifted file the one beside it.
target_include_directories(tree_twin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src ${TWIN_GEN})
# As in forza/CMakeLists.txt with FORZA_LTCG.
target_compile_definitions(tree_twin PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(tree_twin PRIVATE /w /bigobj /MP4 /GL /GS-)
target_link_options(tree_twin PRIVATE /LTCG /INCREMENTAL:NO /LARGEADDRESSAWARE /DYNAMICBASE:NO /MAP /Brepro /STACK:67108864)
if(TWIN_CALLS)
    target_compile_definitions(tree_twin PRIVATE RECOMP_CALL_PROFILE)
endif()
if(TWIN_NATIVE)
    target_compile_definitions(tree_twin PRIVATE TWIN_NATIVE)
endif()
