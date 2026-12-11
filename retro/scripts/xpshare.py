"""Files on an old Windows machine's shares over SMB1, without the host's SMB client.

Windows 10/11 ship without an SMB1 client; Windows XP speaks only SMB1. This
script talks SMB1 itself (pysmb, pure Python), so nothing on the host changes.

    xpshare.py --host H shares
    xpshare.py --host H ls SHARE [PATH]
    xpshare.py --host H get SHARE REMOTE LOCAL
    xpshare.py --host H put SHARE LOCAL REMOTE
    xpshare.py --host H putdir SHARE LOCALDIR REMOTEDIR   (skips files of equal size)
    xpshare.py --host H mkdir SHARE PATH

Credentials: guest by default; --cred FILE reads "user" and "password" lines
(key=value) from a file, so a password never appears on a command line.
Needs pysmb on PYTHONPATH.
"""
import argparse
import os
import socket
import sys

from nmb.NetBIOS import NetBIOS
from smb.SMBConnection import SMBConnection


def read_cred(path):
    user, password = "guest", ""
    if path:
        with open(path, encoding="utf-8") as f:
            for line in f:
                key, _, value = line.strip().partition("=")
                if key == "user":
                    user = value
                elif key == "password":
                    password = value
    return user, password


def connect(host, cred, timeout):
    nb = NetBIOS()
    try:
        names = nb.queryIPForName(host, timeout=timeout) or []
    finally:
        nb.close()
    remote = names[0] if names else host
    user, password = read_cred(cred)
    conn = SMBConnection(user, password, "probe", remote, use_ntlm_v2=False,
                         is_direct_tcp=False)
    if not conn.connect(host, 139, timeout=timeout):
        sys.exit("SMB login refused")
    return conn, remote


def remote_sizes(conn, share, path, timeout):
    """{name: size or None for a folder} of one remote folder; {} if it does not exist."""
    try:
        entries = conn.listPath(share, path, timeout=timeout)
    except Exception:
        return None
    return {f.filename.lower(): (None if f.isDirectory else f.file_size)
            for f in entries if f.filename not in (".", "..")}


def putdir(conn, share, local, remote, timeout):
    """Copy a local folder tree to the share; files of equal size are skipped."""
    sent = skipped = 0
    for root, dirs, files in os.walk(local):
        dirs.sort()
        rel = os.path.relpath(root, local)
        rdir = remote if rel == "." else remote + "/" + rel.replace(os.sep, "/")
        have = remote_sizes(conn, share, rdir, timeout)
        if have is None:
            conn.createDirectory(share, rdir, timeout=timeout)
            have = {}
        for name in sorted(files):
            lp = os.path.join(root, name)
            size = os.path.getsize(lp)
            if have.get(name.lower()) == size:
                skipped += 1
                continue
            with open(lp, "rb") as f:
                conn.storeFile(share, rdir + "/" + name, f, timeout=max(timeout, 600))
            sent += 1
            print(f"  {rdir}/{name} ({size} bytes)", flush=True)
    print(f"{sent} files sent, {skipped} unchanged")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", required=True, help="IP address of the machine")
    ap.add_argument("--cred", help="file with user=... and password=... lines")
    ap.add_argument("--timeout", type=int, default=10)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("shares")
    p = sub.add_parser("ls"); p.add_argument("share"); p.add_argument("path", nargs="?", default="/")
    p = sub.add_parser("get"); p.add_argument("share"); p.add_argument("remote"); p.add_argument("local")
    p = sub.add_parser("put"); p.add_argument("share"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("putdir"); p.add_argument("share"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("mkdir"); p.add_argument("share"); p.add_argument("path")
    a = ap.parse_args()

    socket.setdefaulttimeout(a.timeout)
    conn, remote = connect(a.host, a.cred, a.timeout)
    try:
        if a.cmd == "shares":
            print(f"server {remote}")
            for s in conn.listShares(timeout=a.timeout):
                print(f"  {s.name:<16} {s.comments}")
        elif a.cmd == "ls":
            for f in conn.listPath(a.share, a.path, timeout=a.timeout):
                if f.filename in (".", ".."):
                    continue
                kind = "<dir>" if f.isDirectory else f"{f.file_size:>12}"
                print(f"  {kind:>12}  {f.filename}")
        elif a.cmd == "get":
            with open(a.local, "wb") as f:
                conn.retrieveFile(a.share, a.remote, f, timeout=a.timeout)
            print(f"{a.share}:{a.remote} -> {a.local} ({os.path.getsize(a.local)} bytes)")
        elif a.cmd == "put":
            with open(a.local, "rb") as f:
                n = conn.storeFile(a.share, a.remote, f, timeout=max(a.timeout, 600))
            print(f"{a.local} -> {a.share}:{a.remote} ({n} bytes)")
        elif a.cmd == "putdir":
            putdir(conn, a.share, a.local, a.remote, a.timeout)
        elif a.cmd == "mkdir":
            conn.createDirectory(a.share, a.path, timeout=a.timeout)
            print(f"created {a.share}:{a.path}")
    finally:
        conn.close()


if __name__ == "__main__":
    main()
