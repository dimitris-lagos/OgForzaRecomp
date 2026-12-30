# Test of the address checks (forza/src/guest_range.c) with folded addresses, as
# in the Windows XP program. It needs neither the game nor a lifted tree.
#
#   cmake -S forza/tests/guest_range -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_guest_range_test C)
set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../xboxrecomp" CACHE PATH "xboxrecomp checkout")
add_executable(guest_range_test test_main.c ../../src/guest_range.c)
target_include_directories(guest_range_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src
    ${XBOXRECOMP_DIR}/templates/runtime ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/platform)
target_compile_definitions(guest_range_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    RECOMP_ADDR_MASK=0x8FFFFFFFu)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_options(guest_range_test PRIVATE /arch:SSE)
endif()
enable_testing()
add_test(NAME guest_range COMMAND guest_range_test)
