# Unit test of forza/src/pc_settings_menu.c ("PC Settings" in the title's menus)
# and title_value.h against a small model of the title's menu functions
# (test_main.c). It needs neither the game nor lifted code.
#
#   cmake -S forza/tests/pc_settings -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_pc_settings_test C)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
if(NOT EXISTS "${XBOXRECOMP_DIR}/src/video/settings_menu.h")
    message(FATAL_ERROR "XBOXRECOMP_DIR must name an xboxrecomp checkout with src/video/settings_menu.h")
endif()

# pc_settings_test_folded: guest addresses folded, as in the Windows XP program.
foreach(t pc_settings_test pc_settings_test_folded)
    add_executable(${t} test_main.c ${SRC}/pc_settings_menu.c ${SRC}/quit_menu.c ${SRC}/guest_range.c)
    target_include_directories(${t} PRIVATE ${SRC}
        ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
        ${XBOXRECOMP_DIR}/src/platform ${XBOXRECOMP_DIR}/src/video)
    target_compile_definitions(${t} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W3)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_compile_options(${t} PRIVATE /arch:SSE)
        endif()
    endif()
endforeach()
target_compile_definitions(pc_settings_test_folded PRIVATE RECOMP_ADDR_MASK=0x8FFFFFFFu)

enable_testing()
add_test(NAME pc_settings COMMAND pc_settings_test)
add_test(NAME pc_settings_folded COMMAND pc_settings_test_folded)
add_test(NAME pc_settings_switched_off COMMAND pc_settings_test off)
add_test(NAME pc_settings_without_quit_game COMMAND pc_settings_test noquit)
set_tests_properties(pc_settings pc_settings_folded PROPERTIES ENVIRONMENT "FZ_PC_SETTINGS=;FZ_QUIT_MENU=")
set_tests_properties(pc_settings_switched_off PROPERTIES ENVIRONMENT "FZ_PC_SETTINGS=0;FZ_QUIT_MENU=")
set_tests_properties(pc_settings_without_quit_game PROPERTIES ENVIRONMENT "FZ_PC_SETTINGS=;FZ_QUIT_MENU=0")
