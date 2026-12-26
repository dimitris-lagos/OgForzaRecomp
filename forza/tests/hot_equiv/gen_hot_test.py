"""
Write the C files of the hot function test (CMakeLists.txt here runs it): the
part of recomp_manual.c between its BEGIN/END hot-equiv marks and the lifted
functions it replaces, from a generated tree. Nothing of the game is written
into this folder: the tree is read at build time, the output goes to the build
directory.

    py -3 gen_hot_test.py --gen <tree> --manual <recomp_manual.c> --out-lifted <a.c> --out-manual <b.c>
"""
import argparse
import os
import re
import sys

# The rest of what these call is played by test_main.c.
LIFTED = ("sub_001D1650_gen", "sub_001FA140_gen", "sub_00207C30_gen", "sub_000AF920_gen",
          "sub_0021E790_gen", "sub_002788E0_gen", "sub_00054750", "sub_00075530", "sub_00278860",
          "sub_000DD220_gen", "sub_000DD290_gen", "sub_000DD320_gen", "sub_00250B60_gen", "sub_002515A0_gen",
          "sub_00243F30_gen", "sub_00243F70_gen", "sub_00244030_gen", "sub_00243E80_gen", "sub_002587B0_gen",
          "sub_00258A60_gen", "sub_000F20C0_gen", "sub_000FEAD0_gen", "sub_000F4300_gen",
          "sub_0005DCD0", "sub_0026DCE6", "sub_0026D9ED", "sub_0026DB9F", "sub_00025AC0", "sub_00053580",
          "sub_000F1BD0", "sub_000F57E0", "sub_000F9CF0", "sub_000F9E60", "sub_000F6030", "sub_000F3740",
          "sub_000A2D20", "sub_000F4270", "sub_000F4080", "sub_000F37C0", "sub_000F41C0", "sub_00100580")
FUNC = re.compile(r"^void (sub_[0-9A-F]{8})(?:_gen)?\(void\)\s*$")


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="tree of lifted C")
    ap.add_argument("--manual", required=True, help="the game's recomp_manual.c")
    ap.add_argument("--out-lifted", required=True, help="C file to write: the lifted functions")
    ap.add_argument("--out-manual", required=True, help="C file to write: the game's own")
    args = ap.parse_args()
    names = {n[:12]: n for n in LIFTED}   # a tree older than a wrapper has the plain name
    found = {}
    for name in sorted(os.listdir(args.gen)):
        if not re.fullmatch(r"recomp_\d+\.c", name):
            continue
        with open(os.path.join(args.gen, name), encoding="utf-8") as f:
            lines = f.read().split("\n")
        for i, line in enumerate(lines):
            m = FUNC.match(line)
            if m and m.group(1) in names and lines[i + 1] == "{":
                start = i
                while start and lines[start - 1].startswith("#define RECOMP_REGS_"):
                    start -= 1
                end = lines.index("}", i) + 1
                if start == i:   # it keeps the global registers: its #defines before and after belong to it
                    start = max(k for k in range(i) if lines[k].startswith("/* register cache off"))
                    while not lines[end].strip() or lines[end].startswith(("#undef", "#define")):
                        end += 1
                known = names[m.group(1)]
                found[known] = lines[start:i] + ["void %s(void)" % known] + lines[i + 1:end]
    missing = [n for n in LIFTED if n not in found]
    if missing:
        sys.exit("not in %s: %s" % (args.gen, " ".join(missing)))
    with open(args.manual, encoding="utf-8") as f:
        text = f.read()
    parts = re.findall(r"^/\* BEGIN hot-equiv.*?^/\* END hot-equiv \*/$", text, re.S | re.M)
    if len(parts) != 1:
        sys.exit("%d hot-equiv parts in %s, expected 1" % (len(parts), args.manual))
    note = "/* Written by gen_hot_test.py: do not commit. */"
    lifted = [note, "#define RECOMP_GENERATED_CODE", "#define RECOMP_REG_CACHE", '#include "recomp_funcs.h"', ""]
    for name in LIFTED:
        lifted += found[name] + ["#undef RECOMP_REGS_STORE", "#undef RECOMP_REGS_LOAD", ""]
    # as recomp_manual.c compiles it: without the marks of generated code
    manual = [note, "#include <intrin.h>", "#include <xmmintrin.h>", "#include <stdio.h>", "#include <string.h>", '#include "recomp_types.h"',
              '#include "recomp_manual_memory.h"', "extern int hot_mode;", "#define FZ_HOT() hot_mode", "",
              parts[0], ""]
    for path, lines in ((args.out_lifted, lifted), (args.out_manual, manual)):
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines))


if __name__ == "__main__":
    main()
