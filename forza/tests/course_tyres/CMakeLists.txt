# Test of the tyres for dirt and snow courses (forza/src/course_tyres.c), with a
# made-up surface table and course folder. It needs neither the game nor a
# lifted tree.
#
#   cmake -S forza/tests/course_tyres -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
#
# ground_capture.py beside this file makes captures of a race (tests/tree_replay)
# with such ground under the cars: there the lifted and the native physics are
# compared on it.
cmake_minimum_required(VERSION 3.20)
project(forza_course_tyres_test C)
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
add_executable(course_tyres_test test_main.c ../../src/course_tyres.c)
target_include_directories(course_tyres_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/kernel ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(course_tyres_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(course_tyres_test PRIVATE /W3)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options(course_tyres_test PRIVATE /arch:SSE)
    endif()
endif()
enable_testing()
add_test(NAME course_tyres COMMAND course_tyres_test)
add_test(NAME course_tyres_switched_off COMMAND course_tyres_test off)
set_tests_properties(course_tyres PROPERTIES ENVIRONMENT "FZ_COURSE_TYRES=")
set_tests_properties(course_tyres_switched_off PROPERTIES ENVIRONMENT "FZ_COURSE_TYRES=0")
