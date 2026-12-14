"""Exercise pack-only repair through the installer without a game build or live userdata."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
try:
    import sync_installed_games as sync
finally:
    sys.path.pop(0)


class PackTests(unittest.TestCase):
    def test_repair_current_install(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            game = dict(root=root, exe=root / "game.exe", console="gamecube", target="gamecube_ppc")
            game["exe"].write_bytes(b"current")
            rev = dict(join4_head="head", port_base_commit="base", target_commit="target")
            sync.stamp(game, rev)
            data = root / "dist/Games/arcadia/userdata"
            pack = Path("game-addons/playable-humans/rigs/a.bin")
            personal = ("saves/card.raw", "settings.txt", "game-addons/local/custom.bin")
            for name in personal:
                (data / name).parent.mkdir(parents=True, exist_ok=True)
                (data / name).write_bytes(b"mine")
            (root / pack).parent.mkdir(parents=True)
            (root / pack).write_bytes(b"one")
            with (patch.object(sync, "DIST", root / "dist"), patch.dict(sync.LIB, arcadia=game),
                  patch.object(sync, "revisions", return_value={game["target"]: rev}),
                  patch.object(sync, "build", side_effect=AssertionError("unexpected rebuild")),
                  patch.object(sys, "argv", ["sync", "--sync", "--game", "arcadia"])):
                self.assertFalse(sync.sync_addons("arcadia", game, deploy=False))
                self.assertFalse((data / pack).exists())
                self.assertEqual(sync.main(), 0)
                self.assertEqual((data / pack).read_bytes(), b"one")
                (root / pack).write_bytes(b"two")
                self.assertEqual(sync.main(), 0)
                self.assertTrue(sync.sync_addons("arcadia", game, deploy=False))
                self.assertEqual((data / pack).read_bytes(), b"two")
                with patch.object(sync.shutil, "copyfile", side_effect=AssertionError("redundant copy")):
                    self.assertEqual(sync.main(), 0)
                for name in personal:
                    self.assertEqual((data / name).read_bytes(), b"mine")


if __name__ == "__main__":
    unittest.main()
