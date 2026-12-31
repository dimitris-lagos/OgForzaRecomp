"""
Run two programs of tree_twin (CMakeLists.txt here) on the same captures and compare them.

  compare.py --a <exe> --b <exe> --xbe <default.xbe> --out <folder> [--steps N] [--jobs N]
             [--native [--plant A]] [--live eax,...] [--fault-a N] [--fault-b N] [--gen <tree> --runtime <xboxrecomp>] <capture.fzr>...

--a is the reference. Each step has to leave the same registers a caller may rely on, the
same kernel calls in the same order and the same memory. At the first difference both write
that page and the differing words are listed. What the calling convention calls dead and the
stack below esp are listed, not judged; --live names such registers that a caller does read.
--native: --b has the native functions (TWIN_NATIVE), --a the same tree without. A native
function may do without a lock and call directly what the title calls through a pointer, so
locks and pointers are listed, not judged; how often each entry ran is printed, none is a
failure. --plant A: a wrong bit after the native function A, which has to show.
--gen and --runtime: every call through a pointer has to go to a function that
tools.recomp.reg_liveness counts as reachable through one.
exit 0: equal; 1: a difference; 2: the comparison itself failed.
"""
import argparse
import concurrent.futures
import os
import struct
import subprocess
import sys

JUDGED = ("reg", "call", "page", "stopped", "returned")
WORDS_SHOWN = 24
LOCKS = ("115", "126", "132")            # RtlEnter-, RtlLeave-, RtlTryEnterCriticalSection, as tree_twin writes them


native_runs = []


def run(exe, args, capture, out, fault, extra=()):
    cmd = [exe, "--xbe", args.xbe, "--out", out, "--steps", str(args.steps), "--timeout", str(args.timeout)]
    cmd += ["--fault", str(fault)] if fault else []
    cmd += ["--plant", args.plant] if args.plant and exe == args.b else []
    p = subprocess.run(cmd + list(extra) + [capture], capture_output=True, text=True)
    if p.returncode not in (0, 3):
        raise RuntimeError("%s on %s: exit %d %s" % (exe, os.path.basename(capture), p.returncode, p.stderr.strip()))
    return p.returncode


def read(path):
    """-> (head lines, {step: {(kind, name): value}}, {"pointer": {va: count}, ...})"""
    head, steps, seen, ended = [], {}, {}, False
    with open(path) as f:
        for line in f:
            w = line.split()
            if w[0] == "step":
                n, kind = int(w[1]), w[2]
                s = steps.setdefault(n, {})
                if kind in ("stopped", "returned"):
                    key, value = (kind, ""), " ".join(w[3:])
                else:
                    key, value = (kind, w[3]), " ".join(w[4:])
                if key in s:
                    raise RuntimeError("%s: written twice: %s" % (path, line.strip()))
                s[key] = value
            elif w[0] in ("pointer", "called", "native"):
                seen.setdefault(w[0], {})[int(w[1], 16)] = int(w[2])
            elif w[0] in ("capture", "code"):
                head.append(line.strip())
            ended = w[0] == "end"
    if not ended:
        raise RuntimeError("%s is cut short" % path)
    return head, steps, seen


def without_locks(steps):
    """The kernel calls but for the locks, counted anew."""
    out, locks = {}, 0
    for n, s in steps.items():
        calls = 0
        out[n] = {}
        for (kind, name), value in s.items():
            if kind == "call":
                what = name.split("_")[1]
                if what in LOCKS:
                    locks += 1
                    continue
                calls += 1
                name = "%d_%s" % (calls, what)
            out[n][(kind, name)] = value
    return out, locks


def words(a, b, page):
    with open(a, "rb") as f, open(b, "rb") as g:
        x, y = struct.unpack("<1024I", f.read()), struct.unpack("<1024I", g.read())
    return [(int(page, 16) + 4 * i, p, q) for i, (p, q) in enumerate(zip(x, y)) if p != q]


def compare(args, capture):
    """-> (equal, lines of the report, functions reached through a pointer)"""
    name = os.path.splitext(os.path.basename(capture))[0]
    sides = [(s, exe, fault, os.path.join(args.out, "%s.%s.txt" % (name, s)))
             for s, exe, fault in (("a", args.a, args.fault_a), ("b", args.b, args.fault_b))]
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        list(pool.map(lambda x: run(x[1], args, capture, x[3], x[2]), sides))
    (head_a, a, seen_a), (head_b, b, seen_b) = read(sides[0][3]), read(sides[1][3])
    if head_a != head_b:
        raise RuntimeError("%s: not the same start: %s / %s" % (name, head_a, head_b))
    locks = None
    if args.native:
        (a, locks_a), (b, locks_b) = without_locks(a), without_locks(b)
        locks = "locks taken: a %d, b %d" % (locks_a, locks_b)
    live = {("other", r) for r in args.live.split(",") if r}
    lines, listed, equal = [], {}, True
    for n in sorted(set(a) | set(b)):
        x, y = a.get(n, {}), b.get(n, {})
        bad = []
        for key in list(x) + [k for k in y if k not in x]:
            if x.get(key) == y.get(key):
                continue
            if key[0] in JUDGED or key in live:
                bad.append(key)
            else:
                listed.setdefault(key[1] if key[0] == "other" else key[0], []).append(n)
        # the same calls in another order is one difference
        if [k for k in x if k[0] == "call"] != [k for k in y if k[0] == "call"] and not bad:
            bad.append(("call", "order"))
        if not bad:
            continue
        equal = False
        lines.append("  FIRST DIFFERENCE in step %d, %d in all" % (n, len(bad)))
        for key in bad[:WORDS_SHOWN]:
            lines.append("    %s %s: a %s, b %s" % (key + (x.get(key, "none"), y.get(key, "none"))))
        for page in [k[1] for k in bad if k[0] == "page"][:4]:
            files = []
            for s, exe, fault, _ in sides:
                files.append(os.path.join(args.out, "%s.%s.step%d.%s.bin" % (name, s, n, page)))
                run(exe, args, capture, os.path.join(args.out, "%s.%s.dump.txt" % (name, s)), fault,
                    ("--dump", "%d:%s:%s" % (n, page, files[-1])))
            different = words(files[0], files[1], page)
            lines.append("    page %s: %d words differ" % (page, len(different)))
            for va, p, q in different[:WORDS_SHOWN]:
                f, g = struct.unpack("<ff", struct.pack("<II", p, q))
                lines.append("      %08X: a %08X (%.9g), b %08X (%.9g)" % (va, p, f, q, g))
        break
    last = max(a)
    end = "all %d steps returned" % last if ("returned", "") in a[last] else \
        "step %d stopped: %s" % (last, a[last].get(("stopped", ""), "?"))
    calls = sum(k[0] == "call" for s in a.values() for k in s)
    pages = sum(k[0] == "page" for s in a.values() for k in s)
    lines.insert(0, "%s: %s; %s, %d kernel calls, %d pages" % (name, "equal" if equal else "DIFFERENT", end, calls, pages))
    for what, where in listed.items():
        lines.append("  dead, differs: %s in %d of %d steps" % (what, len(where), last))
    for s, seen in (("a", seen_a), ("b", seen_b)):
        lines += ["  %s" % line.strip() for line in open(sides[0 if s == "a" else 1][3]) if line.startswith("fault ")]
    if locks:
        ran = {v: n for v, n in seen_b.get("native", {}).items() if n}
        lines.append("  %s; %d native entries ran, %d calls" % (locks, len(ran), sum(ran.values())))
        native_runs.append(seen_b.get("native", {}))
    elif equal and seen_a.get("pointer") != seen_b.get("pointer"):
        equal = False
        lines.append("  the calls through pointers are not the same")
    return equal, lines, set(seen_a.get("pointer", {}))


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--a", required=True, help="program of the reference tree")
    ap.add_argument("--b", required=True)
    ap.add_argument("--xbe", required=True)
    ap.add_argument("--out", required=True, help="folder for the results")
    ap.add_argument("--steps", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=20)
    ap.add_argument("--jobs", type=int, default=3, help="captures at a time, two programs each")
    ap.add_argument("--native", action="store_true", help="--b has the native functions")
    ap.add_argument("--plant", help="with --native: address of the native function that gets a wrong bit")
    ap.add_argument("--live", default="", help="registers of the kind other to judge as well")
    ap.add_argument("--fault-a", type=int, default=0)
    ap.add_argument("--fault-b", type=int, default=0)
    ap.add_argument("--gen", help="a tree, for the check of the calls through pointers")
    ap.add_argument("--runtime", help="xboxrecomp checkout, for the same")
    ap.add_argument("captures", nargs="+")
    args = ap.parse_args()
    args.a, args.b = os.path.abspath(args.a), os.path.abspath(args.b)      # Windows starts no "x/y.exe"
    os.makedirs(args.out, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda c: compare(args, c), args.captures))
    ok, reached = True, set()
    for equal, lines, targets in results:
        ok &= equal
        reached |= targets
        print("\n".join(lines))
    if args.native:
        totals = {}
        for one in native_runs:
            for va, n in one.items():
                totals[va] = totals.get(va, 0) + n
        ran = sorted((v for v, n in totals.items() if n), key=lambda v: -totals[v])
        print("native entries: %d of %d ran: %s" % (len(ran), len(totals), ", ".join("%08X %d" % (v, totals[v]) for v in ran)))
        print("not entered from lifted code: %s" % ", ".join("%08X" % v for v in sorted(totals) if not totals[v]))
        ok &= bool(ran)
        if args.plant and not any("fault planted at" in x and not x.endswith(" 00000000") for _, lines, _ in results for x in lines):
            raise RuntimeError("no fault was planted: %s does not run in the last step, or writes nothing" % args.plant)
    print("%d functions reached through a pointer" % len([v for v in reached if v < 0xFE000000]))
    if args.gen:
        sys.path.insert(0, args.runtime)
        from tools.recomp.reg_liveness import address_taken, read_tree
        texts = {}
        for name in sorted(os.listdir(args.gen)):
            if name.startswith("recomp_") and name.endswith(".c") and name != "recomp_dispatch.c":
                with open(os.path.join(args.gen, name), encoding="utf-8") as f:
                    texts[name] = f.read().split("\n")
        names = set(read_tree(texts)[0])
        with open(args.xbe, "rb") as f:
            taken = {int(n[4:12], 16) for n in address_taken(f.read(), names)}
        unknown = sorted(v for v in reached if v < 0xFE000000 and v not in taken)
        ok &= not unknown
        print("not counted as reachable through a pointer: %s" % (", ".join("%08X" % v for v in unknown) or "none"))
    print("equal" if ok else "DIFFERENT")
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError) as e:
        print("compare.py: %s" % e, file=sys.stderr)
        sys.exit(2)
