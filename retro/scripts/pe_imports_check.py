#!/usr/bin/env python3
"""List the imports of a PE file that a target system's DLLs do not export.

    py -3 pe_imports_check.py --exe <file.exe|.dll> --dll-dir <folder> [--json <out.json>]

--dll-dir holds copies of the target system's DLLs (for example the system32
DLLs of a Windows XP installation). The PE file's import and delay-load import
tables are read (PE32 and PE32+); every imported DLL is looked up in that folder
(case-insensitively) and every name or ordinal it does not export is reported.
Forwarded exports count as present. API-set DLLs (api-ms-win-*, ext-ms-win-*)
are reported in their own group: Windows XP has none.

Exit code: 0 when everything is satisfied, 1 when anything is missing, 2 on a
usage or parse error. Standard library only.
"""

import argparse
import json
import os
import struct
import sys

API_SET_PREFIXES = ("api-ms-win-", "ext-ms-win-")
MAX_COUNT = 1 << 16          # sanity limit for table sizes read from a file


class PeError(Exception):
    pass


class Pe:
    """The headers of one PE image held in memory."""

    def __init__(self, data):
        self.data = data
        if len(data) < 64 or data[:2] != b"MZ":
            raise PeError("not a PE file (no MZ header)")
        pe_off = self.u32(0x3C)
        if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\0\0":
            raise PeError("not a PE file (no PE signature)")
        num_sections = self.u16(pe_off + 6)
        opt_size = self.u16(pe_off + 20)
        opt = pe_off + 24
        magic = self.u16(opt)
        if magic == 0x10B:
            self.pe32plus = False
            self.image_base = self.u32(opt + 28)
            dirs = opt + 96
        elif magic == 0x20B:
            self.pe32plus = True
            self.image_base = self.u64(opt + 24)
            dirs = opt + 112
        else:
            raise PeError("unsupported optional header magic 0x%04X" % magic)
        self.dirs = dirs
        self.sections = []
        sec = opt + opt_size
        for i in range(num_sections):
            s = sec + 40 * i
            if s + 40 > len(data):
                raise PeError("truncated section table")
            vsize, rva, raw_size, raw_ptr = struct.unpack_from("<IIII", data, s + 8)
            self.sections.append((rva, max(vsize, raw_size), raw_ptr, raw_size))

    def u16(self, off):
        return self._unpack("<H", off)

    def u32(self, off):
        return self._unpack("<I", off)

    def u64(self, off):
        return self._unpack("<Q", off)

    def _unpack(self, fmt, off):
        if off < 0 or off + struct.calcsize(fmt) > len(self.data):
            raise PeError("read past the end of the file at 0x%X" % off)
        return struct.unpack_from(fmt, self.data, off)[0]

    def directory(self, index):
        """(rva, size) of data directory `index`."""
        return self.u32(self.dirs + 8 * index), self.u32(self.dirs + 8 * index + 4)

    def offset(self, rva):
        """File offset of an RVA, or None when no section holds it."""
        for start, span, raw_ptr, raw_size in self.sections:
            if start <= rva < start + span and rva - start < raw_size:
                return raw_ptr + (rva - start)
        if self.sections and rva < self.sections[0][0]:
            return rva                       # inside the headers
        return None

    def string(self, rva, limit=512):
        off = self.offset(rva)
        if off is None:
            return None
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            return None
        return self.data[off:end].decode("ascii", errors="replace")

    def thunks(self, rva):
        """Entries of an import name table: ("name", str) or ("ordinal", int)."""
        size = 8 if self.pe32plus else 4
        flag = 1 << (size * 8 - 1)
        out = []
        off = self.offset(rva)
        while off is not None and len(out) < MAX_COUNT:
            val = self.u64(off) if self.pe32plus else self.u32(off)
            if val == 0:
                break
            if val & flag:
                out.append(("ordinal", val & 0xFFFF))
            else:
                name = self.string((val & 0x7FFFFFFF) + 2)
                out.append(("name", name if name is not None else "?(rva 0x%X)" % val))
            off += size
        return out

    def imports(self):
        """[(dll, [entries])] from the import table, then the delay-load table."""
        result = []
        rva, size = self.directory(1)
        if rva:
            off = self.offset(rva)
            while off is not None and len(result) < MAX_COUNT:
                oft, _, _, name_rva, ft = struct.unpack_from("<IIIII", self.data, off)
                if name_rva == 0:
                    break
                dll = self.string(name_rva) or "?"
                # the name table survives binding; the address table may not
                result.append((dll, self.thunks(oft or ft)))
                off += 20
        rva, size = self.directory(13)
        if rva:
            off = self.offset(rva)
            while off is not None and len(result) < MAX_COUNT:
                attrs, name_rva, _, _, int_rva = struct.unpack_from("<IIIII", self.data, off)
                if name_rva == 0:
                    break
                if not attrs & 1:            # old style: virtual addresses
                    name_rva = (name_rva - self.image_base) & 0xFFFFFFFF
                    int_rva = (int_rva - self.image_base) & 0xFFFFFFFF
                dll = self.string(name_rva) or "?"
                result.append((dll, self.thunks(int_rva)))
                off += 32
        return result

    def exports(self):
        """(set of names, set of ordinals) this image exports."""
        rva, size = self.directory(0)
        names, ordinals = set(), set()
        if not rva:
            return names, ordinals
        off = self.offset(rva)
        if off is None:
            raise PeError("export directory outside every section")
        base, n_funcs, n_names, funcs, name_tab = struct.unpack_from("<IIIII", self.data, off + 16)
        if n_funcs > MAX_COUNT or n_names > MAX_COUNT:
            raise PeError("implausible export counts (%u functions, %u names)" % (n_funcs, n_names))
        ftab = self.offset(funcs)
        for i in range(n_funcs if ftab is not None else 0):
            if self.u32(ftab + 4 * i):       # 0: an unused ordinal
                ordinals.add(base + i)
        tab = self.offset(name_tab)
        for i in range(n_names if tab is not None else 0):
            name = self.string(self.u32(tab + 4 * i))
            if name is not None:
                names.add(name)
        return names, ordinals


def is_api_set(dll):
    return dll.lower().startswith(API_SET_PREFIXES)


def find_dll(folder, dll):
    want = dll.lower()
    for fn in os.listdir(folder):
        if fn.lower() == want:
            return os.path.join(folder, fn)
    return None


def entry_text(kind, value):
    return "#%d" % value if kind == "ordinal" else value


def check(exe_path, dll_dir):
    """{dll: {"missing_dll": bool, "api_set": bool, "missing": [..]}} and the import count."""
    with open(exe_path, "rb") as f:
        pe = Pe(f.read())
    wanted = {}
    for dll, entries in pe.imports():
        wanted.setdefault(dll, []).extend(entries)
    results, total = {}, 0
    exports_cache = {}
    for dll in sorted(wanted, key=str.lower):
        entries = wanted[dll]
        total += len(entries)
        if is_api_set(dll):
            results[dll] = {"missing_dll": True, "api_set": True,
                            "missing": [entry_text(k, v) for k, v in entries]}
            continue
        path = find_dll(dll_dir, dll)
        if path is None:
            results[dll] = {"missing_dll": True, "api_set": False,
                            "missing": [entry_text(k, v) for k, v in entries]}
            continue
        key = path.lower()
        if key not in exports_cache:
            with open(path, "rb") as f:
                exports_cache[key] = Pe(f.read()).exports()
        names, ordinals = exports_cache[key]
        missing = [entry_text(k, v) for k, v in entries
                   if (k == "ordinal" and v not in ordinals) or (k == "name" and v not in names)]
        results[dll] = {"missing_dll": False, "api_set": False, "missing": missing}
    return results, total


def report(results, total, out=sys.stdout):
    n_missing = 0
    for dll, r in results.items():
        if r["api_set"]:
            continue
        if r["missing_dll"]:
            print("%s: missing DLL (%d imports)" % (dll, len(r["missing"])), file=out)
        for m in [] if r["missing_dll"] else r["missing"]:
            print("%s: missing %s" % (dll, m), file=out)
        n_missing += len(r["missing"])
    api = [d for d, r in results.items() if r["api_set"]]
    if api:
        print("API set (not on XP):", file=out)
        for dll in api:
            print("  %s (%d imports)" % (dll, len(results[dll]["missing"])), file=out)
            n_missing += len(results[dll]["missing"])
    print("%d DLLs, %d imports, %d missing" % (len(results), total, n_missing), file=out)
    return n_missing


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--exe", required=True, help="PE file whose imports are checked")
    ap.add_argument("--dll-dir", required=True, help="folder with the target system's DLLs")
    ap.add_argument("--json", help="also write the result as JSON to this file")
    args = ap.parse_args(argv)
    if not os.path.isfile(args.exe) or not os.path.isdir(args.dll_dir):
        print("error: --exe must be a file and --dll-dir a folder", file=sys.stderr)
        return 2
    try:
        results, total = check(args.exe, args.dll_dir)
    except (PeError, struct.error, OSError) as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 2
    n_missing = report(results, total)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(results, f, indent=2)
    return 1 if n_missing else 0


if __name__ == "__main__":
    sys.exit(main())
