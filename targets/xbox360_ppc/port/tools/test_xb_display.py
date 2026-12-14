"""Exercise the compiled Xbox 360 display parser and optional game captures.

Set XB_DISPLAY_EXE to a built xbox_run.exe. The list command exits before
device, guest memory, controller and audio startup. Set XB_FULL_AUTO_DIR
only with the matching executable to test a live scene and its replay. For
Kameo, point XB_KAMEO_DIR at the installation containing .work/bringup.
"""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


@unittest.skipUnless(os.environ.get("XB_DISPLAY_EXE"), "set XB_DISPLAY_EXE to xbox_run.exe")
class DisplayOptions(unittest.TestCase):
    def launch(self, *args, expected=0, settings=None):
        exe = Path(os.environ["XB_DISPLAY_EXE"]).resolve()
        with tempfile.TemporaryDirectory() as d:
            options = ["--headless"]
            if settings is not None:
                path = Path(d, "settings.txt")
                path.write_text(settings, encoding="utf-8")
                options = ["--no-window", "--data-directory", d, "--settings", str(path)]
            p = subprocess.run([exe, "--no-dialog", *options, *args], cwd=d, capture_output=True,
                               timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertEqual(p.returncode, expected, (args, p.stdout, p.stderr))
            return p.stdout

    def test_list(self):
        result = self.launch("--list-addons")
        for name in (b"x360_resolution", b"x360_aspect"):
            self.assertIn(name + b" | on | Display | on", result)

    def test_presets_and_custom(self):
        for value in ("auto", "1x", "2x", "3x", "4x", "1920x1080", "2560x1440", "3840x2160", "1543x905"):
            self.launch("--internal-res", value, "--list-addons")
        for value in ("auto", "fit", "16:9", "16:10", "21:9", "32:9", "4:3", "23:10"):
            self.launch("--aspect", value, "--list-addons")

    def test_reject_malformed(self):
        self.launch("--dump-frames", "12,80,1800", "--list-addons")
        for value in ("-1", "1,", ",1", "10,,20", "1x", "4294967296"):
            self.launch("--dump-frames", value, "--list-addons", expected=2)
        for value in ("0x", "5x", "0x800", "-1x800", "100x0", "8193x1", "44x7x", "123x"):
            self.launch("--internal-res", value, "--list-addons", expected=2)
        for value in ("0:4", "1:0", "bad"):
            self.launch("--aspect", value, "--list-addons", expected=2)
        for option in ("--internal-res", "--aspect", "--addons", "--addon"):
            self.launch(option, expected=2)
        self.launch("--addon", "unknown", "--list-addons", expected=2)

    def test_settings_keys_reach_parser(self):
        self.launch("--list-addons", settings="aspect=21:9\ninternal-res=3x\naddon.x360_resolution=on\n")
        for key in ("internal-res", "aspect"):
            self.launch("--list-addons", settings=f"{key}=malformed\n", expected=2)

    @unittest.skipUnless(os.environ.get("XB_KAMEO_DIR"), "requires Kameo retail data")
    def test_kameo_movie_layers(self):
        # The boot movie uses the same matte, YUV strip and fade as the
        # castle loading sequence, without depending on menu input timing.
        game = Path(os.environ["XB_KAMEO_DIR"]).resolve() / ".work" / "bringup"
        exe = Path(os.environ["XB_DISPLAY_EXE"]).resolve()
        for width, height, x, y in [(2560, 1600, 0, 80), (3360, 1440, 400, 0)]:
            size = f"{width}x{height}"
            with self.subTest(size=size), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "save").mkdir()
                env = {k: v for k, v in os.environ.items() if not k.startswith(("XB_", "PHANGRADE_"))}
                env.update(XB_GAME_DIR=str(game / "game-data"), XB_SAVE_DIR=str(root / "save"),
                           XB_SHADER_CAPTURE="0", XB_FCAP_DIR=tmp, XB_FCAP_AT="100")
                args = [exe, "--headless", "--image", game / "ws/image.bin", "--entry", "8251f320",
                        "--data-directory", root, "--save-dir", root / "save", "--record", "off",
                        "--size", size, "--internal-res", size, "--aspect", "auto", "--present", "tick",
                        "--stop-at", "105", "--seconds", "60", "--log", root / "port.log"]
                subprocess.run(args, cwd=root, env=env, check=True, capture_output=True, timeout=90,
                               creationflags=subprocess.CREATE_NO_WINDOW)
                path = root / "fcap_00100/frame.jsonl"
                rows = map(json.loads, path.read_text(encoding="utf-8").splitlines())
                draws = [row for row in rows if row["k"] == "draw"]
                full = [0, 0, width, height]
                self.assertEqual([row["host_viewport"][:4] for row in draws], [full, [x, y, 2560, 1440], full])
                self.assertTrue(all(row["drawn"] for row in draws))
                self.assertEqual([len(row["textures"]) for row in draws], [0, 3, 0])

    @unittest.skipUnless(os.environ.get("XB_FULL_AUTO_DIR"), "requires Full Auto retail data")
    def test_full_auto_standalone_replay(self):
        from full_auto_evidence import Image, compare

        exe = Path(os.environ["XB_DISPLAY_EXE"]).resolve()
        game = Path(os.environ["XB_FULL_AUTO_DIR"]).resolve() / "game"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("scenes", "save", "standalone"):
                (root / name).mkdir()
            env = {k: v for k, v in os.environ.items() if not k.startswith(("XB_", "PHANGRADE_"))}
            live = dict(env, XB_GAME_DIR=str(game / "data") + "\\", XB_SAVE_DIR=str(root / "save"))
            args = [exe, "--headless", "--image", game / "image.bin", "--entry", "82338758",
                    "--data-directory", root, "--save-dir", root / "save", "--size", "1280x800",
                    "--aspect", "16:10", "--internal-res", "1280x800", "--record", "on",
                    "--scene-dir", root / "scenes", "--scene-state", "off", "--scene-dump-at", "80",
                    "--stop-at", "90", "--seconds", "60", "--log", root / "live.log"]
            subprocess.run(args, cwd=root, env=live, check=True, timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
            path = next((root / "scenes").glob("*.json"))
            doc = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(doc["schema_rev"], 2)
            cmd = next(s for s in doc["how_to_reach"] if " --replay " in s)
            for option in ("--headless", "--aspect 16:10", "--internal-res 1280x800", "--game-dir"):
                self.assertIn(option, cmd)
            subprocess.run(cmd, executable=exe, cwd=root / "standalone", env=env, check=True,
                           timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
            png = path.parent / (path.stem + "_replay") / "frame_000080.png"
            a = Image.open(path.with_suffix(".bmp")).convert("RGB")
            b = Image.open(png).convert("RGB")
            self.assertEqual(b.size, (1280, 800))
            self.assertEqual(compare(a, b)["differing"], 0)


if __name__ == "__main__":
    unittest.main()
