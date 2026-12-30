"""Guest device initialization and compiler seeds across Dreamcast builds.

Nearest existing: test_boot_kamui_retry checks SDK selection before translation.
"""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "port/tools"))
import compiler_seed
import sdk_auto
import tx_port


class KamuiSetup(unittest.TestCase):
    def test_guest_setup_with_low_level_interrupts(self):
        cfg = dict(sdk=[], kamui1={"list_word": "8c010000"})
        names = {"01": "kmInitDevice", "02": "kmSetDisplayMode", "03": "kmiRegisterPhIntHandler",
                 "04": "kmRender", "05": "kmFlipFrameBuffer", "06": "kmSetSystemConfiguration"}
        sdk_auto.extend(cfg, set(names.values()), set(), log=lambda _: None)
        init = sdk_auto.guest_initializers(cfg)
        platform = {pc for pc, name in names.items() if name not in init}
        self.assertEqual(tx_port.pick("only", [], [], names, platform), ([], ["01", "02"]))
        self.assertEqual(tx_port.pick("only", [], [], {"01"}, platform), ([], ["01"]))
        self.assertEqual(tx_port.pick("only", [], [], {}, platform), ([], []))

    def test_other_drivers_keep_their_display(self):
        for modules in (["kamui1_misc"], ["kamui2_misc", "kamui_hw"], ["kamui_hw"]):
            self.assertEqual(sdk_auto.guest_initializers({"sdk": list(map(Path, modules))}), {"syHwInit2"})


class CompilerSeed(unittest.TestCase):
    def test_missing_include_and_incomplete_seed(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for name in compiler_seed.KEPT:
                (folder / name).touch()
            self.assertFalse(compiler_seed.reusable(folder))
            preload = folder / "preload.cmake"
            preload.write_text('include("${CMAKE_CURRENT_LIST_DIR}/CMakeCCompiler.cmake")')
            self.assertTrue(compiler_seed.reusable(folder))
            stale = (folder / "missing.cmake").as_posix().replace(" ", "_")
            preload.write_text(f"include({stale})")
            self.assertFalse(compiler_seed.reusable(folder))

    @patch.dict(os.environ, DP_COMPILER_SEED="1")
    @patch.object(compiler_seed, "cmake_version", return_value="4.3")
    def test_deleted_build_path(self, _version):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, new = root / "old build", root / "new"
            made = old / "CMakeFiles/4.3"
            made.mkdir(parents=True)
            file = made / "module.json"
            file.touch()
            for name in compiler_seed.KEPT:
                (made / name).write_text(f'set(CMAKE_PATHS "relative;{file.as_posix()}")')
            with patch.object(compiler_seed.build_steps, "work_root", return_value=root):
                _, state, publish = compiler_seed.seed(root, old, {})
                self.assertEqual(state, "detect")
                publish()
                self.assertEqual(compiler_seed.seed(root, new, {})[1], "seeded")
                file.unlink()
                args, state, _ = compiler_seed.seed(root, new, {})
                self.assertEqual(state, "detect")
                self.assertEqual(args, ["-UCMAKE_PROJECT_INCLUDE_BEFORE"])
                with patch.dict(os.environ, DP_COMPILER_SEED="0"):
                    self.assertEqual(compiler_seed.seed(root, new, {})[1], "off")
