"""Regression tests for generic save planning and proof aggregation.

Nearest existing: tools/save_sweep.py - its live donor gate needs a game and cannot test synthetic domains.
"""
import contextlib
import io
import itertools
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from save_sweep import main
from save_sweep_diverse import generate
from save_sweep_png import SIGNATURE, TILE_H, TILE_W, chunk, contact_sheet, decode, describe
from save_sweep_report import load_results, publish, republish
from save_sweep_schema import Grammar, read_inputs
from save_sweep_telemetry import execute, gather, novelty


def fixture(levels, dimensions):
    fields = {key: {"path": "/" + key, "type": "int"} for key in ["level", *dimensions]}
    schema = {"schema_version": 1, "save_format": {"container": "json_file", "fields": fields},
              "diverse_plan": {"primary": {"field": "level", "values": levels}, "dimensions": dimensions}}
    return Grammar(schema, Path(".")), {"donor": ({key: 0 for key in fields}, b"")}


def pairs(rows, keys):
    return {(a, row[a], b, row[b]) for row in rows for a, b in itertools.combinations(keys, 2)}


class PlanningTests(unittest.TestCase):
    def test_primary_and_all_secondary_pairs(self):
        domains = {"car": [1, 2], "weather": [0, 1], "difficulty": [0, 1]}
        for count in (1, 68):
            levels = list(range(1, count + 1))
            cases, info = generate(*fixture(levels, domains))
            self.assertEqual(len(cases), max(count, 4))
            self.assertEqual({r["set"]["level"] for r in cases}, set(levels))
            self.assertEqual(info["covered"], {"primary": count, "values": 6, "pairs": 12})
            self.assertEqual(len(pairs([c["set"] for c in cases], domains)), 12)
            self.assertEqual(len({json.dumps(c["set"], sort_keys=True) for c in cases}), len(cases))

    def test_large_domain_uses_only_pairwise_products(self):
        dimensions = {f"feature_{i}": [1, 2, 3, 4] for i in range(16)}
        grammar, bases = fixture([1], dimensions)
        with patch.object(grammar, "changed", wraps=grammar.changed) as calls:
            cases, info = generate(grammar, bases)
        self.assertLess(calls.call_count, 200)
        self.assertLess(len(cases), 80)
        self.assertEqual(info["covered"]["pairs"], 1920)
        self.assertEqual(len(pairs([c["set"] for c in cases], dimensions)), 1920)

    def test_constraints_against_small_exhaustive_oracle(self):
        domains = {"party": [1, 2, 3], "mode": [0, 1], "weather": [0, 1], "vehicle": [0, 1, 2]}
        grammar, bases = fixture([1, 2, 3], domains)
        grammar.schema["constraints"] = [{"exclude": {"mode": 1, "weather": 1}}]
        grammar.schema["diverse_plan"]["constraints"] = [
            {"when": {"party": 2}, "require": {"mode": 1}},
            {"when": {"vehicle": 1}, "require": {"party": 2}},
            {"when": {"level": 1}, "exclude": {"mode": 1}},
            {"exclude": {"vehicle": 2, "weather": 0, "party": 3}}]
        oracle = []
        for level, party, mode, weather, vehicle in itertools.product([1, 2, 3], *domains.values()):
            if mode and weather or party == 2 and not mode or vehicle == 1 and party != 2:
                continue
            if level == 1 and mode or vehicle == 2 and not weather and party == 3:
                continue
            oracle.append(dict(level=level, party=party, mode=mode, weather=weather, vehicle=vehicle))
        cases, info = generate(grammar, bases)
        self.assertTrue(all(c["set"] in oracle for c in cases))
        self.assertEqual(pairs([c["set"] for c in cases], domains), pairs(oracle, domains))
        self.assertEqual(info["legal"]["pairs"], len(pairs(oracle, domains)))

    def test_coupled_table_disc_verification_and_derived_constraints(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "map").write_bytes(b"map")
            fields = {key: {"type": "int", "path": "/" + key}
                      for key in ("zone", "variant", "mode", "era", "party")}
            (root / "donor").write_text(json.dumps(dict.fromkeys(fields, 0)))
            plan = {"dimensions": {"variant": {"from_primary": True}, "mode": [1, 2],
                                   "party": [{"label": "solo", "set": {"party": 1}},
                                             {"label": "duo", "set": {"party": 2}}]},
                    "constraints": [{"when": {"era": 5}, "require": {"party": "duo"}}]}
            rules = [{"when_mutated": ["zone", "variant"], "require_pair_in": "maps",
                      "auto_set": {"era": "$pair.era"}},
                     {"when_equals": {"zone": 2}, "require_bases": ["late"], "auto_set": {"mode": 2}}]
            rows = [{"zone": i, "variant": i % 2, "era": i + 3, "disc_files": ["map"]} for i in [1, 2, 3]]
            schema = {"schema_version": 1, "base_saves": {"early": "donor", "late": "donor"},
                      "save_format": {"container": "json_file", "fields": fields, "coupled_rules": rules},
                      "tables": {"maps": rows}, "diverse_plan": plan}
            path = root / "schema.json"
            path.write_text(json.dumps(schema))
            grammar, bases, meta = read_inputs(path, root, None, [])
            cases = grammar.schema["mutations"]
            self.assertEqual({c["set"]["zone"] for c in cases}, {1, 2, 3})
            for case in cases:
                data = grammar.changed(bases[case["base"]][0], case)
                self.assertEqual(data["era"], data["zone"] + 3)
                self.assertEqual(data["variant"], data["zone"] % 2)
                if data["zone"] == 2:
                    self.assertEqual((case["base"], data["mode"], data["party"]), ("late", 2, 2))
            self.assertEqual(meta["diverse_plan"]["covered"]["pairs"], 10)
            (root / "map").unlink()
            with self.assertRaisesRegex(ValueError, "absent"):
                read_inputs(path, root, None, [])

    def test_cli_seed_budget_and_manual_compatibility(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            grammar, bases = fixture(list(range(1, 13)), {"day": [1, 2], "route": [1, 2, 3]})
            schema = grammar.schema
            schema["base_saves"] = {"donor": "base"}
            schema["diverse_plan"].update(enabled=False, max_cases=2, seed=5)
            schema["mutations"] = [{"id": "M1", "base": "donor", "set": {"level": 1}}]
            (root / "base").write_text(json.dumps(bases["donor"][0]))
            path = root / "schema.json"
            path.write_text(json.dumps(schema))
            self.assertEqual(read_inputs(path, root, None, [])[0].schema["mutations"], schema["mutations"])

            def invoke(*args):
                buf = io.StringIO()
                with contextlib.redirect_stdout(buf):
                    self.assertEqual(main(["validate", "--schema", str(path), "--generate-diverse", "--dry-run",
                                           *args]), 0)
                return [json.loads(line) for line in buf.getvalue().splitlines() if line.startswith("{")]

            default = invoke()
            self.assertEqual(len(default[1:]), 2)
            self.assertEqual(default[0]["seed"], 5)
            full = invoke("--seed", "9", "--max-cases", "100")
            self.assertEqual(full, invoke("--seed", "9", "--max-cases", "100"))
            self.assertNotEqual(full[1:], invoke("--seed", "4", "--max-cases", "100")[1:])
            prefix = invoke("--seed", "9", "--max-cases", "3")
            self.assertEqual(prefix[1:], full[1:4])
            self.assertEqual(prefix[0]["covered"], {"primary": 3, "values": 5, "pairs": 3})
            self.assertEqual(prefix[0]["legal"], {"primary": 12, "values": 5, "pairs": 6})
            with self.assertRaisesRegex(ValueError, "positive"):
                read_inputs(path, root, None, [], diverse=True, max_cases=0)

    def test_invalid_plan_and_impossible_primary_fail_loudly(self):
        grammar, bases = fixture([1], {"difficulty": [1, 2]})
        grammar.schema["constraints"] = [{"exclude": {"misspelled": 2}}]
        with self.assertRaisesRegex(ValueError, "constraint"):
            generate(grammar, bases)
        grammar.schema["constraints"] = [{"exclude": {"level": 1}}]
        with self.assertRaisesRegex(ValueError, "no legal mutation"):
            generate(grammar, bases)
        with self.assertRaisesRegex(ValueError, "identical"):
            generate(*fixture([0], {}))

    def test_single_field_table_and_single_secondary(self):
        grammar, bases = fixture([1], {"color": [1, 2, 3]})
        grammar.format["scene_fields"] = ["level"]
        grammar.fields["level"]["table"] = "levels"
        grammar.tables["levels"] = {"1": "A", "2": "B"}
        del grammar.schema["diverse_plan"]["primary"]
        cases, stats = generate(grammar, bases)
        self.assertEqual(stats["covered"], {"primary": 2, "values": 3, "pairs": 0})
        self.assertEqual({c["set"]["level"] for c in cases}, {1, 2})

    def test_automatic_secondary_domains_without_plan(self):
        grammar, bases = fixture([1], {"day": [], "difficulty": [], "vehicle": [], "slot": []})
        del grammar.schema["diverse_plan"]
        grammar.format["scene_fields"] = ["level"]
        grammar.fields["level"]["domain"] = [1, 2, 3]
        grammar.fields["day"]["values"] = [1, 2]
        grammar.fields["difficulty"]["table"] = "difficulties"
        grammar.tables["difficulties"] = [0, 1, 2]
        grammar.fields["slot"].update(min=0, max=999999)
        grammar.format["coupled_rules"] = [{"when_equals": {"day": 1}, "auto_set": {"vehicle": 3}}]
        grammar.fields["vehicle"]["domain"] = [1, 2, 3]
        cases, info = generate(grammar, bases)
        self.assertEqual(info["dimensions"], ["level", "day", "difficulty"])
        self.assertEqual(info["covered"], {"primary": 3, "values": 5, "pairs": 6})
        self.assertEqual(len(cases), 6)

    def test_invalid_pair_pruned_before_independent_features(self):
        dimensions = {f"feature_{i}": [1, 2, 3] for i in range(14)}
        dimensions.update(area=[1, 2], mode=[1, 2])
        grammar, bases = fixture([1, 2], dimensions)
        grammar.format["coupled_rules"] = [{"when_equals": {"area": 2}, "auto_set": {"mode": 1}}]
        with patch.object(grammar, "changed", wraps=grammar.changed) as calls:
            cases, info = generate(grammar, bases)
        self.assertLess(calls.call_count, 300)
        self.assertFalse(any(c["set"]["area"] == c["set"]["mode"] == 2 for c in cases))
        self.assertEqual(info["legal"]["pairs"], 91 * 9 + 28 * 6 + 3)


def proof_image(path, intensity, compression=6):
    header = struct.pack(">2I5B", 4, 3, 8, 2, 0, 0, 0)
    raw = (b"\0" + bytes([intensity]) * 12) * 3
    path.write_bytes(SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, compression))
                     + chunk(b"IEND", b""))
    return {"path": path.name, **describe(path)}


class NoveltyTests(unittest.TestCase):
    @patch("save_sweep_telemetry.kill_tree")
    @patch("save_sweep_telemetry.subprocess.Popen")
    def test_slow_watchdog_cleanup_still_reports_hang(self, start, kill_tree):
        process = start.return_value
        process.pid = 123
        process.poll.return_value = None
        process.wait.side_effect = subprocess.TimeoutExpired(["dummy"], 15)
        with TemporaryDirectory() as directory:
            root = Path(directory)
            result = execute(["dummy"], root, 1, False, "parallel_contended")
            row = gather(root, root, {"id": "slow", "base": "D"}, result, {"frames": 100})
            self.assertEqual(row["verdict"], "HANG")
            self.assertTrue(row["timed_out"])
            kill_tree.assert_called_once_with(123)
            process.kill.assert_called_once()

    def test_novelty_and_rgb_l1(self):
        with TemporaryDirectory() as directory:
            out = Path(directory)
            hashes = [proof_image(out / "a.png", 20), proof_image(out / "b.png", 20, 0),
                      proof_image(out / "c.png", 24), proof_image(out / "d.png", 100), {}]
            self.assertNotEqual(hashes[0]["frame_sha256"], hashes[1]["frame_sha256"])
            runs = [{"id": str(i), "final_frame": frame, "touched": touched}
                    for i, (frame, touched) in enumerate(zip(hashes, [["a", "b"], ["a"], ["b", "c"], [], []]))]
            stats = novelty(out, runs)
            self.assertEqual(stats["unique_visual_states"], 3)
            self.assertEqual(stats["duplicate_screens"], 1)
            self.assertEqual(stats["near_duplicate_screens"], 1)
            self.assertEqual(stats["zero_novelty_cases"], 1)
            curve = stats["coverage_curve"]
            self.assertEqual([r["cumulative_functions"] for r in curve], [2, 2, 3, 3, 3])
            self.assertEqual([r["marginal_functions"] for r in curve], [2, 0, 1, 0, 0])
            self.assertEqual([r["rgb_l1"] for r in curve], [None, 0, 4, 76, None])
            self.assertEqual(curve[3]["nearest_screen"], "2")
            self.assertTrue(curve[1]["zero_novelty"])
            self.assertFalse(curve[4]["duplicate_screen"])
            self.assertEqual(stats, novelty(out, runs))

    def test_publication_and_republication_in_plan_order(self):
        with TemporaryDirectory() as directory:
            out = Path(directory)
            (out / "run.log.touched").write_text("12345678\n")
            cases = [gather(out, out, {"id": key, "base": "donor"}, (1, False, 1.0), {"frames": 20})
                     for key in ("Z", "A")]
            for i, row in enumerate(cases):
                row["final_frame"] = proof_image(out / f"{i}.png", 50)
            meta = {"game_name": "test", "planned_mutations": 2, "planned_baselines": 0}
            publish(out, meta, [], cases, "SWEEP_FAILED")
            first = load_results(out)
            republish(out)
            self.assertEqual(first, load_results(out))
            self.assertEqual(first["cases"][1]["novelty"]["nearest_screen"], "Z")
            self.assertEqual(first["aggregate"]["coverage_curve"][-1]["cumulative_functions"], 1)
            report = (out / "REPORT.md").read_text(encoding="utf-8")
            self.assertIn("1 unique final screens", report)
            self.assertIn("duplicate, zero novelty", report)

    def test_contact_sheet_105_tiles(self):
        with TemporaryDirectory() as directory:
            out = Path(directory)
            cases = [{"id": f"D{i:03d}", "verdict": "PASS", "field": [i, "v"]} for i in range(105)]
            contact_sheet(out, cases)
            w, h, rows = decode(out / "contact_sheet.png")
            self.assertGreater(w / h, 1)
            self.assertLess(w / h, 2)
            self.assertGreaterEqual(w // TILE_W * (h // TILE_H), 105)
            self.assertTrue(any(b"\xff" * 6 in row for row in rows[-TILE_H:-TILE_H + 25]))


if __name__ == "__main__":
    unittest.main()
