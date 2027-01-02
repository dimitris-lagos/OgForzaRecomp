# Test of the cars drawn as Gran Turismo 4 does (forza/src/gt4_cars.c), with a
# made-up car and functions of the title that only write down how they are
# called. It needs neither the game nor a lifted tree.
#
#   cmake -S forza/tests/gt4_cars -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_gt4_cars_test C)
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
add_executable(gt4_cars_test test_main.c ../../src/gt4_cars.c)
target_include_directories(gt4_cars_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/kernel ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(gt4_cars_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(gt4_cars_test PRIVATE /W3)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(gt4_cars_test PRIVATE /arch:SSE)
    endif()
endif()
enable_testing()
add_test(NAME gt4_cars COMMAND gt4_cars_test)
