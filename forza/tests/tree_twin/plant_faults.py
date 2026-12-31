"""
A copy of a lifted tree with places a wrong pass would have broken, each behind a switch.

  plant_faults.py --gen <tree> --out <new folder> <function>:<call or label>:<statement>...

The places are numbered from 1. Fault N leaves the statement out:
"{ g_twin_passed[N]++; g_twin_differs[N] += (a) != (b); if (g_twin_fault != N) { a = b; } }".
tree_twin.c has the variables, sets the fault with --fault N and prints how often a place was
passed, and how often with another value in it than the one the statement writes: a fault that
is not found counts only when leaving the statement out changed a value. With --fault 0 the copy does what
the tree does.

<function> is a guest address. <call or label> is what the line holds, for example the
return address "0x000B26C1u" of a call, or "goto loc_000B24FF". <statement> is the
assignment on that line, without its semicolon. Both together must fit exactly one place.
"""
import argparse
import os
import re
import shutil
import sys

DECLARE = "extern int g_twin_fault;\nextern uint32_t g_twin_passed[64], g_twin_differs[64];\n"


def plant(text, function, line_with, statement, number):
    """-> text with the one statement behind its switch"""
    if "void sub_" + function not in text:                       # a search with ^ takes a second a file
        return None
    start = re.search(r"^void sub_%s(?:_gen)?\(void\)\n\{\n" % function, text, re.M)
    if not start:
        return None
    end = text.index("\n}\n", start.end())
    body = text[start.end():end].split("\n")
    # after a brace or a semicolon only: behind an if without braces the switch would change the program
    place = re.compile(r"(^\s*|[;{}]\s*)(%s;)" % re.escape(statement))
    found = [(i, m) for i, line in enumerate(body) if line_with in line for m in place.finditer(line)]
    if len(found) != 1:
        raise SystemExit("plant_faults.py: %d places for %s:%s:%s" % (len(found), function, line_with, statement))
    i, m = found[0]
    left, _, right = statement.partition(" = ")
    body[i] = "%s{ g_twin_passed[%d]++; g_twin_differs[%d] += (%s) != (%s); if (g_twin_fault != %d) { %s } }%s" % (
        body[i][:m.start(2)], number, number, left, right, number, m.group(2), body[i][m.end(2):])
    return text[:start.end()] + "\n".join(body) + text[end:]


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True)
    ap.add_argument("--out", required=True, help="must not exist")
    ap.add_argument("places", nargs="+")
    args = ap.parse_args()
    if os.path.exists(args.out):
        raise SystemExit("plant_faults.py: %s exists" % args.out)
    if len(args.places) > 63:
        raise SystemExit("plant_faults.py: 63 places at most")
    files = sorted(n for n in os.listdir(args.gen) if re.fullmatch(r"recomp_\d+\.c", n))
    texts = {}
    for n in files:
        with open(os.path.join(args.gen, n), encoding="utf-8", newline="") as f:
            texts[n] = f.read()
        if "\r" in texts[n]:
            raise SystemExit("plant_faults.py: %s has CR line ends" % n)
    changed = set()
    for number, place in enumerate(args.places, 1):
        function, line_with, statement = place.split(":", 2)
        hits = []
        for n in files:
            new = plant(texts[n], function, line_with, statement, number)
            if new is not None:
                hits.append(n)
                texts[n] = new
        if len(hits) != 1:
            raise SystemExit("plant_faults.py: %s is in %d files" % (function, len(hits)))
        changed.add(hits[0])
        print("fault %d: %s, %s" % (number, hits[0], place))
    shutil.copytree(args.gen, args.out)
    for n in changed:
        head, include, rest = texts[n].partition('#include "recomp_funcs.h"\n')
        if not include:
            raise SystemExit("plant_faults.py: %s does not include recomp_funcs.h" % n)
        with open(os.path.join(args.out, n), "w", encoding="utf-8", newline="") as f:
            f.write(head + include + DECLARE + rest)
    return 0


if __name__ == "__main__":
    sys.exit(main())
