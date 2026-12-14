"""Synthetic replay checks for the console-independent differential probe.

Nearest existing: targets/genesis_m68k/differential.py - tests individual CPU operations.
"""
from collections import Counter
from dataclasses import replace
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from causal_probe import Field, Frame, Override, Prediction, Store, Trace, clusters, diff, motion, probe, verify


class Toy:
    base, endian, width, height, neutral = 100, "little", 2, 1, 0

    def run(self, checkpoint, inputs, patch=None):
        frames = [Frame(checkpoint, bytes(6))]
        for i, key in enumerate(inputs, 1):
            value = patch.value if patch else key
            ram = bytes([i, value, 0, 0, 0, 0])
            frame = Frame(ram, bytes([value, 0, 0, 0, 0, 0]))
            frame.calls = Counter({9: i, 12: 1 + key})
            if key:
                frame.calls[15] += 1
            if i == 1:
                frame.writes = [Store(7, 101, 2, value)]
            frames.append(frame)
        return Trace(frames, int(patch is not None))


class ProbeTests(unittest.TestCase):
    def setUp(self):
        self.g = Toy()
        self.a = self.g.run(bytes(6), [0, 0, 0])
        self.b = self.g.run(bytes(6), [1, 1, 1])
        self.p = Prediction(Override(1, Store(7, 101, 2, 1), 3), Field(101, 2), 3, 2)
        self.c = self.g.run(bytes(6), [1, 1, 1], self.p.patch)

    def test_noise_and_delta(self):
        self.a.frames[1].pcs[20] = self.b.frames[2].pcs[20] = 1
        d = diff(self.g, self.a, self.b)
        self.assertEqual(d.first, {101: 1})
        self.assertEqual([(r["pc"], r["added"], r["exclusive"]) for r in d.calls],
                         [("0xf", 3, True), ("0xc", 3, False)])
        self.assertEqual((d.pcs[0]["added"], d.pcs[0]["removed"]), (1, 1))

    def test_overlapping_stores_and_control_only(self):
        frame = self.b.frames[1]
        frame.ram = bytes([1, 1, 2, 3, 0, 0])
        frame.writes.extend([Store(8, 101, 4, 0x030201), Store(9, 103, 1, 3)])
        self.a.frames[1].ram = bytes([1, 0, 0, 0, 0, 4])
        self.a.frames[1].writes.append(Store(10, 105, 1, 4))
        d = diff(self.g, self.a, self.b)
        self.assertEqual(d.writers["action"][102], {7, 8})
        self.assertEqual(d.last["action"][103], 9)
        self.assertEqual(d.last["control"][105], 10)
        self.assertEqual({f.size for f in d.fields}, {1, 2, 4})
        self.assertEqual(d.export()["windows"], [[hex(101), hex(103)], [hex(105), hex(105)]])
        self.assertEqual(clusters(d.first, gap=1), [[101, 105]])
        self.assertEqual(clusters([]), [])

    def test_fixed_point_signed_velocity(self):
        a, b = [], []
        pos = 0
        for i in range(10):
            pos -= i << 8
            ram = pos.to_bytes(4, "little", signed=True) + (-i).to_bytes(2, "little", signed=True)
            a.append(Frame(bytes(6), bytes(6)))
            b.append(Frame(ram, bytes(6), writes=[Store(4, 100, 4, pos), Store(8, 104, 2, -i)] if i else []))
        d = diff(self.g, Trace(a), Trace(b))
        self.assertEqual(motion(self.g, Trace(b), d), [(9, Field(100, 4), Field(104, 2), 1)])

    def test_checkpoint_mismatch(self):
        self.b.frames[0].ram = bytes([1])*6
        with self.assertRaisesRegex(ValueError, "checkpoint"):
            diff(self.g, self.a, self.b)

    def test_pass(self):
        _, _, verified, rejects = probe(self.g, bytes(6), [1]*3, lambda *args: [self.p])
        self.assertEqual(verified["status"], "verified")
        self.assertEqual(verified["pixels"], 1)
        self.assertEqual(rejects, [])

    def test_reject_unchanged_pixels_and_short_effect(self):
        self.c.frames[3].rgb = self.b.frames[3].rgb
        self.assertFalse(verify(self.g, self.b, self.c, self.p)["visual"])
        self.c.frames[3].rgb = bytes([3])*6
        self.c.frames[2].ram = self.b.frames[2].ram
        self.assertEqual(verify(self.g, self.b, self.c, self.p)["status"], "rejected")

    def test_reject_wrong_writer_direction_roi_or_hit_count(self):
        for prediction in [replace(self.p, minimum=-1), replace(self.p, roi=(1, 0, 2, 1))]:
            self.assertEqual(verify(self.g, self.b, self.c, prediction)["status"], "rejected")
        self.c.hits = 2
        self.assertFalse(verify(self.g, self.b, self.c, self.p)["matched"])
        self.c.hits = 1
        self.c.frames[1].writes[0] = Store(99, 101, 2, 3)
        self.assertFalse(verify(self.g, self.b, self.c, self.p)["matched"])

    def test_no_promotion(self):
        _, _, verified, rejects = probe(self.g, bytes(6), [1]*3, lambda *args: [replace(self.p, minimum=5)])
        self.assertIsNone(verified)
        self.assertEqual(rejects[0]["status"], "rejected")


if __name__ == "__main__":
    unittest.main()
