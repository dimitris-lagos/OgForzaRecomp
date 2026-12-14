cmake_minimum_required(VERSION 3.16)
project(gp_replay C)

# The interpreter under test comes from the runtime's source tree:
#   cmake -S forza/tools/gp_replay -B work/gp_replay -DXBOXRECOMP_SRC=xboxrecomp/src
# (forza/build.py --gp-recording does this.)
set(XBOXRECOMP_SRC "" CACHE PATH "xboxrecomp's src directory")
if(NOT XBOXRECOMP_SRC)
    message(FATAL_ERROR "set -DXBOXRECOMP_SRC=<xboxrecomp>/src")
endif()

# GP_COMPILED_SRC: a file written by --emit-c, run with --compiled;
# GP_COMPILED_FN: the function name it was written with (--emit-name).
set(GP_COMPILED_SRC "" CACHE FILEPATH "C written by gp_replay --emit-c")
set(GP_COMPILED_FN "dsp56k_compiled" CACHE STRING "its function name")

add_executable(gp_replay gp_replay.c gp_emit.c ${XBOXRECOMP_SRC}/apu/dsp56k.c)
target_include_directories(gp_replay PRIVATE ${XBOXRECOMP_SRC}/apu ${CMAKE_CURRENT_SOURCE_DIR})
if(GP_COMPILED_SRC)
    target_sources(gp_replay PRIVATE ${GP_COMPILED_SRC})
    target_compile_definitions(gp_replay PRIVATE GP_COMPILED_FN=${GP_COMPILED_FN})
endif()
target_link_libraries(gp_replay PRIVATE dbghelp winmm)
if(MSVC)
    # Optimised like the title's build, with a PDB for --profile.
    target_compile_options(gp_replay PRIVATE /O2 /Ob2 /W3 /Zi)
    target_compile_definitions(gp_replay PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_options(gp_replay PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()
