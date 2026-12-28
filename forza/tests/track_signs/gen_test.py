"""
Write the C files of the track_signs test (CMakeLists.txt here runs it): the
title's lifted functions and the wrappers of recomp_manual.c, with the script of
the car_list test. The output holds lifted code: build directory only.

    py -3 gen_test.py --gen <tree> --manual <recomp_manual.c> --out <file.c> --wrappers <file.c>
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "car_list"))
import gen_bits_test  # noqa: E402

# The menu: show, hide; room in the array, a sign's constructor and destructor; a row's picture is set, counted.
gen_bits_test.LIFTED = ("0036AAD0", "0036AA60", "00127B60", "001418A0", "0001A270", "00141840", "0007C8F0",
                        "0012B2B0", "001BFA10")
gen_bits_test.WRAPPED = ("00141DC0", "00168A30")


def main():
    result = gen_bits_test.main()
    if result:
        return result
    manual = open(sys.argv[sys.argv.index("--manual") + 1], encoding="utf-8").read()
    helper = re.search(r"^static uint32_t fz_guest_cdecl\(.*?^\}\n", manual, re.S | re.M)
    names = re.findall(r"^#define TRACK_MENU_.*$", manual, re.M)
    if not helper or len(names) != 2:
        sys.exit("no fz_guest_cdecl or TRACK_MENU_ in recomp_manual.c")
    path = sys.argv[sys.argv.index("--wrappers") + 1]
    text = open(path, encoding="utf-8").read()
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace('#include "car_list.h"\n', '#include "recomp_types.h"\nvoid sub_00127B60(void);\n'
                             + "\n".join(names) + "\n" + helper.group(0), 1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
