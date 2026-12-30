# Test of the size limit of the track objects (forza/src/track_cull.h). It needs
# neither the game nor a lifted tree.
#
#   cmake -S forza/tests/track_cull -B <build> [-A Win32]
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V
cmake_minimum_required(VERSION 3.20)
project(forza_track_cull_test C)
add_executable(track_cull_test test_main.c)
target_include_directories(track_cull_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_compile_options(track_cull_test PRIVATE /arch:SSE)
endif()
enable_testing()
add_test(NAME track_cull COMMAND track_cull_test)
