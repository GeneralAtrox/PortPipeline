"""Check shared mixer controls, including the exact JSON consumed by the host UI."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parents[2] / "port"


@unittest.skipUnless(sys.platform == "win32", "MSVC host test")
class StemTests(unittest.TestCase):
    def test_registry(self):
        sys.path.insert(0, str(PORT / "tools"))
        try:
            from build_native import cl_step, vcvars64
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            exe = out / "registry.exe"
            args = ["/nologo", "/std:c11", "/W4", "/WX", "/I" + str(PORT / "base"),
                    "/Fo" + str(out) + "/", "/Fe" + str(exe),
                    str(PORT / "base/audio_stems.c"), str(HERE / "audio_stems_test.c")]
            ok, log = cl_step(vcvars64(), "registry", args, out, 60)
            self.assertTrue(ok, log)
            result = subprocess.run([exe], capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            data = json.loads(result.stdout)
            self.assertEqual(data["version"], 1)
            stems = data["stems"]
            self.assertEqual([s["id"] for s in stems], ["master", "music", "sfx", "voices", "musyx_test"])
            self.assertTrue(all(s["group"] == "basic" for s in stems[:4]))
            self.assertEqual(stems[0]["gain"], 1)
            self.assertEqual(stems[2]["gain"], 0)
            self.assertIs(stems[3]["muted"], True)
            self.assertEqual(stems[4], dict(id="musyx_test", label='Test "bus"\n', group="advanced",
                                            gain=2, muted=False))


if __name__ == "__main__":
    unittest.main()
