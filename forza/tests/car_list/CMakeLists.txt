# Unit test of forza/src/car_list.c (more than 300 cars) against a small
# model of the title's functions (test_main.c). It needs neither
# the game nor lifted code.
#
#   cmake -S forza/tests/car_list -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# With -D CAR_LIST_GEN=<lifted tree> also the title's own functions which set
# the bits of the unlocked cars (bits_main.c), and the check of the lifted tree
# (forza/cmake/check_lift.cmake) on that tree and on spoiled copies of it.
cmake_minimum_required(VERSION 3.20)
project(forza_car_list_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)

add_executable(car_list_test test_main.c ${SRC}/car_list.c)
target_include_directories(car_list_test PRIVATE ${SRC}
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(car_list_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(car_list_test PRIVATE /W3)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(car_list_test PRIVATE /arch:SSE)
    endif()
endif()

enable_testing()
add_test(NAME car_list COMMAND car_list_test)
add_test(NAME car_list_five_sheets COMMAND car_list_test five)
add_test(NAME car_list_switched_off COMMAND car_list_test off)
set_tests_properties(car_list car_list_five_sheets PROPERTIES ENVIRONMENT "FZ_CAR_LIST=")
set_tests_properties(car_list_switched_off PROPERTIES ENVIRONMENT "FZ_CAR_LIST=0")

set(CAR_LIST_GEN "" CACHE PATH "Tree of lifted C (optional)")
if(CAR_LIST_GEN)
    if(NOT EXISTS "${CAR_LIST_GEN}/recomp_funcs.h")
        message(FATAL_ERROR "CAR_LIST_GEN must name a tree of lifted C (recomp_funcs.h not found)")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(MANUAL ${SRC}/recomp_manual.c)
    set(BITS_C ${CMAKE_CURRENT_BINARY_DIR}/bits_lifted.c)
    set(WRAPPERS_C ${CMAKE_CURRENT_BINARY_DIR}/bits_wrappers.c)
    file(GLOB _gen_chunks "${CAR_LIST_GEN}/recomp_*.c")
    add_custom_command(OUTPUT ${BITS_C} ${WRAPPERS_C}
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/gen_bits_test.py
                --gen ${CAR_LIST_GEN} --manual ${MANUAL} --out ${BITS_C} --wrappers ${WRAPPERS_C}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_bits_test.py ${MANUAL} ${_gen_chunks})
    add_executable(car_bits_test bits_main.c ${BITS_C} ${WRAPPERS_C})
    target_include_directories(car_bits_test PRIVATE ${SRC} ${CAR_LIST_GEN}
        ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
        ${XBOXRECOMP_DIR}/src/platform)
    target_compile_definitions(car_bits_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(car_bits_test PRIVATE /arch:SSE)
    endif()
    add_test(NAME car_bits COMMAND car_bits_test)
    add_test(NAME car_bits_without_wrappers COMMAND car_bits_test raw)

    set(CHECK ${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/check_lift.cmake)
    add_test(NAME check_lift COMMAND ${CMAKE_COMMAND} -D GEN=${CAR_LIST_GEN} -P ${CHECK})
    add_test(NAME check_lift_spoiled COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/check_lift_test.py
        --cmake ${CMAKE_COMMAND} --check ${CHECK} --gen ${CAR_LIST_GEN} --work ${CMAKE_CURRENT_BINARY_DIR}/spoiled)
endif()
