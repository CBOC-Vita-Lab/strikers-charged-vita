#!/usr/bin/env python3
"""Build and run host unit tests for native/platform/vita/src/kubridge_guard.cpp (modes A & B)."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    tests_dir = Path(__file__).resolve().parent
    cxx = shlex.split(os.environ.get("CXX", "clang++"))
    base_flags = ["-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-pthread"]
    if os.environ.get("SANITIZE") == "1":
        base_flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]

    with tempfile.TemporaryDirectory(prefix="kubridge-guard-") as tmp:
        build = Path(tmp)
        bin_a = build / "test_kubridge_guard_a"
        bin_b = build / "test_kubridge_guard_b"

        # Mode A: counting functions + 16-state matrix + 4-thread race check
        subprocess.run(
            cxx + base_flags + [str(tests_dir / "test_kubridge_guard.cpp"), "-o", str(bin_a)],
            check=True,
        )
        subprocess.run([str(bin_a)], check=True)

        # Mode B: __real_ku* as data arrays (real ARM syscall stub words & unlinked records)
        subprocess.run(
            cxx + base_flags + [
                "-DSTUBS_AS_DATA",
                str(tests_dir / "test_kubridge_guard.cpp"),
                str(tests_dir / "kubridge_guard_stubs_data.cpp"),
                "-o",
                str(bin_b),
            ],
            check=True,
        )
        subprocess.run([str(bin_b)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
