# Unit test of forza/src/quit_menu.c ("Quit Game" in the title's menus) against
# a small model of the title's menu functions (test_main.c). It needs neither
# the game nor lifted code.
#
#   cmake -S forza/tests/quit_menu -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_quit_menu_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)

# quit_menu_test_folded: guest addresses folded, as in the Windows XP program.
foreach(t quit_menu_test quit_menu_test_folded)
    add_executable(${t} test_main.c ${SRC}/quit_menu.c ${SRC}/guest_range.c)
    target_include_directories(${t} PRIVATE ${SRC}
        ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
        ${XBOXRECOMP_DIR}/src/platform)
    target_compile_definitions(${t} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W3)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_compile_options(${t} PRIVATE /arch:SSE)
        endif()
    endif()
endforeach()
target_compile_definitions(quit_menu_test_folded PRIVATE RECOMP_ADDR_MASK=0x8FFFFFFFu)

enable_testing()
add_test(NAME quit_menu COMMAND quit_menu_test)
add_test(NAME quit_menu_folded COMMAND quit_menu_test_folded)
add_test(NAME quit_menu_switched_off COMMAND quit_menu_test off)
set_tests_properties(quit_menu quit_menu_folded PROPERTIES ENVIRONMENT "FZ_QUIT_MENU=")
set_tests_properties(quit_menu_switched_off PROPERTIES ENVIRONMENT "FZ_QUIT_MENU=0")
