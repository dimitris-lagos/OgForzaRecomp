# src/native/render_state.c against its lifted versions. The captures of
# tests/tree_replay do not draw, so the states are made up on a capture's memory:
# matrices, constants, the library's variables, room in the pushbuffer. What the
# functions call is noted and compared, or runs lifted.
#
#   cmake -S forza/tests/render_replay -B <build> -A Win32|x64 <the options of tests/tree_replay>
#   cmake --build <build> --config Release
#   ctest --test-dir <build> -C Release -V -R render
#
# Of two different NaNs the first operand's comes through an SSE operation, and the
# compiler turned some additions of the lifted product round. States with such NaNs
# are compared with a product that adds from the first term to the last (row_times_matrix, checked
# at the start); all others with the lifted code as it is.
cmake_minimum_required(VERSION 3.20)
project(forza_render_replay C)
enable_testing()
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

# x64: the callees and lifted callers that have no wrapper in the game.
set(REPLAY_ALSO 002F9026
    00025A80 0026DF2C 003B74D0 003B7800 003B7840 003B7880 003B78D0 003B7940 003B7980
    003B79C0 003B7A20 003B7A90 003B7B10 003B7B90 003B7BF0 003B7C40 003B7CA0 003B7D20
    003B7D70 003B7E80 003B7EF0 003B7F30 003B80D0 003B87F0 003B8880 003B8920 003B8990
    003B89C0 003B8A30 003B8AA0 003B8AC0 003B8AE0 003B8B00 003B8B30 003B8B60 003B8BE0
    003B8C30 003BB700 003BBDF0 003BD490 003BD6C0 003BD990 003C4420
    CACHE STRING "x64: functions without a wrapper that the tests follow")
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../tree_replay tree_replay)

add_executable(render_replay render_replay.c)
target_link_libraries(render_replay PRIVATE native)
set_property(SOURCE render_replay.c APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../tree_replay/tree_replay.c;${CMAKE_CURRENT_SOURCE_DIR}/../tree_replay/native_render_state.def")

file(GLOB _captures "${REPLAY_CAPTURES}/*.fzr")
if(NOT REPLAY_CAPTURES OR NOT _captures OR NOT REPLAY_XBE)
    message(FATAL_ERROR "REPLAY_CAPTURES needs .fzr files in it (${REPLAY_CAPTURES}) and REPLAY_XBE")
endif()
foreach(_capture ${_captures})             # one test each: they can run side by side (ctest -j)
    get_filename_component(_name ${_capture} NAME_WE)
    add_test(NAME render_${_name} COMMAND render_replay --xbe ${REPLAY_XBE} ${_capture})
endforeach()
list(GET _captures 0 _first)
add_test(NAME render_faults COMMAND render_replay --xbe ${REPLAY_XBE} --faults 1 ${_first})
