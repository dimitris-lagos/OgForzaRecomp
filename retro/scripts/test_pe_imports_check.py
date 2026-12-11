"""Tests for pe_imports_check.py against this PC's own Windows binaries.

A binary checked against its own system folder must have nothing missing;
the same binary against a folder where one DLL is replaced by another must
report that DLL's imports missing; an empty folder must report every DLL
missing. Skipped when the Windows binaries are absent (not Windows).
"""
import io
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pe_imports_check as pic  # noqa: E402

WIN = os.environ.get("SystemRoot", r"C:\Windows")
# comctl32 v6 lives in WinSxS (selected by the program's manifest); the copy in
# system32 is v5.8 and lacks v6 exports such as TaskDialogIndirect.
SXS = {"comctl32.dll"}
CASES = [(os.path.join(WIN, "SysWOW64", "notepad.exe"), os.path.join(WIN, "SysWOW64")),
         (os.path.join(WIN, "System32", "notepad.exe"), os.path.join(WIN, "System32"))]


def run(exe, folder):
    out = io.StringIO()
    results, total = pic.check(exe, folder)
    missing = pic.report(results, total, out)
    return results, total, missing, out.getvalue()


class RealBinaries(unittest.TestCase):
    def setUp(self):
        self.cases = [c for c in CASES if os.path.isfile(c[0])]
        if not self.cases:
            self.skipTest("no Windows binaries here")

    def test_own_system_has_everything(self):
        for exe, folder in self.cases:
            results, total, missing, text = run(exe, folder)
            self.assertGreater(total, 10, exe)
            plain = {d: r for d, r in results.items()
                     if not r["api_set"] and d.lower() not in SXS}
            self.assertTrue(plain, exe)
            self.assertEqual([d for d, r in plain.items() if r["missing"]], [], text)

    def test_exports_are_plausible(self):
        for _, folder in self.cases:
            with open(os.path.join(folder, "kernel32.dll"), "rb") as f:
                names, ordinals = pic.Pe(f.read()).exports()
            self.assertIn("CreateFileW", names)
            self.assertIn("GetTickCount", names)
            self.assertLess(len(ordinals), 5000)
            self.assertGreater(len(names), 500)

    def test_replaced_dll_reports_its_imports(self):
        exe, folder = self.cases[0]
        results, _, _, _ = run(exe, folder)
        victim = next(d for d, r in results.items()
                      if not r["api_set"]
                      and d.lower() not in ("kernel32.dll", "ntdll.dll") and d.lower() not in SXS)
        with tempfile.TemporaryDirectory() as tmp:
            for dll in results:
                src = pic.find_dll(folder, dll)
                if src and dll != victim:
                    shutil.copy(src, os.path.join(tmp, dll))
            # the victim's name now holds kernel32's exports: its imports go missing
            shutil.copy(os.path.join(folder, "kernel32.dll"), os.path.join(tmp, victim))
            results2, _, missing, text = run(exe, tmp)
        self.assertFalse(results2[victim]["missing_dll"])
        self.assertTrue(results2[victim]["missing"], text)
        others = [d for d, r in results2.items()
                  if d != victim and not r["api_set"] and r["missing"] and d.lower() not in SXS]
        self.assertEqual(others, [], text)
        self.assertGreater(missing, 0)

    def test_empty_folder_and_exit_codes(self):
        exe, folder = self.cases[0]
        with tempfile.TemporaryDirectory() as tmp:
            results, total, missing, _ = run(exe, tmp)
            self.assertTrue(all(r["missing_dll"] for r in results.values()))
            self.assertEqual(missing, total)
            self.assertEqual(pic.main(["--exe", exe, "--dll-dir", tmp,
                                       "--json", os.path.join(tmp, "r.json")]), 1)
            self.assertTrue(os.path.isfile(os.path.join(tmp, "r.json")))
        _, _, missing, _ = run(exe, folder)
        self.assertEqual(pic.main(["--exe", exe, "--dll-dir", folder]), 1 if missing else 0)

    def test_not_a_pe(self):
        with tempfile.TemporaryDirectory() as tmp:
            bad = os.path.join(tmp, "bad.exe")
            with open(bad, "wb") as f:
                f.write(b"MZ" + b"\0" * 100)
            self.assertEqual(pic.main(["--exe", bad, "--dll-dir", tmp]), 2)


if __name__ == "__main__":
    unittest.main()
