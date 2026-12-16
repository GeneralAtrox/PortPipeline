"""Cross-helper audio and render-pass comparison fixtures."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.qa.emu_parity_diff import compare
from dpimg import Image


class Parity(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.roots = [Path(temp.name) / name for name in ("ref", "port")]
        for root in self.roots:
            root.mkdir()
            (root / "meta.json").write_text(json.dumps(dict(
                schema="phangrade.emu_export.v1", complete=True, dropped_events=0)))

    def audio(self, ref, native):
        for root, audio in zip(self.roots, (ref, native)):
            (root / "vblank_digests.jsonl").write_text(json.dumps(dict(vblank=1, audio=audio)))
        return compare(*self.roots, "sim")

    def test_nominal_clock_rounding(self):
        def clocks(side, samples, rate=44100):
            path = self.roots[side] / "meta.json"
            doc = json.loads(path.read_text())
            doc["clocks"] = dict(audio_sample_rate_hz=rate)
            if samples is not None:
                doc["clocks"]["nominal_samples_per_vblank"] = samples
            path.write_text(json.dumps(doc))

        clocks(0, 735.735)
        for samples in (735.734, 735.730, 735.740):
            clocks(1, samples)
            self.assertTrue(self.audio({}, {})["parity"])
        for samples, rate in ((735.7401, 44100), (735.734, 44099), (None, 44100)):
            clocks(1, samples, rate)
            with self.assertRaisesRegex(ValueError, "unmatched clocks"):
                self.audio({}, {})

    def test_audio_telemetry_and_aliases(self):
        native = dict(samples_this_vblank=735, samples_total=735, pcm_vblank_digest="aa", rate_hz=44100)
        helper = dict(samples=735, pcm_fnv1a64="aa", active_voices=2, rate_hz=44099)
        self.assertTrue(self.audio(helper, native)["parity"])
        for key, value in (("samples_this_vblank", 736), ("samples_total", 734), ("pcm_vblank_digest", "bb")):
            result = self.audio(dict(helper, **{key: value}), native)
            self.assertEqual(result["differences"]["audio_state"], dict(vblank=1, field=key))

    def passes(self, side, rows, vb=7, changed=False):
        folder = self.roots[side] / f"passes/frame_{vb:06}"
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "passes.json").write_text(json.dumps(dict(vblank=vb, passes=rows)))
        for i in range(len(rows)):
            image = Image.new("RGB", (19, 18))
            if changed and i == 0:
                image.paste(Image.new("RGB", (1, 1), (0, 255, 0)), (18, 17))
            image.save(str(folder / f"pass_{i:02}.png"))
        return folder

    def test_normalized_schemas(self):
        png = "pass_00.png"
        self.passes(0, [dict(pass_id=0, list_type="punch_through", png=png, draws_in_pass=2)])
        for row in (dict(index=0, kind="Punch Through", file=png),
                    dict(pass_idx=0, draw_start=4, draw_end=5, png_path=png),
                    dict(pass_id=0, name="PunchThrough", png=png, changed_pixels=25)):
            self.passes(1, [row])
            result = compare(*self.roots)
            self.assertEqual(result["checked"], ["passes"])
            self.assertTrue(result["parity"])

    def test_missing_and_shifted_list(self):
        self.passes(0, [dict(name="opaque"), dict(name="modvol"), dict(name="translucent")])
        self.passes(1, [dict(kind="opaque"), dict(kind="translucent")])
        result = compare(*self.roots, "passes")
        self.assertEqual(result["first_diverging_vblank"], 7)
        self.assertEqual(result["differences"]["pass_count"]["native"], 2)
        self.assertEqual(result["differences"]["pass"]["missing"], "native")
        self.assertEqual(result["differences"]["pass"]["role"], "modvol")
        self.assertEqual(result["passes"][2]["native"]["index"], 1)

    def test_zero_changed_pixels_is_significant(self):
        for side, changed in enumerate((456000, 0)):
            self.passes(side, [dict(kind="opaque", changed_pixels=changed)])
        mismatch = compare(*self.roots, "passes")["differences"]["pass"]
        self.assertEqual(mismatch["fields"], ["changed_pixels"])
        self.assertEqual(mismatch["native"]["changed_pixels"], 0)
        self.assertEqual(mismatch["differing_pixels"], 0)

    def test_image_delta_partial_tile_and_missing_file(self):
        self.passes(0, [dict(kind="opaque")])
        folder = self.passes(1, [dict(kind="draws")], changed=True)
        mismatch = compare(*self.roots, "passes")["differences"]["pass"]
        self.assertEqual(mismatch["bbox"], [18, 17, 19, 18])
        self.assertEqual(mismatch["differing_pixels"], 1)
        self.assertEqual(mismatch["max_channel_delta"], 255)
        self.assertEqual(mismatch["worst_tile_xy"], [16, 16])
        self.assertLess(mismatch["ssim"], 1)
        (folder / "pass_00.png").unlink()
        self.assertEqual(compare(*self.roots, "passes")["differences"]["pass"]["missing_png"], ["native"])

    def test_incomplete_inventory(self):
        self.passes(0, [dict(index=1), dict(index=1)])
        self.passes(1, [dict(index=0)])
        with self.assertRaisesRegex(ValueError, "duplicate"):
            compare(*self.roots, "passes")

    def test_present_records_and_frame_aliases(self):
        for side, root in enumerate(self.roots):
            events = [dict(vblank=1, n=0, k="draw")]
            if not side:
                events.append(dict(vblank=1, n=1, k="present"))
            (root / "draws.jsonl").write_text("".join(json.dumps(e)+"\n" for e in events))
            (root / "frames").mkdir()
            (root / "frames/frame_000001.png").write_bytes(self.passes(side, [{}]).joinpath("pass_00.png").read_bytes())
        (self.roots[0] / "frames/vblank_000001.png").hardlink_to(self.roots[0] / "frames/frame_000001.png")
        self.assertTrue(compare(*self.roots)["parity"])
