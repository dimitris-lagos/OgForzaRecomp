"""
Write the C file of the leaf equivalence test (CMakeLists.txt here runs it).

For every RECOMP_LEAF declaration of the game's recomp_leaf.h it takes the
lifted function, and the lifted functions that one calls, from a generated tree
(the reference: the same passes as the game's build, host_sse, x87_locals and
reg_liveness), and writes beside them two callers of it. The callers are
written as the lifter writes a call and rewritten by the runtime's
tools/recomp/x87_locals.py with the header, so they run the inline C exactly as
the game's build puts it in place of the call: one caller keeps every register
in a local, the other none. test_main.c runs both on the same inputs and
compares what they leave.

Nothing of the game is written into this folder: the tree is read at build
time, and the output goes to the build directory.

    py -3 gen_leaf_test.py --gen <tree> --leaf <recomp_leaf.h> --runtime <xboxrecomp> --out <file.c>
"""

import argparse
import os
import re
import sys

GPR = ("eax", "ecx", "edx", "ebx", "esi", "edi")
XMM = tuple("xmm%d" % i for i in range(8))
FUNC = re.compile(r"^void (sub_[0-9A-F]{8})\(void\)\s*$")
CALLEE = re.compile(r"RECOMP_ABI_CALL\(0x[0-9A-F]{8}u, (sub_[0-9A-F]{8})\)|\b(sub_[0-9A-F]{8})\(\);")
CONST = re.compile(r"\b(?:MEMF|MEMD|MEM32|XMN_LOAD_SS|XMN_LOADU|XMN_LOAD)\((0x[0-9A-F]+)\)")
ARG_BYTES = {"stack:float": 4, "stack:u32": 4, "stack:double": 8, "st0": 0, "esp": 0}


def read_tree(gen):
    """name -> (lines of the function with its #define lines, file)"""
    found = {}
    for name in sorted(os.listdir(gen)):
        if not re.fullmatch(r"recomp_\d+\.c", name):
            continue
        with open(os.path.join(gen, name), encoding="utf-8") as f:
            lines = f.read().split("\n")
        i = 0
        while i < len(lines):
            m = FUNC.match(lines[i])
            if m and i + 1 < len(lines) and lines[i + 1] == "{":
                start = i
                while start > 0 and lines[start - 1].startswith("#define RECOMP_REGS_"):
                    start -= 1
                end = i + 1
                while lines[end] != "}":
                    end += 1
                found[m.group(1)] = lines[start:end + 1]
                i = end
            i += 1
    return found


def caller(addr, leaf, named):
    """A function that calls sub_<addr> as lifted code does, before x87_locals."""
    regs = (GPR + ("esp",)) if named else ("esp",)
    xmm = XMM if named else ()
    store = ["g_%s = r_%s" % (r, r) for r in regs] + ["XMN_TO_GLOBAL(g_%s, r_%s)" % (r, r) for r in xmm]
    load = ["r_%s = g_%s" % (r, r) for r in regs] + ["r_%s = XMN_FROM_GLOBAL(g_%s)" % (r, r) for r in xmm]
    name = "leaf_caller_%s_%s" % (addr, "named" if named else "global")
    lines = ["#define RECOMP_REGS_STORE() ((void)(%s))" % ", ".join(store),
             "#define RECOMP_REGS_LOAD() ((void)(%s))" % ", ".join(load),
             "void %s(void)" % name, "{",
             "    RECOMP_MEMBASE_DECL;",
             "    uint32_t %s;" % ", ".join("r_%s = g_%s" % (r, r) for r in regs)]
    lines += ["    __m128 r_%s = XMN_FROM_GLOBAL(g_%s);" % (r, r) for r in xmm]
    lines += ["    PUSH32(esp, 0x00001234u); { RECOMP_REGS_STORE(); "
              "RECOMP_ABI_CALL(0x%su, sub_%s); RECOMP_REGS_LOAD(); } /* call */" % (addr, addr),
              "    { RECOMP_REGS_STORE(); return; }", "}",
              "#undef RECOMP_REGS_STORE", "#undef RECOMP_REGS_LOAD"]
    return name, lines


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="the reference tree of lifted C")
    ap.add_argument("--leaf", required=True, help="the game's recomp_leaf.h")
    ap.add_argument("--runtime", required=True, help="the xboxrecomp checkout (tools/recomp)")
    ap.add_argument("--out", required=True, help="C file to write")
    ap.add_argument("--skip", default="", help="leaf addresses left out, ;- or ,-separated")
    args = ap.parse_args()
    sys.path.insert(0, os.path.abspath(args.runtime))
    from tools.recomp import x87_locals

    with open(args.leaf, encoding="utf-8") as f:
        header = f.read()
    leaves = x87_locals.read_leaves(header)
    dead, reads = {}, {}
    for m in re.finditer(r"RECOMP_LEAF ([0-9A-F]{8}) \([^)]*\) -> ([^*\n]*)", header):
        words = m.group(2).split()
        dead[m.group(1)] = word_list(words, "dead")
        reads[m.group(1)] = word_list(words, "reads")
    skip = {a.strip().upper() for a in re.split(r"[;,]", args.skip) if a.strip()}
    for a in sorted(skip & set(leaves)):
        print("leaf %s left out (--skip): not tested" % a)
    leaves = {a: v for a, v in leaves.items() if a not in skip}
    tree = read_tree(args.gen)

    # the lifted functions: each leaf and what it calls
    wanted, todo = [], ["sub_" + a for a in sorted(leaves)]
    while todo:
        name = todo.pop()
        if name in wanted:
            continue
        if name not in tree:
            sys.exit("%s is not in %s" % (name, args.gen))
        wanted.append(name)
        for a, b in CALLEE.findall("\n".join(tree[name])):
            todo.append(a or b)

    out = ["/* Written by gen_leaf_test.py from a lifted tree: do not commit. */",
           "#define RECOMP_GENERATED_CODE", "#define RECOMP_HOST_SSE", "#define RECOMP_X87_LOCALS",
           "#define RECOMP_REG_LIVENESS", "#define RECOMP_REG_CACHE",
           '#include "recomp_funcs.h"', "#include <math.h>",
           "/* paths a native leaf marks, counted by the test */",
           "extern unsigned leaf_cover[32];", "#define RECOMP_LEAF_COVER(n) ((void)leaf_cover[n]++)",
           '#include "recomp_leaf.h"',
           '#include "leaf_case.h"', ""]
    for name in sorted(wanted):
        out += tree[name] + ["#undef RECOMP_REGS_STORE", "#undef RECOMP_REGS_LOAD", ""]
    table = []
    for addr in sorted(leaves):
        kinds, result, popped, _ = leaves[addr]
        if any(k not in ARG_BYTES for k in kinds):
            sys.exit("%s: an argument kind the test does not know" % addr)
        names = []
        for named in (True, False):
            name, lines = caller(addr, leaves, named)
            new, changed = x87_locals.rewrite_function(lines[2:-2], leaves, "_STACK")
            if not changed or any("RECOMP_ABI_CALL" in line for line in new):
                sys.exit("%s: x87_locals left the call in place" % addr)
            out += lines[:2] + new + lines[-2:] + [""]
            names.append(name)
        consts, reach, seen = set(), ["sub_" + addr], set()
        while reach:
            n = reach.pop()
            if n in seen:
                continue
            seen.add(n)
            text = "\n".join(tree[n])
            consts |= {int(c, 16) for c in CONST.findall(text) if 0x10000 <= int(c, 16) < 0x1000000}
            reach += [a or b for a, b in CALLEE.findall(text)]
        mask = register_mask(addr, "dead", dead[addr], GPR + XMM)
        read_mask = register_mask(addr, "reads", reads[addr], GPR)
        out.append("static const uint32_t consts_%s[] = { %s0 };" % (
            addr, "".join("0x%08Xu, " % c for c in sorted(consts))))
        table.append('    { 0x%su, "%s", "%s", sub_%s, %s, %s, %d, %d, %d, %du, %du, consts_%s, %d },' % (
            addr, " ".join(kinds), result, addr, names[0], names[1],
            sum(ARG_BYTES[k] for k in kinds), popped,
            {"fp": LEAF_FP, "eax": LEAF_EAX, "none": LEAF_NONE, "edx:eax": LEAF_EDX_EAX}[result],
            mask, read_mask, addr, len(consts)))
    out += ["", "const LeafCase leaf_cases[] = {"] + table + ["};",
            "const int leaf_case_count = %d;" % len(table), ""]
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))
    print("%d leaves, %d lifted functions -> %s" % (len(table), len(wanted), args.out))


LEAF_NONE, LEAF_EAX, LEAF_FP, LEAF_EDX_EAX = range(4)


def word_list(words, key):
    """The words after a keyword of a RECOMP_LEAF line, up to the next one."""
    if key not in words:
        return []
    out = []
    for w in words[words.index(key) + 1:]:
        if w in ("ret", "sets", "dead", "reads"):
            break
        out.append(w)
    return out


def register_mask(addr, key, names, regs):
    mask = 0
    for r in names:
        if r not in regs:
            sys.exit("%s: %s %s is not a register" % (addr, key, r))
        mask |= 1 << regs.index(r)
    return mask

if __name__ == "__main__":
    main()
