"""
Write the C files that join a lifted tree to the native functions of the replay
test (CMakeLists.txt here runs it). Nothing of the title is written into this
folder: the tree is read at build time, the output goes to the build directory.

  make_glue.py --gen <tree> --out-glue <a.c> [--manual <recomp_manual.c> --out-hot <b.c>] [--hooks-stop]
               [--raw-names <c.h>] [--also <address>...] [native C file...]
  make_glue.py --gen <tree> --out-glue <a.c> --manual <recomp_manual.c> --out-ship <b.c> [--hooks-stop] [native C file...]
  make_glue.py --gen <tree> --copy-to <folder> --also <address>...

glue.c: a function the tree has only as sub_X_gen, because the game has a wrapper
for it, gets its plain name back; a sub_X_gen the native code calls and the tree
does not have leads to the lifted sub_X; what was never lifted ends the sample.
hot_part.c: the marked part of recomp_manual.c, its functions named hot_X.
--hooks-stop: an entry hook of the game (sub_X_enter) calls replay_entry_hook
instead of doing nothing (tests/tree_twin).
--out-ship: the marked part and the entries of the native functions as the game
has them, native_select.h included, so that lifted callers reach what a build
reaches. Around each entry twin_enter and twin_leave (tests/tree_twin).
--raw-names: for x64, where the test writes no jump into the lifted code. c.h,
included before every lifted file, names the lifted body of a wrapped function
replay_raw_X. Its plain name then goes to replay_enter, sub_X_gen to
replay_fall_back, each with its place in the table replay_raws.
--also: functions that have no wrapper and are to be followed all the same.
--copy-to writes the files that define them, with that one line changed, to a
folder and prints their names.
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


def copy_changed(gen, folder, also):
    changed = {}
    for va in also:
        line = re.compile(r"^void sub_%s\(void\)(?=\s*\n\{)" % va, re.M)
        hits = 0
        for name in sorted(os.listdir(gen)):
            if not re.fullmatch(r"recomp_\w+\.c", name):
                continue
            text = changed.get(name) or read(os.path.join(gen, name))
            text, n = line.subn("void replay_raw_%s(void)" % va, text)
            hits += n
            if n:
                # the calls in this file keep the plain name, which glue.c has
                changed[name] = text if name in changed else "void replay_raw_%s(void);\n" % va + text
        if hits != 1:
            raise SystemExit("sub_%s is defined %d times in %s, expected once" % (va, hits, gen))
    os.makedirs(folder, exist_ok=True)
    for name, text in changed.items():
        path = os.path.join(folder, name)
        if not os.path.exists(path) or read(path) != text:
            write(path, text.rstrip("\n").split("\n"))
        print(name)


def ship_part(manual):
    """-> (C text, [address of each entry]): the routing of the game, each entry reported to tree_twin"""
    parts = []
    for first, last in (("BEGIN hot-equiv", "END hot-equiv"), ("BEGIN agent-managed:native-entries", "END agent-managed:native-entries")):
        found = re.findall(r"^/\* %s.*?^/\* %s \*/$" % (first, last), manual, re.S | re.M)
        if len(found) != 1:
            raise SystemExit("%d parts %s, expected 1" % (len(found), first))
        parts += found
    entries = []

    def entry(m):
        if m.group(1) not in entries:       # twice where the two branches of an #if each have it
            entries.append(m.group(1))
        k = entries.index(m.group(1))
        return ("static void ship_%s(void);\nvoid sub_%s(void) { twin_enter(%d); ship_%s(); twin_leave(%d); }\nstatic void ship_%s(void)%s"
                % (m.group(1), m.group(1), k, m.group(1), k, m.group(1), m.group(2)))
    text = re.sub(r"^void sub_([0-9A-F]{8})\(void\)(\s*\{)", entry, "\n".join(parts), flags=re.M)
    return text, entries


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="tree of lifted C")
    ap.add_argument("--manual", help="the game's recomp_manual.c, for --out-hot")
    ap.add_argument("--out-glue")
    ap.add_argument("--out-hot")
    ap.add_argument("--out-ship")
    ap.add_argument("--hooks-stop", action="store_true")
    ap.add_argument("--raw-names", help="header to write: the lifted bodies under names of their own (x64)")
    ap.add_argument("--also", action="append", default=[], help="address of a function without a wrapper to follow too")
    ap.add_argument("--copy-to", help="only write the changed files of --also there")
    ap.add_argument("native", nargs="*", help="the game's native C files")
    args = ap.parse_args()
    also = ["%08X" % int(x, 16) for x in args.also]
    if args.copy_to:
        return copy_changed(args.gen, args.copy_to, also)
    if not args.out_glue:
        ap.error("--out-glue is missing")
    if also and not args.raw_names:
        ap.error("--also needs --raw-names")
    if bool(args.manual) != bool(args.out_hot or args.out_ship) or (args.out_hot and args.out_ship):
        ap.error("--manual goes with one of --out-hot and --out-ship")

    defined, named = set(), set()
    for name in sorted(os.listdir(args.gen)):
        if re.fullmatch(r"recomp_\w+\.[ch]", name) and name != "recomp_leaf.h":
            text = read(os.path.join(args.gen, name))
            defined.update(DEFINED.findall(text))
            named.update(NAMED.findall(text))

    note = "/* Written by make_glue.py: do not commit. */"
    hot_functions = 0
    if args.out_ship:
        text, entries = ship_part(read(args.manual))
        missing = sorted("sub_%s_gen" % va for va in entries if "sub_%s_gen" % va not in defined)
        if missing:
            raise SystemExit("no lifted body in the tree: " + ", ".join(missing))
        externs = sorted(set(NAMED.findall(text)))
        write(args.out_ship, [note, "#include <intrin.h>", "#include <xmmintrin.h>", "#include <stdio.h>",
                              "#include <string.h>", '#include "recomp_types.h"', '#include "recomp_manual_memory.h"',
                              "#define FZ_HOT() 1", "void twin_enter(int entry);", "void twin_leave(int entry);", ""]
              + ["void %s(void);" % x for x in externs] + ["", text, "", "const uint32_t twin_entries[] = {"]
              + ["    0x%su," % va for va in entries] + ["};", "const int twin_entries_n = %d;" % len(entries)])
        named.update(externs)
        defined.update("sub_" + va for va in entries)
        hot_functions = len(entries)
    elif args.manual:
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
    gens = sorted(x for x in defined if x.endswith("_gen"))
    if args.raw_names:
        followed = sorted([x[4:12] for x in gens] + also)
        if len(set(followed)) != len(followed):
            raise SystemExit("--also names a function that has a wrapper")
        write(args.raw_names, [note] + ["#define %s replay_raw_%s" % (x, x[4:12]) for x in gens])
        out += ["void replay_enter(int raw);", "void replay_fall_back(int raw);"]
        out += ["void replay_raw_%s(void);" % va for va in followed]
        for k, va in enumerate(followed):
            if "sub_" + va in defined and va not in also:
                raise SystemExit("sub_%s and its _gen are both lifted" % va)
            out.append("void sub_%s(void) { replay_enter(%d); }" % (va, k))
            out.append("void sub_%s_gen(void) { replay_fall_back(%d); }" % (va, k))
        out += ["const struct { uint32_t va; void (*body)(void); } replay_raws[] = {"]
        out += ["    { 0x%su, replay_raw_%s }," % (va, va) for va in followed] + ["    { 0, 0 }", "};"]
        out.append("const int replay_raws_n = %d;" % len(followed))
        defined.update("sub_" + va for va in followed)
        defined.update("sub_" + va + "_gen" for va in followed)
        count["plain"] = len(followed)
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
    if not args.raw_names:
        out += [""] + ["void %s(void);" % x for x in gens]
        out += ["const struct { uint32_t va; void (*gen)(void); } replay_gens[] = {"]
        out += ["    { 0x%su, %s }," % (x[4:12], x) for x in gens] + ["    { 0, 0 }", "};"]
        out.append("const int replay_gens_n = %d;" % len(gens))
    write(args.out_glue, out)
    print("glue: %(plain)d wrapped functions lead to the lifted code, %(missing)d were never lifted, "
          "%(gen)d called back by native code, %(enter)d entry hooks" % count, "that end the run;" if args.hooks_stop else "left out;",
          hot_functions, "hot functions")


if __name__ == "__main__":
    main()
