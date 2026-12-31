"""
Write the C files that join a lifted tree to the native functions of the replay
test (CMakeLists.txt here runs it). Nothing of the title is written into this
folder: the tree is read at build time, the output goes to the build directory.

  make_glue.py --gen <tree> --out-glue <a.c> [--manual <recomp_manual.c> --out-hot <b.c>] [--hooks-stop] [native C file...]

glue.c: a function the tree has only as sub_X_gen, because the game has a wrapper
for it, gets its plain name back; a sub_X_gen the native code calls and the tree
does not have leads to the lifted sub_X; what was never lifted ends the sample.
hot_part.c: the marked part of recomp_manual.c, its functions named hot_X.
--hooks-stop: an entry hook of the game (sub_X_enter) calls replay_entry_hook
instead of doing nothing (tests/tree_twin).
"""
import argparse
import os
import re

DEFINED = re.compile(r"^void (sub_[0-9A-F]{8}(?:_gen)?)\(void\)\s*\n\{", re.M)
NAMED = re.compile(r"\bsub_[0-9A-F]{8}(?:_gen|_enter)?\b")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, lines):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="tree of lifted C")
    ap.add_argument("--manual", help="the game's recomp_manual.c, for --out-hot")
    ap.add_argument("--out-glue", required=True)
    ap.add_argument("--out-hot")
    ap.add_argument("--hooks-stop", action="store_true")
    ap.add_argument("native", nargs="*", help="the game's native C files")
    args = ap.parse_args()
    if bool(args.manual) != bool(args.out_hot):
        ap.error("--manual and --out-hot go together")

    defined, named = set(), set()
    for name in sorted(os.listdir(args.gen)):
        if re.fullmatch(r"recomp_\w+\.[ch]", name) and name != "recomp_leaf.h":
            text = read(os.path.join(args.gen, name))
            defined.update(DEFINED.findall(text))
            named.update(NAMED.findall(text))

    note = "/* Written by make_glue.py: do not commit. */"
    hot_functions = 0
    if args.manual:
        parts = re.findall(r"^/\* BEGIN hot-equiv.*?^/\* END hot-equiv \*/$", read(args.manual), re.S | re.M)
        if len(parts) != 1:
            raise SystemExit("%d hot-equiv parts in %s, expected 1" % (len(parts), args.manual))
        # only the definitions: a call of sub_X goes where a call of the title goes
        hot, hot_functions = re.subn(r"^void sub_([0-9A-F]{8})\(void\)(\s*\n\{)", r"void hot_\1(void)\2", parts[0], flags=re.M)
        externs = sorted(set(NAMED.findall(hot)))
        write(args.out_hot, [note, "#include <intrin.h>", "#include <xmmintrin.h>", "#include <stdio.h>",
                             "#include <string.h>", '#include "recomp_types.h"', '#include "recomp_manual_memory.h"',
                             "#define FZ_HOT() 1", ""] + ["void %s(void);" % x for x in externs] + ["", hot])
        named.update(externs)

    for path in args.native:
        named.update(NAMED.findall(read(path)))
    out = [note, '#include "recomp_types.h"', "void replay_call_lifted(uint32_t va);",
           "void replay_never_lifted(uint32_t va);", "void replay_entry_hook(uint32_t va);", ""]
    count = {"plain": 0, "gen": 0, "missing": 0, "enter": 0}
    for name in sorted(named - defined):
        va, suffix = name[4:12], name[12:]
        if suffix == "_enter":
            body, kind = "replay_entry_hook(0x%su);" % va if args.hooks_stop else "", "enter"
        elif suffix == "_gen":
            body, kind = "replay_call_lifted(0x%su);" % va, "gen"
        elif name + "_gen" in defined:
            out.append("void %s_gen(void);" % name)
            body, kind = "%s_gen();" % name, "plain"
        else:
            body, kind = "replay_never_lifted(0x%su);" % va, "missing"
        count[kind] += 1
        out.append("void %s(void) { %s }" % (name, body))
    gens = sorted(x for x in defined if x.endswith("_gen"))
    out += ["", "const struct { uint32_t va; void (*gen)(void); } replay_gens[] = {"]
    out += ["    { 0x%su, %s }," % (x[4:12], x) for x in gens] + ["    { 0, 0 }", "};"]
    out.append("const int replay_gens_n = %d;" % len(gens))
    write(args.out_glue, out)
    print("glue: %(plain)d wrapped functions lead to the lifted code, %(missing)d were never lifted, "
          "%(gen)d called back by native code, %(enter)d entry hooks" % count, "that end the run;" if args.hooks_stop else "left out;",
          hot_functions, "hot functions")


if __name__ == "__main__":
    main()
