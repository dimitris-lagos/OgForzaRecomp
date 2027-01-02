"""
Write the C files of the test of the best laps (CMakeLists.txt here runs it):
the title's lifted functions around its boards, and the wrappers as
recomp_manual.c has them. Nothing of the game is written into this folder: the
lifted tree is read at build time, the output goes to the build directory. The
tree may be older than the wrappers: a function that they wrap is then still
called sub_X there.

    py -3 gen_laps_test.py --gen <tree> --manual <recomp_manual.c> --out <file.c> --wrappers <file.c>
"""
import argparse
import os
import re
import sys

WRAPPED = ("0032E1A0", "0009A7A0", "0009AA60", "000A2340")
# What these call and lifted_main.c does not play.
LIFTED = ("000A2040", "00099CF0", "00099CD0", "0009A6F0", "0009A740", "0009A3D0", "0009A4A0", "0009A300", "0009A580", "0009AA30", "0009B930", "0009AE90",
          "00072110", "0007B0A0", "0007B1C0", "00275360", "002753B0", "002753E0", "00275540", "00275B00", "00275B70",
          "00275C00", "002754D0", "002FA5AD", "002F94A5", "0001D0D0")
FUNCTION = r"^void %s\(void\)\s*?\n\{.*?^\}\r?\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="tree of lifted C")
    ap.add_argument("--manual", required=True, help="the game's recomp_manual.c")
    ap.add_argument("--out", required=True, help="C file to write: the lifted functions")
    ap.add_argument("--wrappers", required=True, help="C file to write: the wrappers, which are ordinary C")
    args = ap.parse_args()
    found, head = {}, None
    for name in sorted(os.listdir(args.gen)):
        if not re.fullmatch(r"recomp_\d+\.c", name):
            continue
        with open(os.path.join(args.gen, name), encoding="utf-8") as f:
            text = f.read()
        for a in WRAPPED + LIFTED:
            m = re.search(FUNCTION % ("sub_%s(?:_gen)?" % a), text, re.S | re.M)
            if not m:
                continue
            # The register macros of a function stand between the function before it and itself.
            before = text.rfind("\n}\n", 0, m.start())
            macros = re.findall(r"^#define RECOMP_REGS_.*$", text[max(before, 0):m.start()], re.M)
            body = m.group(0)
            if a in WRAPPED:
                body = re.sub(r"^void sub_\w+\(", "void sub_%s_gen(" % a, body, count=1)
            found[a] = "\n".join(macros) + "\n" + body + "#undef RECOMP_REGS_STORE\n#undef RECOMP_REGS_LOAD\n"
            if head is None:
                start = text[:text.index("\nvoid sub_")]
                head = [x for x in re.findall(r"^#(?:include|define) .*$", start, re.M) if "RECOMP_REGS_" not in x]
    missing = [a for a in WRAPPED + LIFTED if a not in found]
    if missing:
        sys.exit("not in %s: %s" % (args.gen, " ".join(missing)))
    with open(args.manual, encoding="utf-8") as f:
        manual = f.read()
    wrappers = []
    for a in WRAPPED:
        m = re.search(r"^void sub_%s\(void\)(?: \{[^\n]*\}\n|\n\{.*?^\}\n)" % a, manual, re.S | re.M)
        if not m:
            sys.exit("no wrapper sub_%s in %s" % (a, args.manual))
        wrappers.append(m.group(0).replace("void sub_%s(void)" % a, "void wrapper_%s(void)" % a, 1))
    calls = sorted(set(re.findall(r"\bsub_[0-9A-F]{8}(?:_gen)?\b", "".join(found.values()))))
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("/* Written by gen_laps_test.py from the lifted game: not to be passed on. */\n")
        f.write("\n".join(head) + "\n" + "".join("void %s(void);\n" % c for c in calls))
        f.write("\n".join(found[a] for a in WRAPPED + LIFTED))
    with open(args.wrappers, "w", encoding="utf-8") as f:
        f.write('/* Written by gen_laps_test.py from recomp_manual.c. */\n#include "recomp_types.h"\n#include "best_laps.h"\n')
        f.write("".join("void sub_%s_gen(void);\n" % a for a in WRAPPED) + "\n" + "\n".join(wrappers))
    return 0


if __name__ == "__main__":
    sys.exit(main())
