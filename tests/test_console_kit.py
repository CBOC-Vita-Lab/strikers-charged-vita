"""Runs the console 1.2 kit's own tests (tools/console-1.2/test_kit.py) with the rest of the suite."""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "console-1.2"))

from test_kit import *  # noqa: E402,F401,F403


def _fixed_test_request_log_header_never_prints_ids(self):
    """TST-5: compile and run np_reqlog.h privacy check with SteadyNowMs stubbed (compile errors must fail, not skip)."""
    cxx = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
    if not cxx:
        self.skipTest("no C++ compiler")
    tmp = Path(tempfile.mkdtemp())
    try:
        (tmp / "t.cpp").write_text(r'''#include "platform/sdk/net/online/np_reqlog.h"
#include <assert.h>
#include <stdint.h>
namespace NpNet {
uint64_t SteadyNowMs(void*) { return 0; }
}
extern "C" void NpMpDiagNoteRequest(const char*, const char*, int, const char*, unsigned, int, int, const char*) {}
using namespace NpNet::ReqLog;
int main() {
    assert(SafePath("https://x.test/v1/rooms/K7Q-M4D/poll?v=3&token=abc") == "/v1/rooms/:id/poll");
    assert(SafePath("https://x.test/v1/matches/9f3a2b/result") == "/v1/matches/:id/result");
    assert(SafePath("https://x.test/v1/ranked/queue") == "/v1/ranked/queue");
    assert(SafePath("https://x.test") == "/");
    const char* ok = "{\"code\":\"ABCD-EFGH\",\"pollScale\":1.25}";
    const char* er = "{\"error\":{\"code\":\"over_budget\",\"level\":\"new-over\",\"retryAfterSec\":15}}";
    assert(Word(ok, strlen(ok), "pollScale") == "1.25");
    assert(Word(er, strlen(er), "code") == "over_budget" && Word(er, strlen(er), "level") == "new-over" && Word(er, strlen(er), "retryAfterSec") == "15");
    assert(HostLabel("https://strikers.psvita.dev/v1/info") == std::string("new"));
    assert(HostLabel("https://msc-online.cboc-vita.workers.dev/v1/info") == std::string("old"));
    assert(HostLabel("http://127.0.0.1:8787/v1/info") == std::string("other"));
    setenv("MSC_NET_REQLOG", "1", 1);
    Line("GET", "https://strikers.psvita.dev/v1/info", 200, 0, 0, 12, 0, ok, strlen(ok));
    return 0;
}
''')
        comp = subprocess.run(
            [cxx, "-std=c++11", "-I", str(ROOT / "native"), "-I", str(ROOT / "native/platform/sdk/net"),
             str(tmp / "t.cpp"), "-o", str(tmp / "t")],
            capture_output=True, text=True,
        )
        self.assertEqual(comp.returncode, 0, "np_reqlog.h test failed to compile/link:\n" + comp.stderr)
        run = subprocess.run([str(tmp / "t")], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("-> 200 12 ms reused=0 pollScale=1.25", run.stderr)
        self.assertNotIn("ABCD", run.stderr)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


Online24.test_request_log_header_never_prints_ids = _fixed_test_request_log_header_never_prints_ids  # noqa: F405

if __name__ == "__main__":
    import unittest
    unittest.main()
