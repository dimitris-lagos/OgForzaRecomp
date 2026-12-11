"""Screenshots and keys for a QEMU VM through its QMP socket.

    xpvm_qmp.py --port 4444 shot OUT.png
    xpvm_qmp.py --port 4444 keys ret | "tab tab ret" | text:"hello"
    xpvm_qmp.py --port 4444 cd FILE.iso   (put an ISO in the CD drive, e.g. from make_iso.py)
    xpvm_qmp.py --port 4444 quit

`keys` takes QEMU key names (ret, tab, f8, esc, spc, down, up, alt-f4 ...),
separated by spaces, each pressed and released in turn; "text:..." types
the characters of a string. `shot` saves the screen as PNG.
"""
import argparse
import json
import os
import socket
import time


class Qmp:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=30)
        self.f = self.s.makefile("rwb")
        self._read()                                 # greeting
        self.cmd("qmp_capabilities")

    def _read(self):
        while True:
            msg = json.loads(self.f.readline())
            if "event" not in msg:
                return msg

    def cmd(self, name, **args):
        self.f.write(json.dumps({"execute": name, "arguments": args}).encode() + b"\n")
        self.f.flush()
        r = self._read()
        if "error" in r:
            raise SystemExit(f"{name}: {r['error']}")
        return r.get("return")


CHARS = {" ": "spc", "\\": "backslash", ".": "dot", ",": "comma", "-": "minus",
         ":": "shift-semicolon", "/": "slash", "_": "shift-minus",
         "\"": "shift-apostrophe", "%": "shift-5", "'": "apostrophe"}


def key_list(spec):
    if spec.startswith("text:"):
        out = []
        for c in spec[5:]:
            if c in CHARS:
                out.append(CHARS[c])
            elif c.isupper():
                out.append("shift-" + c.lower())
            else:
                out.append(c)
        return out
    return spec.split()


def send(q, combo):
    keys = [{"type": "qcode", "data": k} for k in combo.split("-")]
    q.cmd("send-key", keys=keys)
    time.sleep(0.15)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, required=True)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("shot"); p.add_argument("out")
    p = sub.add_parser("keys"); p.add_argument("spec")
    p = sub.add_parser("cd"); p.add_argument("iso")
    p.add_argument("--device", default="ide1-cd0")
    sub.add_parser("quit")
    a = ap.parse_args()
    q = Qmp(a.port)
    if a.cmd == "shot":
        out = os.path.abspath(a.out)
        q.cmd("screendump", filename=out, format="png")
        print(out)
    elif a.cmd == "keys":
        for k in key_list(a.spec):
            send(q, k)
    elif a.cmd == "cd":
        q.cmd("blockdev-change-medium", device=a.device,
              filename=os.path.abspath(a.iso), format="raw", force=True)
    elif a.cmd == "quit":
        q.cmd("quit")


if __name__ == "__main__":
    main()
