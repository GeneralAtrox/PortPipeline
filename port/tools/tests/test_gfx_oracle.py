"""Positive controls, planted defects and CLI checks for time-matched PNGs.

Nearest existing: frames.py - its regression gate does not test the graphics oracle.
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gfx_oracle as oracle


def scene():
    y, x = np.indices((240, 384))
    pixels = np.stack((40 + x % 96, 24 + y % 180, 220 - (x+y) % 80), axis=2).astype("uint8")
    pixels[:, :32] = pixels[:, -32:] = 0
    pixels[16:32, 48:112] = 12
    pixels[20:24, 52:98] = [255, 235, 55]
    return pixels


class GraphicsOracle(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.candidate = Path(tmp.name) / "candidate.png"
        self.reference = Path(tmp.name) / "reference.png"
        self.diff = Path(tmp.name) / "candidate.diff.png"
        self.original = scene()
        Image.fromarray(self.original).save(self.reference)

    def check_frame(self, pixels, expected, **opts):
        Image.fromarray(pixels).save(self.candidate)
        result = oracle.compare(self.candidate, self.reference, **opts)
        json.dumps(result, allow_nan=False)
        self.assertEqual(result["verdict"], expected, result)
        self.assertEqual(result["failed"], [k for k, ok in result["checks"].items() if not ok])
        if expected == "PASS":
            self.assertEqual(result["failed"], [])
            self.assertIsNone(result["diff"])
            self.assertFalse(self.diff.exists())
        else:
            self.assertTrue(result["failed"])
            self.assertEqual(Path(result["diff"]), self.diff)
            with Image.open(self.diff) as sheet:
                self.assertEqual(sheet.format, "PNG")
                sheet.verify()
        return result

    def test_identical(self):
        m = self.check_frame(self.original, "PASS", pillarbox_width=32)["metrics"]
        self.assertEqual((m["ssim"], m["brightness_ratio"]), (1, 1))
        for key in ("mean_error", "p99_error", "tile_rms", "crushed_fraction"):
            self.assertEqual(m[key], 0)

    def test_one_lsb_including_black_bars(self):
        rng = np.random.default_rng(122)
        for noise in (-1, 1, rng.choice([-1, 1], self.original.shape)):
            rounded = np.clip(self.original.astype(int)+noise, 0, 255).astype("uint8")
            self.check_frame(rounded, "PASS", pillarbox_width=32)

    def test_near_black_and_tiny_frames(self):
        black = np.zeros((1, 3, 3), dtype="uint8")
        Image.fromarray(black).save(self.reference)
        m = self.check_frame(black+1, "PASS", pillarbox_width=1)["metrics"]
        self.assertIsNone(m["brightness_ratio"])
        self.assertAlmostEqual(m["ssim"], 2.55**2 / (1+2.55**2))
        self.assertAlmostEqual(m["mean_error"], 1)
        self.assertIn("brightness_ratio", self.check_frame(black+12, "FAIL")["failed"])

    def test_black_silhouette(self):
        bad = self.original.copy()
        bad[80:96, 128:144] = 0
        r = self.check_frame(bad, "FAIL")
        self.assertIn("crushed_fraction", r["failed"])
        self.assertIn("tile_rms", r["failed"])
        self.assertEqual(r["metrics"]["worst_tile_xywh"], [128, 80, 16, 16])
        self.assertEqual(r["metrics"]["p99_error"], 0)

    def test_quarter_brightness(self):
        r = self.check_frame(self.original//4, "FAIL")
        self.assertIn("brightness_ratio", r["failed"])
        self.assertIn("ssim", r["failed"])
        self.assertIn("crushed_fraction", r["failed"])
        self.assertAlmostEqual(r["metrics"]["brightness_ratio"], .25, delta=.01)

    def test_hud_shift_four_pixels(self):
        bad = self.original.copy()
        bad[16:32, 48:112] = np.roll(bad[16:32, 48:112], 4, axis=0)
        r = self.check_frame(bad, "FAIL")
        self.assertIn("tile_rms", r["failed"])
        self.assertEqual(r["metrics"]["p99_error"], 0)
        self.assertAlmostEqual(r["metrics"]["brightness_ratio"], 1.)

    def test_pillarbox_particles(self):
        bad = self.original.copy()
        bad[3, 0] = [0, 0, 95]
        bad[120, -1] = [64, 28, 4]
        self.check_frame(bad, "PASS")
        r = self.check_frame(bad, "FAIL", pillarbox_width=32)
        self.assertEqual(r["failed"], ["pillarbox"])
        self.assertEqual(r["metrics"]["spill_pixels"], dict(left=1, right=1))

    def test_washed_out_floor(self):
        bad = self.original.copy()
        floor = bad[160:224, 80:320]
        floor[:] = floor//4 + 188
        r = self.check_frame(bad, "FAIL")
        self.assertIn("p99_error", r["failed"])
        self.assertGreater(r["metrics"]["brightness_ratio"], 1.1)

    def test_rb_swap(self):
        r = self.check_frame(self.original[..., ::-1], "FAIL")
        self.assertIn("mean_error", r["failed"])
        self.assertIn("p99_error", r["failed"])

    def test_chroma_only(self):
        # Equal BT.601 luma despite very different chroma.
        a = np.full((32, 32, 3), [100, 100, 100], dtype="uint8")
        Image.fromarray(a).save(self.reference)
        a[:] = [122, 102, 32]
        r = self.check_frame(a, "FAIL")
        self.assertAlmostEqual(r["metrics"]["ssim"], 1.)
        self.assertIn("mean_error", r["failed"])

    def test_partial_tile_alone(self):
        a = self.original[:225, :337].copy()
        Image.fromarray(a).save(self.reference)
        a[-1, -1] += 12
        r = self.check_frame(a, "FAIL")
        self.assertEqual(r["failed"], ["tile_rms"])
        self.assertEqual(r["metrics"]["worst_tile_xywh"], [336, 224, 1, 1])
        self.assertAlmostEqual(r["metrics"]["tile_rms"], 12.)

    def test_explicit_framing(self):
        padded = np.pad(self.original, ((0, 0), (12, 12), (0, 0)))
        r = self.check_frame(padded, "PASS", aspect=(8, 5))
        self.assertEqual(r["candidate_box"], (12, 0, 396, 240))
        bad = self.original.copy()
        bad[:10] = 255
        self.check_frame(bad, "PASS", crop=(0, 10, 384, 230))
        with self.assertRaisesRegex(ValueError, "sizes differ"):
            self.check_frame(padded, "PASS")

    def test_invalid_frames_and_overwrite_protection(self):
        Image.fromarray(self.original//4).save(self.candidate)
        for opts in (dict(crop=(-1, 0, 30, 30)), dict(crop=(0, 1, 384, 240)),
                     dict(aspect=(4, 0)), dict(pillarbox_width=192), dict(pillarbox_width=-1),
                     dict(diff=self.candidate), dict(diff=self.reference)):
            with self.subTest(opts=opts), self.assertRaises(ValueError):
                oracle.compare(self.candidate, self.reference, **opts)

    def test_cli_json_and_heatmap(self):
        path = self.diff.parent / "proof" / "out.png"
        cmd = [sys.executable, "-B", oracle.__file__, str(self.candidate), str(self.reference),
               "--diff", str(path), "--aspect", "8:5", "--pillarbox-width", "32"]
        for pixels, status in ((self.original, 0), (self.original//4, 1)):
            Image.fromarray(pixels).save(self.candidate)
            proc = subprocess.run(cmd, text=True, capture_output=True)
            self.assertEqual(proc.returncode, status, proc.stderr)
            result = json.loads(proc.stdout)
            self.assertEqual(result["verdict"], "FAIL" if status else "PASS")
            self.assertEqual(path.exists(), bool(status))
        self.assertEqual(result["diff"], str(path))
        with Image.open(path) as sheet:
            data = np.asarray(sheet)[30:270]
            np.testing.assert_array_equal(data[:, 8:392], self.original)
            np.testing.assert_array_equal(data[:, 400:784], self.original//4)
            heat = data[:, 792:1176]
            self.assertFalse(heat[:, :32].any())
            self.assertGreater(heat.max(), 200)


if __name__ == "__main__":
    unittest.main()
