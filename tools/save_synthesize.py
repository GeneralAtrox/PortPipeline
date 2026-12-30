"""Build profiles from one fresh save. Each profile gets a separate mount directory.

Nearest existing: tools/save_sweep.py - replay-gated exports, without fresh-save profile selection.

--base overrides base_saves.fresh_s0. Declare unlock/progression fields with
role "unlock" or "progression" and values, table or max, or provide explicit
profiles.<name>.set. per_scene uses diverse_plan. fuzz_negative deliberately
breaks one payload checksum (or magic byte) while retaining the outer envelope.
"""
import argparse
import json
import re
import tempfile
from pathlib import Path

import save_layers
from save_sweep_diverse import generate
from save_sweep_schema import Grammar, digest, offset, require, verify_disc_files
from save_sweep_seal import seal

PROFILES = ("unlock_all", "per_scene", "max_progression_safe", "fuzz_negative")


def upper(grammar, name, rule):
    values = rule.get("values", rule.get("domain"))
    if "table" in rule:
        table = grammar.tables[rule["table"]]
        if isinstance(table, dict) and rule["type"].startswith(("u", "s", "int")):
            table = list(map(int, table))
        values = list(table) if values is None else [v for v in values if v in table]
    if values is None:
        require("max" in rule, f"{name} needs an explicit upper bound")
        return rule["max"]
    legal = [v for v in values if type(v) in (float, int) and rule.get("min", v) <= v <= rule.get("max", v)]
    require(legal, f"{name} needs a nonempty numeric domain")
    return max(legal)


def profile_changes(grammar, profile):
    explicit = grammar.schema.get("profiles", {}).get(profile)
    if explicit is not None:
        return explicit["set"]
    changes = {}
    for name, rule in grammar.fields.items():
        role = rule.get("role")
        if not role and rule.keys() & {"values", "max", "table", "domain"}:
            if re.search(r"(^|_)unlock(ed|s)?(_|$)", name):
                role = "unlock"
            elif re.search(r"^(level|hp|mp|money|currency|xp|experience|gold)(_|$)", name):
                role = "progression"
        if role == "unlock" and profile == "unlock_all":
            changes[name] = upper(grammar, name, rule)
        elif role == "progression" and profile == "max_progression_safe":
            changes[name] = upper(grammar, name, rule)
    return changes


def negative(grammar, raw):
    data = bytearray(raw)
    payload = [r for r in grammar.checksums if r.get("layer", "payload") == "payload" and r["algorithm"] != "none"]
    if payload:
        at = offset(payload[-1]["target"])
    else:
        magic = grammar.format.get("magic_checks", [])
        require(magic and not grammar.is_json, "negative profile needs a payload checksum or magic")
        at = offset(magic[0]["offset"])
    data[at] ^= 1
    for check in grammar.checksums:
        if check.get("layer") == "container":
            seal(data, check, offset, grammar.directory)
    return bytes(data), at


def cases(grammar, base, data, raw, profiles):
    for profile in profiles:
        if profile == "per_scene":
            plan = grammar.schema.get("diverse_plan", {})
            require(plan.get("primary") or grammar.format.get("scene_fields"), "missing scene domain")
            mutations, stats = generate(grammar, {base: (data, raw)}, include_baseline=True)
            require(stats["covered"] == stats["legal"], "case limit prevents full scene coverage")
            for row in mutations:
                yield {**row, "id": "per_scene_" + row["id"]}, grammar.encode(grammar.changed(data, row))
        elif profile == "fuzz_negative":
            bad, at = negative(grammar, raw)
            yield dict(id=profile, base=base, invalid_offset=at), bad
        else:
            changes = profile_changes(grammar, profile)
            require(changes, f"no bounded fields for {profile}")
            row = dict(id=profile, base=base, set=changes)
            yield row, grammar.encode(grammar.changed(data, row))


def synthesize(path, out, source=None, profiles=None, iso=None, game_dir=None):
    from save_sweep import prepare_save
    schema = json.loads(path.read_bytes())
    require(not schema.get("draft"), "bind the discovery draft before synthesis")
    grammar = Grammar(schema, path.parent)
    grammar.game_dir = (game_dir or path.parent / schema.get("game_dir", ".")).resolve()
    baselines = schema.get("base_saves", {})
    base = next(iter(baselines)) if len(baselines) == 1 else "fresh_s0"
    if source is None:
        require(base in baselines, "select a single fresh baseline using --base")
        source = grammar.game_dir / baselines[base]
    verify_disc_files(schema, grammar.game_dir, iso)
    raw, original_hash = save_layers.load(grammar, base, source)
    data = grammar.validate_base(raw)
    if not profiles:
        profiles = [p for p in ("unlock_all", "max_progression_safe") if profile_changes(grammar, p)]
        if grammar.format.get("scene_fields") or schema.get("diverse_plan", {}).get("primary"):
            profiles.append("per_scene")
        if grammar.format.get("magic_checks") or any(
                c["algorithm"] != "none" and c.get("layer", "payload") == "payload" for c in grammar.checksums):
            profiles.append("fuzz_negative")
    require(profiles and set(profiles) <= set(PROFILES), "no applicable profiles")
    require(not out.exists(), "output directory already exists")
    out.parent.mkdir(parents=True, exist_ok=True)
    report = dict(base_sha256=original_hash, cases=[])
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        root = Path(tmp) / "profiles"
        for row, edited in cases(grammar, base, data, raw, profiles):
            if grammar.layers:
                edited = grammar.layers[base].outer(edited)
            if "invalid_offset" in row:
                try:
                    grammar.validate_base(edited)
                except ValueError:
                    pass
                else:
                    raise ValueError("negative witness passed validation")
            else:
                grammar.validate_base(edited)
            folder = root / row["id"]
            folder.mkdir(parents=True)
            prepare_save(grammar, folder, edited, base)
            report["cases"].append(dict(**row, file_sha256=digest(edited)))
        (root / "manifest.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        root.rename(out)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--schema", type=Path, required=True)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--game-dir", type=Path)
    parser.add_argument("--iso", type=Path)
    parser.add_argument("--profile", choices=PROFILES, action="append")
    args = parser.parse_args()
    result = synthesize(args.schema, args.out, args.base, args.profile, args.iso, args.game_dir)
    print(f"wrote {len(result['cases'])} profiles to {args.out}")


if __name__ == "__main__":
    main()
