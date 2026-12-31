"""
Write the C file of the leaf equivalence test (CMakeLists.txt here runs it).

For every RECOMP_LEAF declaration of a leaf header it takes the lifted function,
and the lifted functions that one calls, from a generated tree (the reference:
the passes of the game's build up to x87_locals, that one without --leaf, and
before reg_liveness), and writes beside them the callers of it. The callers are
written as the lifter writes a call and rewritten by the runtime's
tools/recomp/x87_locals.py with the header, so they run the inline C exactly as
the game's build puts it in place of the call. Four callers for each leaf: one
keeps every register in a local, one all but eax, one all but edx, and one only
the stack pointer. test_main.c runs them on the same inputs and compares what
they leave.

A tree without host_sse gives the scalar mode: RecompXmm locals in the callers,
and a header without the leaves that need __m128.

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
CALLERS = (("all", ()), ("no_eax", ("eax",)), ("no_edx", ("edx",)), ("esp", GPR + XMM))
FUNC = re.compile(r"^void (sub_[0-9A-F]{8})\(void\)\s*$")
CALLEE = re.compile(r"RECOMP_ABI_CALL\(0x[0-9A-F]{8}u, (sub_[0-9A-F]{8})\)|\b(sub_[0-9A-F]{8})\(\);")
CONST = re.compile(r"\b(?:MEMF|MEMD|MEM32|XMN_LOAD_SS|XMN_MEM_SS|XMN_FCMP_MEM|XMN_LOADU|XMN_LOAD)\((0x[0-9A-F]+)\)")
ARG_BYTES = {"stack:float": 4, "stack:u32": 4, "stack:double": 8, "st0": 0, "esp": 0}
MACROS = ("RECOMP_HOST_SSE", "RECOMP_X87_LOCALS", "RECOMP_REG_CACHE")


def read_tree(gen):
    """name -> lines of the function with its #define lines, and the mode
    macros the files of the tree define (the same in every file that has code)"""
    found, macros = {}, set()
    for name in sorted(os.listdir(gen)):
        if not re.fullmatch(r"recomp_\d+\.c", name):
            continue
        with open(os.path.join(gen, name), encoding="utf-8") as f:
            text = f.read()
        macros |= {m for m in MACROS if "#define %s\n" % m in text}
        lines = text.split("\n")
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
    return found, macros


def caller(addr, kind, without, sse):
    """A function that calls sub_<addr> as lifted code does, before x87_locals."""
    regs = tuple(r for r in GPR if r not in without) + ("esp",)
    xmm = tuple(r for r in XMM if r not in without)
    to_global, from_global = (("XMN_TO_GLOBAL(g_%s, r_%s)", "r_%s = XMN_FROM_GLOBAL(g_%s)") if sse
                              else ("g_%s = r_%s", "r_%s = g_%s"))
    store = ["g_%s = r_%s" % (r, r) for r in regs] + [to_global % (r, r) for r in xmm]
    load = ["r_%s = g_%s" % (r, r) for r in regs] + [from_global % (r, r) for r in xmm]
    name = "leaf_caller_%s_%s" % (addr, kind)
    lines = ["#define RECOMP_REGS_STORE() ((void)(%s))" % ", ".join(store),
             "#define RECOMP_REGS_LOAD() ((void)(%s))" % ", ".join(load),
             "void %s(void)" % name, "{",
             "    RECOMP_MEMBASE_DECL;",
             "    uint32_t %s;" % ", ".join("r_%s = g_%s" % (r, r) for r in regs)]
    lines += ["    %s %s;" % ("__m128" if sse else "RecompXmm", from_global % (r, r)) for r in xmm]
    lines += ["    PUSH32(esp, 0x00001234u); { RECOMP_REGS_STORE(); "
              "RECOMP_ABI_CALL(0x%su, sub_%s); RECOMP_REGS_LOAD(); } /* call */" % (addr, addr),
              "    { RECOMP_REGS_STORE(); return; }", "}",
              "#undef RECOMP_REGS_STORE", "#undef RECOMP_REGS_LOAD"]
    return name, lines


def reach(tree, name):
    """The function and everything it calls, itself first."""
    order, todo = [], [name]
    while todo:
        n = todo.pop()
        if n in order:
            continue
        if n not in tree:
            sys.exit("%s, called from %s, is not in the tree" % (n, name))
        order.append(n)
        todo += [a or b for a, b in CALLEE.findall("\n".join(tree[n]))]
    return order


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--gen", required=True, help="the reference tree of lifted C")
    ap.add_argument("--leaf", required=True, help="the leaf header the callers get")
    ap.add_argument("--runtime", required=True, help="the xboxrecomp checkout (tools/recomp)")
    ap.add_argument("--out", required=True, help="C file to write")
    ap.add_argument("--skip", default="", help="leaf addresses left out, ;- or ,-separated")
    ap.add_argument("--dead", default="",
                    help="registers a leaf leaves alone beside those it declares, because no caller "
                         "reads them (status: the x87 status word): ADDR:reg+reg, ;- or ,-separated")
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
    for item in filter(None, re.split(r"[;,]", args.dead)):
        addr, regs = item.strip().split(":")
        if addr in leaves:
            print("leaf %s: %s not compared (--dead)" % (addr, regs))
            dead[addr] = dead[addr] + regs.split("+")
    skip = {a.strip().upper() for a in re.split(r"[;,]", args.skip) if a.strip()}
    for a in sorted(skip & set(leaves)):
        print("leaf %s left out (--skip): not tested" % a)
    leaves = {a: v for a, v in leaves.items() if a not in skip}

    tree, macros = read_tree(args.gen)
    sse = "RECOMP_HOST_SSE" in macros
    if not {"RECOMP_X87_LOCALS", "RECOMP_REG_CACHE"} <= macros:
        sys.exit("%s is not a --reg-cache tree after x87_locals" % args.gen)
    if os.path.exists(os.path.join(args.gen, "recomp_leaf.h")):
        sys.exit("%s has its leaf calls replaced (x87_locals --leaf): no reference" % args.gen)
    if not sse and "RECOMP_HOST_SSE" in header:
        sys.exit("a tree without host_sse needs a header without the SSE leaves")

    wanted = []
    for addr in sorted(leaves):
        found = reach(tree, "sub_" + addr)
        print("leaf %s: lifted function%s" % (addr, " and " + " ".join(found[1:]) if found[1:] else ""))
        wanted += [n for n in found if n not in wanted]

    out = ["/* Written by gen_leaf_test.py from a lifted tree: do not commit. */",
           "#define RECOMP_GENERATED_CODE"]
    out += ["#define " + m for m in MACROS if m in macros]
    out += ['#include "recomp_funcs.h"', "#include <math.h>",
            "/* paths a native leaf marks, counted by the test */",
            "extern unsigned leaf_cover[32];", "#define RECOMP_LEAF_COVER(n) ((void)leaf_cover[n]++)",
            '#include "%s"' % os.path.abspath(args.leaf).replace("\\", "/"),
            '#include "leaf_case.h"', ""]
    for name in sorted(wanted):
        out += tree[name] + ["#undef RECOMP_REGS_STORE", "#undef RECOMP_REGS_LOAD", ""]
    table = []
    for addr in sorted(leaves):
        kinds, result, popped, sets = leaves[addr]
        if any(k not in ARG_BYTES for k in kinds):
            sys.exit("%s: an argument kind the test does not know" % addr)
        names = []
        for kind, without in CALLERS:
            name, lines = caller(addr, kind, without, sse)
            new, changed = x87_locals.rewrite_function(lines[2:-2], leaves, "_STACK" if sse else "")
            if not changed or any("RECOMP_ABI_CALL" in line for line in new):
                sys.exit("%s: x87_locals left the call in place" % addr)
            out += lines[:2] + new + lines[-2:] + [""]
            names.append(name)
        consts = set()
        for n in reach(tree, "sub_" + addr):
            consts |= {int(c, 16) for c in CONST.findall("\n".join(tree[n]))
                       if 0x10000 <= int(c, 16) < 0x1000000}
        mask = register_mask(addr, "dead", dead[addr], GPR + XMM + ("status",))
        read_mask = register_mask(addr, "reads", reads[addr], GPR)
        float_mask = register_mask(addr, "sets", [r for r in sets if r in XMM], GPR + XMM)
        out.append("static const uint32_t consts_%s[] = { %s0 };" % (
            addr, "".join("0x%08Xu, " % c for c in sorted(consts))))
        table.append('    { 0x%su, "%s", "%s", sub_%s, { %s }, %d, %d, %d, %d, %du, %du, %du, consts_%s, %d },' % (
            addr, " ".join(kinds), result, addr, ", ".join(names),
            sum(ARG_BYTES[k] for k in kinds), popped,
            {"fp": LEAF_FP, "eax": LEAF_EAX, "none": LEAF_NONE, "edx:eax": LEAF_EDX_EAX}[result],
            kinds.count("st0"), mask, read_mask, float_mask, addr, len(consts)))
    out += ["", "const char *const leaf_caller_name[LEAF_CALLERS] = { %s };" % (
                ", ".join('"%s"' % k for k, _ in CALLERS)),
            "const LeafCase leaf_cases[] = {"] + table + ["};",
            "const int leaf_case_count = %d;" % len(table), ""]
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))
    print("%d leaves, %d lifted functions, %s -> %s" % (
        len(table), len(wanted), "host_sse" if sse else "scalar", args.out))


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
