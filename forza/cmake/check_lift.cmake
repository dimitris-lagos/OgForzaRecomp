# The wrappers of car_list.h know their caller by the return address which the
# lifted code pushes, and so do the two of the track menu in recomp_manual.c
# (more than 50 track signs). A lift without one of these calls would still build, and
# the game would write past its list or past the unlocked cars of a profile, or
# load a profile with cars it does not have, and save it; the track menu would
# take a sign that is not there and break the heap. So it does not build.
# Nor does it when a caller is written by hand in recomp_manual.c: the lifted
# one is then still there, as sub_X_gen, but may not be what runs.
#
#   cmake -D GEN=<lifted C> [-D STAMP=<file to write>] -P check_lift.cmake
cmake_minimum_required(VERSION 3.20)

# return address, function called (the same as in src/car_list.h, car_list.c and recomp_manual.c),
# name of the caller in the lift
set(CALLS
    000790C0 0016B0E0 00079010      # career: a bit for every car of the database
    000786F3 0016B0E0 000784D0      # new profile: the same for the arcade
    0007ADA2 00058040 0007AD40      # a reward is read: its car's bit is set next
    00044405 0027A960 00044340_gen  # the loader of carlist.xml; its wrapper runs it
    00366EDA 0021EBF0 00366E60      # the car viewer
    00057709 00179C40 00057680      # a profile is loaded: its garage
    00057BD9 00179C40 00057B30      # after a race: the garage again
    0036AB0B 00141DC0 0036AAD0      # the track menu makes its signs
    0036ABCE 00168A30 0036AAD0)     # and a row with one of them

file(GLOB chunks "${GEN}/recomp_*.c")
if(NOT chunks)
    message(FATAL_ERROR "no lifted C (recomp_*.c) in ${GEN}")
endif()
foreach(chunk IN LISTS chunks)
    file(READ "${chunk}" text)
    set(rest)
    while(CALLS)
        list(POP_FRONT CALLS from callee caller)
        string(FIND "${text}" "PUSH32(esp, 0x${from}u);" at)
        set(found FALSE)
        if(NOT at EQUAL -1)
            string(SUBSTRING "${text}" ${at} 1000 call)     # its line, cut below; the saved registers make it long
            string(REGEX REPLACE "\n.*" "" call "${call}")
            string(SUBSTRING "${text}" 0 ${at} before)
            string(FIND "${before}" "\nvoid sub_" start REVERSE)
            string(SUBSTRING "${before}" ${start} 40 start)
            if(call MATCHES "sub_${callee}[^_0-9A-F]" AND start MATCHES "^\nvoid sub_${caller}\\(")
                set(found TRUE)
            endif()
        endif()
        if(NOT found)
            list(APPEND rest ${from} ${callee} ${caller})
        endif()
    endwhile()
    set(CALLS ${rest})
    if(NOT CALLS)
        break()
    endif()
endforeach()
if(CALLS)
    set(missing)
    while(CALLS)
        list(POP_FRONT CALLS from callee caller)
        string(APPEND missing "\n  PUSH32(esp, 0x${from}u) before a call of sub_${callee}, in sub_${caller}")
    endwhile()
    message(FATAL_ERROR "The lifted code in ${GEN} lacks calls which src/car_list.h and src/recomp_manual.c rely on:${missing}\n"
        "With this lift a new or saved profile could be damaged, or the track menu break the heap. Lift the v1.0 default.xbe again with this "
        "project's src/recomp_manual.c, or adapt car_list.h, car_list.c, recomp_manual.c and cmake/check_lift.cmake to the change.")
endif()
if(STAMP)
    file(WRITE "${STAMP}" "")
endif()
