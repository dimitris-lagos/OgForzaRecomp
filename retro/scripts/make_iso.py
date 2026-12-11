"""Pack folders into an ISO 9660 + Joliet image (long names) for a VM's CD drive.

    make_iso.py --out data.iso --label FORZA DIR=TARGET [DIR=TARGET ...]

Each DIR is copied into the image under TARGET ("." for the root), keeping
the tree. Joliet holds the real names; ISO 9660 level 3 allows files over
2 GB is not needed here, every file is far below 4 GB. Needs pycdlib (MIT).
"""
import argparse
import os
import sys

import pycdlib


def iso_name(name, used):
    """An ISO 9660 level-1-ish identifier unique in its folder (Joliet keeps the real name)."""
    base, ext = os.path.splitext(name.upper())
    keep = lambda s: "".join(c if c.isalnum() or c == "_" else "_" for c in s)
    base, ext = keep(base)[:8] or "F", keep(ext[1:])[:3]
    cand, n = base, 0
    while (cand, ext) in used:
        n += 1
        tail = str(n)
        cand = base[: 8 - len(tail)] + tail
    used.add((cand, ext))
    return cand + ("." + ext if ext else "")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True)
    ap.add_argument("--label", default="DATA")
    ap.add_argument("trees", nargs="+", help="DIR=TARGET")
    a = ap.parse_args()

    iso = pycdlib.PyCdlib()
    iso.new(interchange_level=3, joliet=3, vol_ident=a.label[:32])
    made = {"": "/"}                  # joliet dir -> iso dir
    used = {"/": set()}
    files = 0
    for spec in a.trees:
        src, _, target = spec.partition("=")
        target = "" if target in ("", ".") else target.strip("/\\").replace("\\", "/")
        for part in [p for p in target.split("/") if p]:
            pass
        # create the target chain
        cur = ""
        for part in [p for p in target.split("/") if p]:
            nxt = cur + "/" + part
            if nxt not in made:
                parent = made[cur]
                ident = iso_name(part, used.setdefault(parent, set())).split(".")[0]
                made[nxt] = (parent.rstrip("/") + "/" + ident)
                iso.add_directory(made[nxt], joliet_path=nxt)
            cur = nxt
        for root, dirs, names in os.walk(src):
            dirs.sort()
            rel = os.path.relpath(root, src).replace("\\", "/")
            jdir = cur if rel == "." else cur + "/" + rel
            if jdir not in made:
                pj, _, leaf = jdir.rpartition("/")
                parent = made[pj]
                ident = iso_name(leaf, used.setdefault(parent, set())).split(".")[0]
                made[jdir] = parent.rstrip("/") + "/" + ident
                iso.add_directory(made[jdir], joliet_path=jdir)
            for n in sorted(names):
                p = os.path.join(root, n)
                ident = iso_name(n, used.setdefault(made[jdir], set()))
                iso.add_file(p, made[jdir].rstrip("/") + "/" + ident + ";1",
                             joliet_path=jdir + "/" + n)
                files += 1
    iso.write(a.out)
    iso.close()
    print(f"{a.out}: {files} files")


if __name__ == "__main__":
    sys.exit(main())
