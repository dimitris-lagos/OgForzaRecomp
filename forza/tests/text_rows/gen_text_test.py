"""
Write the C files of the test of the text rows (CMakeLists.txt here runs it):
the title's lifted functions from the drawing of a wrapped text down to the
glyph cache, and the measure of recomp_manual.c. Nothing of the game is written
into this folder: the tree is read at build time, the output goes to the build
directory.

    py -3 gen_text_test.py --gen <tree> --manual <recomp_manual.c> --out-lifted <a.c> --out-manual <b.c>
"""
import argparse
import os
import re
import sys

ROOTS = ("00279720", "00278B00", "00279220")
# Played by test_main.c: the draw of a row, the viewport, the request for a glyph, the wrapper; and what no case
# may reach (texts by number, the language, floating point errors).
PLAYED = ("002788E0", "00279310", "001D9100", "00282460", "00034180", "0026F964", "002FABDB", "002FDE44", "002FD95E",
          "002FDC02", "002FDDEF", "002FDE17")
FUNCTION = re.compile(r"^((?:#define RECOMP_REGS_[^\n]*\n)*)void sub_([0-9A-F]{8})(_gen)?\(void\)\s*?\n(\{.*?^\}\n)", re.S | re.M)
MANUAL = (r"^static uint32_t fz_glyph\(.*?^\}\n", r"^extern void sub_002788E0_gen\(void\);\nstatic int fz_measure_row\(.*?^\}\n",
          r"^extern void sub_0027FEB0\(void\);\nvoid sub_002788E0\(void\)\n.*?^\}\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    for name in ("--gen", "--manual", "--out-lifted", "--out-manual"):
        ap.add_argument(name, required=True)
    args = ap.parse_args()
    functions = {}
    for name in sorted(os.listdir(args.gen)):
        if re.fullmatch(r"recomp_\d+\.c", name):
            with open(os.path.join(args.gen, name), encoding="utf-8") as f:
                for m in FUNCTION.finditer(f.read()):
                    functions[m.group(2)] = m
    wanted, todo = [], list(ROOTS) + ["002788E0"]
    while todo:
        a = todo.pop(0)
        if a in wanted:
            continue
        if a not in functions:
            sys.exit("no sub_%s in %s" % (a, args.gen))
        wanted.append(a)
        todo += [c for c in re.findall(r"\bsub_([0-9A-F]{8})\b", functions[a].group(4)) if c not in PLAYED]
    # fz_measure_row knows the two loops by these; without them it would never run (slow, not wrong).
    for owner, back in (("00279720", "00279A03"), ("00278B00", "00278BAB")):
        if not re.search(r"PUSH32\(esp, 0x%su\);[^\n]*\bsub_002788E0\b" % back, functions[owner].group(4)):
            sys.exit("sub_%s in %s has no call of sub_002788E0 with the return address 0x%s" % (owner, args.gen, back))
    note = "/* Written by gen_text_test.py: do not commit. */"
    lifted = [note, "#define RECOMP_GENERATED_CODE", "#define RECOMP_REG_CACHE", '#include "recomp_funcs.h"', "#include <math.h>", ""]
    for a in wanted:
        m = functions[a]
        lifted += ["%svoid sub_%s%s(void)\n%s#undef RECOMP_REGS_STORE\n#undef RECOMP_REGS_LOAD\n" % (
            m.group(1), a, "_gen" if a == "002788E0" else "", m.group(4))]
    with open(args.manual, encoding="utf-8") as f:
        text = f.read()
    manual = [note, "#include <string.h>", '#include "recomp_types.h"', '#include "recomp_manual_memory.h"', "extern int hot_mode;",
              "#define FZ_HOT() hot_mode", "enum { FZ_HC_TEXT, FZ_HC_ROW };", "void fz_hot_check(int k, int same);", "#define sub_002788E0_gen sub_002788E0_counted", ""]
    for part in MANUAL:
        found = re.findall(part, text, re.S | re.M)
        if len(found) != 1:
            sys.exit("%d matches in %s, expected 1: %s" % (len(found), args.manual, part))
        manual += found
    for path, lines in ((args.out_lifted, lifted), (args.out_manual, manual)):
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines))


if __name__ == "__main__":
    main()
