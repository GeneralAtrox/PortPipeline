"""Exercise the real GameCube copy and writeback paths on D3D11 WARP without a disc."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent


@unittest.skipUnless(sys.platform == "win32", "requires D3D11 WARP")
class DisplayTests(unittest.TestCase):
    def test_native_writeback(self):
        self.run_display("display_efb.c")

    def test_gpu_xf(self):
        self.run_display("gpu_xf.c")

    def run_display(self, source):
        sys.path.insert(0, str(HERE.parent / "port" / "tools"))
        try:
            from gc_replay_build import build
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory() as temp:
            exe = build(Path(temp) / "display.exe", entry=HERE / source, xf_test=source == "gpu_xf.c")
            subprocess.run([exe], cwd=temp, check=True, timeout=60)


if __name__ == "__main__":
    unittest.main()
