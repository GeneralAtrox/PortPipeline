"""Run the XAM profile import with real file I/O and isolated guest storage."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

PORT = Path(__file__).resolve().parents[1]
BASE = PORT.parents[2] / "port/base"


@unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
class ProfileTests(unittest.TestCase):
    def test_profile_batch(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "xb_game.h").write_text("")
            sources = [Path(__file__).with_suffix(".c"), PORT / "runtime/xb_content.c", BASE / "path_utf8.c"]
            for compiler in ("cl", "clang-cl"):
                with self.subTest(compiler=compiler):
                    subprocess.run([compiler, "/nologo", "/O2", "/W4", "/WX", "/DTC_PORT",
                                    "/D_CRT_SECURE_NO_WARNINGS", f"/I{root}", f"/I{PORT.parent / 'runtime'}",
                                    f"/I{PORT / 'runtime'}", f"/I{BASE}", *sources, "/Feprofile.exe"],
                                   cwd=root, check=True)
                    subprocess.run([root / "profile.exe"], cwd=root, check=True,
                                   env=dict(os.environ, XB_SAVE_DIR=str(root / compiler)))
