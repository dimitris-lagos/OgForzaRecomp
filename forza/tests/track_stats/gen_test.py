"""
Write the C files of the track_stats test (CMakeLists.txt here runs it): the
title's lifted functions and the wrapper of recomp_manual.c, with the script of
the car_list test. The output holds lifted code: build directory only.

    py -3 gen_test.py --gen <tree> --manual <recomp_manual.c> --out <file.c> --wrappers <file.c>
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "car_list"))
import gen_bits_test  # noqa: E402

# Constructor, Save, FindTrack; the matrix file: read, find; the matrices: resize, one column, copy.
gen_bits_test.LIFTED = ("00253710", "002544B0", "00253280", "00249FD0", "00249EB0",
                        "00246B80", "00245AE0", "00243AE0", "002439F0", "00253610", "002436A0")
gen_bits_test.WRAPPED = ("00253880",)


def main():
    result = gen_bits_test.main()
    if result:
        return result
    manual = open(sys.argv[sys.argv.index("--manual") + 1], encoding="utf-8").read()
    helper = re.search(r"^static uint32_t fz_guest_cdecl\(.*?^\}\n", manual, re.S | re.M)
    if not helper:
        sys.exit("no fz_guest_cdecl in recomp_manual.c")
    path = sys.argv[sys.argv.index("--wrappers") + 1]
    text = open(path, encoding="utf-8").read()
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace('#include "car_list.h"\n', '#include "recomp_types.h"\n'
                             "void sub_000594D0(void);\nvoid sub_00059560(void);\n" + helper.group(0), 1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
