"""
Write the C files of the test of the unlocked cars (CMakeLists.txt here runs it):
the title's lifted functions which set those bits, and the wrappers around them
as recomp_manual.c has them. Nothing of the game is written into this folder:
the lifted tree is read at build time, the output goes to the build directory.

    py -3 gen_bits_test.py --gen <tree> --manual <recomp_manual.c> --out <file.c> --wrappers <file.c>
"""
import argparse
import os
import re
import sys

# The loops over the database, the rewards, and what they read rows and records with. bits_main.c plays the rest.
LIFTED = ("00079010", "000784D0", "0007AD40", "0016A810", "0016AB40", "0016A980", "0016CF20", "0016B7F0")
WRAPPED = ("0016B0E0", "00058040")      # lifted as sub_X_gen, the wrapper is sub_X


def function(text, name):
    """The function `void name(void)` of a C file, or None."""
    m = re.search(r"^void %s\(void\)\s*?\n\{.*?^\}\n" % name, text, re.S | re.M)
    return m and m.group(0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="tree of lifted C")
    ap.add_argument("--manual", required=True, help="the game's recomp_manual.c")
    ap.add_argument("--out", required=True, help="C file to write: the lifted functions")
    ap.add_argument("--wrappers", required=True, help="C file to write: the wrappers, which are ordinary C")
    args = ap.parse_args()
    wanted = ["sub_" + a for a in LIFTED] + ["sub_%s_gen" % a for a in WRAPPED]
    found, head = {}, None
    for name in sorted(os.listdir(args.gen)):
        if not re.fullmatch(r"recomp_\d+\.c", name):
            continue
        with open(os.path.join(args.gen, name), encoding="utf-8") as f:
            text = f.read()
        for want in wanted:
            body = function(text, want)
            if body:
                # The register macros of a function stand between the function before it and itself.
                at = text.index(body)
                before = text.rfind("\n}\n", 0, at)
                macros = re.findall(r"^#define RECOMP_REGS_.*$", text[before if before >= 0 else 0:at], re.M)
                found[want] = "\n".join(macros) + "\n" + body + "#undef RECOMP_REGS_STORE\n#undef RECOMP_REGS_LOAD\n"
                if head is None:
                    start = text[:text.index("\nvoid sub_")]
                    head = [x for x in re.findall(r"^#(?:include|define) .*$", start, re.M) if "RECOMP_REGS_" not in x]
    missing = [w for w in wanted if w not in found]
    if missing:
        sys.exit("not in %s: %s" % (args.gen, " ".join(missing)))
    with open(args.manual, encoding="utf-8") as f:
        manual = f.read()
    wrappers = []
    for a in WRAPPED:
        body = function(manual, "sub_" + a)
        if not body:
            sys.exit("no wrapper sub_%s in %s" % (a, args.manual))
        wrappers.append(body.replace("void sub_%s(void)" % a, "void wrapper_%s(void)" % a, 1))
    calls = sorted(set(re.findall(r"\bsub_[0-9A-F]{8}(?:_gen)?\b", "".join(found.values()))))
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("/* Written by gen_bits_test.py from the lifted game: not to be passed on. */\n")
        f.write("\n".join(head) + "\n")
        f.write("".join("void %s(void);\n" % c for c in calls))
        f.write("\n".join(found[w] for w in wanted))
    with open(args.wrappers, "w", encoding="utf-8") as f:
        f.write('/* Written by gen_bits_test.py from recomp_manual.c. */\n#include "car_list.h"\n')
        f.write("".join("void sub_%s_gen(void);\n" % a for a in WRAPPED) + "\n" + "\n".join(wrappers))
    return 0


if __name__ == "__main__":
    sys.exit(main())
