"""v2.2 kubridge link-guard check: every kubridge function the port or vitaGL calls is wrapped at link time by
native/platform/vita/src/kubridge_guard.cpp.

A kubridge import that an older kubridge.skprx (< 0.3.1) does not export (such as kuPowerGetSysClockFrequency) stays
unlinked: its weak stub address is non-null, so `if (fn)` cannot catch it and calling it jumps to address 0. Wrapping
every ku* symbol via `-Wl,--wrap=...` in native/platform/vita/vita.mk ensures kubridge_guard.cpp inspects the ARM
syscall stub before jumping into __real_ku*.

Run source checks:
    python3 -m unittest tests/test_kubridge_guard_link.py
    python3 tests/test_kubridge_guard_link.py

Optional ELF verification (checks __wrap_ku* definitions and no direct undefined ku* references in a built ELF):
    MSC_KUBRIDGE_ELF=/path/to/mscharged-np.elf python3 -m unittest tests/test_kubridge_guard_link.py
    python3 tests/test_kubridge_guard_link.py --elf /path/to/mscharged-np.elf
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
GUARD = ROOT / "native/platform/vita/src/kubridge_guard.cpp"
VITA_MK = ROOT / "native/platform/vita/vita.mk"
VPK_MK = ROOT / "native/platform/vita/Makefile.vpk"
SCAN_DIRS = ["native/platform", "native/src", "renderer", "dependencies/vitaGL/source"]
SCAN_SKIP_PARTS = {"tests", "tools", "test"}
SCAN_EXT = {".cpp", ".h", ".hpp", ".c", ".patch"}
KU = re.compile(r"\bku[A-Z][a-z]+[A-Z][A-Za-z0-9]*\b")
EXPECTED_WRAPPED = {
    "kuPowerGetSysClockFrequency",
    "kuKernelFlushCaches",
    "kuKernelRegisterExceptionHandler",
    "kuKernelReleaseExceptionHandler",
}
# Deliberate lab-only crash-injection call inside #if defined(MSC_LAB) (never compiled in player/release builds).
LAB_ONLY_ALLOWED = {
    "kuKernelMemProtect": {"native/platform/vita/src/vita_lab.cpp"},
}


def wrapped_in_vita_mk(text=None):
    """Return the set of ku* function names passed to -Wl,--wrap=... in vita.mk."""
    if text is None:
        text = VITA_MK.read_text()
    wrapped = set()
    # Direct form: -Wl,--wrap=kuFoo or -Wl$(NP_VCOMMA)--wrap=kuFoo
    for name in re.findall(r"--wrap=(ku[A-Z]\w+)", text):
        wrapped.add(name)
    # addprefix form: $(addprefix -Wl$(NP_VCOMMA)--wrap=,kuFoo kuBar ...)
    for block in re.findall(r"\$\(addprefix\s+-Wl[^,]*--wrap=,\s*([^)]+)\)", text):
        for tok in block.split():
            if KU.fullmatch(tok):
                wrapped.add(tok)
    return wrapped


def used_functions():
    found = {}
    for d in SCAN_DIRS:
        base = ROOT / d
        if not base.is_dir():
            continue
        for p in base.rglob("*"):
            if p.suffix not in SCAN_EXT or not p.is_file() or p == GUARD:
                continue
            rel = p.relative_to(ROOT)
            if set(rel.parts) & SCAN_SKIP_PARTS:
                continue
            for name in KU.findall(p.read_text(errors="replace")):
                found.setdefault(name, set()).add(rel.as_posix())
    return found


def check_elf_nm_output(nm_output, expected=EXPECTED_WRAPPED):
    """Return list of error strings for any expected ku* wrapper missing from nm output."""
    defined = set()
    for line in nm_output.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[-2] in ("T", "t", "W", "w"):
            defined.add(parts[-1])
    errors = []
    for name in sorted(expected):
        wrap_sym = f"__wrap_{name}"
        if wrap_sym not in defined:
            errors.append(f"{wrap_sym} is not defined in ELF")
        if name not in defined:
            errors.append(f"{name} weak stub is not linked in ELF")
    return errors


def verify_elf(elf_path, expected=EXPECTED_WRAPPED):
    nm = shutil.which("arm-vita-eabi-nm") or "/opt/vitasdk/bin/arm-vita-eabi-nm"
    if not Path(nm).exists():
        nm = shutil.which("nm")
    if not nm:
        raise RuntimeError("neither arm-vita-eabi-nm nor nm is available")
    r = subprocess.run([nm, str(elf_path)], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"nm failed on {elf_path}: {r.stderr}")
    return check_elf_nm_output(r.stdout, expected=expected)


class KubridgeGuardLink(unittest.TestCase):
    def test_expected_four_ku_functions_are_wrapped(self):
        wrapped = wrapped_in_vita_mk()
        guard = GUARD.read_text()
        for name in sorted(EXPECTED_WRAPPED):
            with self.subTest(function=name):
                self.assertIn(name, wrapped, f"{name} is not wrapped with --wrap= in native/platform/vita/vita.mk")
                self.assertRegex(guard, rf"__wrap_{name}\s*\(", f"{name} has no __wrap_ definition in kubridge_guard.cpp")
                self.assertRegex(guard, rf"__real_{name}\s*\(", f"{name} is not reached through __real_ in kubridge_guard.cpp")
                self.assertIn(f'"{name}"', guard, f"{name} is missing from kNames in kubridge_guard.cpp")

    def test_every_ku_function_in_sources_is_wrapped(self):
        used = used_functions()
        self.assertTrue(used, "no ku* function found: the scan is broken")
        wrapped = wrapped_in_vita_mk()
        guard = GUARD.read_text()
        for name, files in sorted(used.items()):
            if name in LAB_ONLY_ALLOWED:
                self.assertLessEqual(
                    files,
                    LAB_ONLY_ALLOWED[name],
                    f"lab-only {name} appeared outside {sorted(LAB_ONLY_ALLOWED[name])}: {sorted(files)}",
                )
                continue
            with self.subTest(function=name):
                self.assertIn(name, wrapped, f"{name} is used in {sorted(files)[:3]} but not wrapped in vita.mk")
                self.assertRegex(guard, rf"__wrap_{name}\s*\(", f"{name} has no __wrap_ definition in kubridge_guard.cpp")
                self.assertRegex(guard, rf"__real_{name}\s*\(", f"{name} is not reached through __real_ in kubridge_guard.cpp")

    def test_no_stray_wrap_without_use(self):
        used = used_functions()
        for name in sorted(wrapped_in_vita_mk()):
            self.assertIn(name, used, f"{name} is wrapped in vita.mk but nothing calls it any more")

    def test_guard_is_in_the_link(self):
        self.assertTrue(GUARD.is_file(), "native/platform/vita/src/kubridge_guard.cpp is missing")
        vpk_mk = VPK_MK.read_text()
        self.assertRegex(vpk_mk, r"PLATSRC\s*:=.*\bkubridge_guard\b", "kubridge_guard is not in PLATSRC in Makefile.vpk")
        m = re.search(r"NP_KUBRIDGE_SYMS\s*:=\s*(.+)", vpk_mk)
        self.assertIsNotNone(m, "NP_KUBRIDGE_SYMS missing from Makefile.vpk")
        req = set(m.group(1).split())
        self.assertTrue(EXPECTED_WRAPPED.issubset(req), f"NP_KUBRIDGE_SYMS missing {sorted(EXPECTED_WRAPPED - req)}")

    def test_all_wrapped_probes_are_in_knames(self):
        guard = GUARD.read_text()
        for name in sorted(wrapped_in_vita_mk()):
            self.assertIn(f'"{name}"', guard, f"{name} is missing in kubridge_guard.cpp kNames table")

    def test_elf_nm_parser_catches_missing_wrapper(self):
        good_nm = "\n".join(
            [f"81001000 T __wrap_{name}" for name in sorted(EXPECTED_WRAPPED)]
            + [f"81002000 W {name}" for name in sorted(EXPECTED_WRAPPED)]
        ) + "\n"
        self.assertEqual(check_elf_nm_output(good_nm), [])
        for name in sorted(EXPECTED_WRAPPED):
            bad_nm = good_nm.replace(f"81001000 T __wrap_{name}\n", "")
            self.assertEqual(check_elf_nm_output(bad_nm), [f"__wrap_{name} is not defined in ELF"])
            bad_stub = good_nm.replace(f"81002000 W {name}\n", "")
            self.assertEqual(check_elf_nm_output(bad_stub), [f"{name} weak stub is not linked in ELF"])

    @unittest.skipUnless(os.environ.get("MSC_KUBRIDGE_ELF"), "set MSC_KUBRIDGE_ELF to verify a built Vita ELF")
    def test_built_elf_has_all_kubridge_wrappers(self):
        elf = Path(os.environ["MSC_KUBRIDGE_ELF"])
        self.assertTrue(elf.is_file(), f"MSC_KUBRIDGE_ELF does not exist: {elf}")
        errors = verify_elf(elf)
        self.assertEqual(errors, [], "\n".join(errors))


if __name__ == "__main__":
    if "--elf" in sys.argv:
        idx = sys.argv.index("--elf")
        if idx + 1 >= len(sys.argv):
            sys.exit("usage: test_kubridge_guard_link.py --elf <path-to-elf>")
        os.environ["MSC_KUBRIDGE_ELF"] = sys.argv[idx + 1]
        del sys.argv[idx:idx + 2]
    unittest.main()
