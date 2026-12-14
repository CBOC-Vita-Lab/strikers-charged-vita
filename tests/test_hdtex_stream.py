"""Host tests for card I/O recovery, mip ownership and failed job completion."""
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent


class HdTexStream(unittest.TestCase):
    @unittest.skipUnless(shutil.which("g++"), "no host compiler")
    def test_dxt_tail(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = pathlib.Path(tmp) / "dxt_tail"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-fsanitize=address,undefined",
                            "-I", "renderer/src", "renderer/tests/dxt_tail.cpp", "-o", str(exe)], cwd=ROOT, check=True)
            subprocess.run([str(exe)], check=True, cwd=tmp)

    @unittest.skipUnless(shutil.which("g++"), "no host compiler")
    def test_stream(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = pathlib.Path(tmp) / "hdtex_stream"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-pthread",
                            "-I", "renderer/src", "-I", "renderer/third_party", "renderer/tests/hdtex_stream.cpp",
                            "renderer/src/vgx_hdtex.cpp", "-o", str(exe)], cwd=ROOT, check=True)
            env = {k: v for k, v in os.environ.items() if not k.startswith("MSC_HDTEX")}
            for scenario in ("normal", "reopen", "different", "partial", "missing", "overlap", "preload"):
                for worker in (("0",) if scenario == "preload" else ("0", "1")):
                    with self.subTest(scenario=scenario, worker=worker):
                        result = subprocess.run([str(exe), str(exe) + ".pack", scenario, worker], capture_output=True,
                                                text=True, env=env, timeout=10, cwd=tmp)
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
