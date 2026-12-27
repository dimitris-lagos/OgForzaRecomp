"""
Test of forza/cmake/check_lift.cmake: a lifted tree passes, and a copy in which
one of the calls has gone, goes to another function, or stands in a function
which is written by hand does not.

    py -3 check_lift_test.py --cmake <cmake> --check <check_lift.cmake> --gen <tree> --work <folder to write>
"""
import argparse
import os
import re
import shutil
import subprocess
import sys


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    for name in ("--cmake", "--check", "--gen", "--work"):
        ap.add_argument(name, required=True)
    args = ap.parse_args()
    with open(args.check, encoding="utf-8") as f:
        calls = re.findall(r"^\s+([0-9A-F]{8}) ([0-9A-F]{8}) ([0-9A-F]{8}(?:_gen)?)\b", f.read(), re.M)
    if len(calls) != 7:
        sys.exit("seven calls expected in %s, %d found" % (args.check, len(calls)))
    # A small tree: the files which hold the calls.
    texts = {}
    for name in sorted(os.listdir(args.gen)):
        if re.fullmatch(r"recomp_\d+\.c", name):
            with open(os.path.join(args.gen, name), encoding="utf-8") as f:
                text = f.read()
            if any("PUSH32(esp, 0x%su)" % a in text for a, _, _ in calls):
                texts[name] = text

    def check(changed):
        shutil.rmtree(args.work, ignore_errors=True)
        os.makedirs(args.work)
        for name, text in changed.items():
            with open(os.path.join(args.work, name), "w", encoding="utf-8") as f:
                f.write(text)
        r = subprocess.run([args.cmake, "-D", "GEN=" + args.work.replace("\\", "/"), "-P", args.check],
                           capture_output=True, text=True)
        return r.returncode, r.stderr

    failures = 0

    def expect(what, changed, missing):
        nonlocal failures
        code, text = check(changed)
        ok = code == 0 if missing is None else code != 0 and "PUSH32(esp, 0x%su)" % missing in text
        failures += not ok
        print("%-60s %s" % (what, "ok" if ok else "WRONG (exit %d) %s" % (code, text)))

    expect("as lifted", texts, None)
    for a, callee, caller in calls:
        line = re.compile(r"PUSH32\(esp, 0x%su\);.*" % a)
        expect("%s: no such call" % a, {n: line.sub("", t) for n, t in texts.items()}, a)
        other = {n: line.sub(lambda m: m.group(0).replace("sub_" + callee, "sub_00012345"), t) for n, t in texts.items()}
        expect("%s: calls another function" % a, other, a)
        other = {n: line.sub(lambda m: m.group(0).replace("sub_" + callee, "sub_%s_gen" % callee), t)
                 for n, t in texts.items()}
        expect("%s: calls past the wrapper" % a, other, a)
        name = "\nvoid sub_%s(void)" % caller
        renamed = name.replace("_gen", "") if caller.endswith("_gen") else name.replace("(void)", "_gen(void)")
        other = {n: t.replace(name, renamed) for n, t in texts.items()}
        expect("%s: %s is written by hand" % (a, caller[:8]), other, a)
    code, text = check({})
    failures += code == 0
    print("%-60s %s" % ("an empty folder", "ok" if code else "WRONG"))
    shutil.rmtree(args.work, ignore_errors=True)
    print("%d failure(s)" % failures)
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())
