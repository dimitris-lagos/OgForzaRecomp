# Tests of forza/src/best_laps.c and best_laps_file.c (best laps of added
# courses). The first needs neither the game nor lifted code.
#
#   cmake -S forza/tests/best_laps -B <build> [-A Win32] [-D BEST_LAPS_GEN=<lifted tree>]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# With BEST_LAPS_GEN also the title's own functions around its boards, with the
# wrappers of recomp_manual.c and without them (lifted_main.c). With
# BEST_LAPS_SAVE=<folder> besides they start from the files Leaderboard<n> of a
# profile; the folder is only read, the test works on its own copies.
cmake_minimum_required(VERSION 3.20)
project(forza_best_laps_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
enable_testing()

function(laps_options target)
    target_include_directories(${target} PRIVATE ${SRC} ${BEST_LAPS_GEN}
        ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
        ${XBOXRECOMP_DIR}/src/kernel ${XBOXRECOMP_DIR}/src/platform)
    target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_compile_options(${target} PRIVATE /arch:SSE)
        endif()
    endif()
endfunction()

add_executable(best_laps_file_test file_main.c ${SRC}/best_laps_file.c)
laps_options(best_laps_file_test)
target_compile_definitions(best_laps_file_test PRIVATE BL_REALLOC=test_realloc)    # so that memory can run out
add_test(NAME best_laps_file COMMAND best_laps_file_test ${CMAKE_CURRENT_BINARY_DIR}/file)

set(BEST_LAPS_GEN "" CACHE PATH "Tree of lifted C (optional)")
set(BEST_LAPS_SAVE "" CACHE PATH "Folder of a saved profile, only read (optional)")
if(BEST_LAPS_GEN)
    if(NOT EXISTS "${BEST_LAPS_GEN}/recomp_funcs.h")
        message(FATAL_ERROR "BEST_LAPS_GEN must name a tree of lifted C (recomp_funcs.h not found)")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(MANUAL ${SRC}/recomp_manual.c)
    set(LIFTED_C ${CMAKE_CURRENT_BINARY_DIR}/laps_lifted.c)
    set(WRAPPERS_C ${CMAKE_CURRENT_BINARY_DIR}/laps_wrappers.c)
    file(GLOB _gen_chunks "${BEST_LAPS_GEN}/recomp_*.c")
    add_custom_command(OUTPUT ${LIFTED_C} ${WRAPPERS_C}
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_laps_test.py
                --gen ${BEST_LAPS_GEN} --manual ${MANUAL} --out ${LIFTED_C} --wrappers ${WRAPPERS_C}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_laps_test.py ${MANUAL} ${_gen_chunks})
    add_executable(best_laps_lifted_test lifted_main.c ${SRC}/best_laps.c ${SRC}/best_laps_file.c ${LIFTED_C} ${WRAPPERS_C})
    laps_options(best_laps_lifted_test)
    if(MSVC)
        set_source_files_properties(${LIFTED_C} PROPERTIES COMPILE_OPTIONS /wd4102)    # labels of the lift
    endif()
    add_test(NAME best_laps_lifted COMMAND best_laps_lifted_test ${CMAKE_CURRENT_BINARY_DIR}/lifted)
    if(BEST_LAPS_SAVE)
        add_test(NAME best_laps_of_a_save COMMAND best_laps_lifted_test ${CMAKE_CURRENT_BINARY_DIR}/save ${BEST_LAPS_SAVE})
    endif()
endif()
