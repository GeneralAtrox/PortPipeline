"""Judge compile-time native_c entries against existing DP harnesses (Windows x64).

python tools/native_c_judge.py xbox GAME/port/native_c/manifest.json --static
python tools/native_c_judge.py dc MANIFEST --workspace WS --image BIN --pc 8c010838
WS/harness/PC/ contains meta.json, vectors.txt (or vectors.vec), expected.txt.
--vectors selects another kit-format .vec file for one PC. Expected IDs must
match exactly. Xbox requires clocks.json keyed by decimal vector id with
{"ticks": N, "rdtsc": N, "calls": N}, or --reference-c (xb_fn_PC translation).
Counts start at zero just inside the entry. One deterministic TSC unit per
guest read. No tolerance. SH-4/PPC use the oracle CALL stream as their clock.
Use --include and --support for required generated headers / port dependencies.
Static mode is an audit only. Never run untrusted C.

Nearest existing: core/check.py judges translation units, not manifest entries.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "port/tools"), str(ROOT / "tools")]
import native_c_manifest as manifest
from core import compare, ret_reg, toolcfg
from merge_rules import hooks
from targets.gamecube_ppc import ppc_compare
from targets.x86_core.tools import slice_compare
from tools import native_c_runner as runner

ALIGN = {"dc": 2, "gc": 4, "xbox": 1}
BAN = re.compile(r"\b(?:\w+_(?:trial|state_add|hook_add|hook_register|register_hook)|port_hook_call|"
                 r"VirtualProtect(?:Ex)?|WriteProcessMemory|DetourAttach|MH_CreateHook)\b", re.I)
DEFINITION = re.compile(r"\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{")


def audit(path, console, check_lines=False, game_id=None, sha256=None):
    root = path.parent.resolve()
    spec = manifest.load(path, alignment=ALIGN[console], game_id=game_id, binary_sha256=sha256)
    functions = spec["functions"]
    if ("expected_xex_sha256" in spec or (console != "dc" and "defines" in spec)
            or any("@" in pc or not isinstance(s, str) for pc, s in functions.items())):
        raise ValueError("expected flat PCs and C symbols with this console's manifest fields")
    if "tick_rate" in spec:
        if console == "gc":
            manifest.simulation_rates(spec["tick_rate"], 30, manifest.RATES)
        elif console == "dc":
            manifest.simulation_rates(spec["tick_rate"], 60)
    if console == "dc":
        def physical(a):
            return 0x8c000000 | (a & 0xffffff) if a >> 26 in (3, 35, 43) else a
        if (len({physical(int(k, 16)) for k in functions}) != len(functions)
                or len(set(functions.values())) != len(functions)):
            raise ValueError("duplicate physical PC or symbol")
    sources = manifest.sources(root, spec)
    files = set(sources) | {p.resolve() for p in root.rglob("*") if p.suffix.lower() in hooks.CODE - {".c"}}
    code, definitions, problems = {}, set(), []
    for p in sorted(files):
        if root not in p.parents:
            raise ValueError(f"outside native_c: {p}")
        name = "native_c/" + p.relative_to(root).as_posix()
        text = p.read_text(encoding="utf-8-sig")
        if check_lines and len(text.splitlines()) > 400:
            problems.append(f"{name}: >400 lines")
        code[name] = re.sub(r"\\\n", "", text)
        clean = hooks.clean_code(code[name])
        if m := BAN.search(clean):
            problems.append(f"{name}: forbidden {m[0]}")
        definitions.update(DEFINITION.findall(clean))
    # Common PPC thunk idiom: NAME(pc, ...) emits void prefix_##pc(...).
    clean = "\n".join(map(hooks.clean_code, code.values()))
    for macro, _, prefix in re.findall(
            r"#\s*define\s+(\w+)\((\w+),[^\n]*?\bvoid\s+(\w+)\s*##\s*\2\b", clean):
        definitions.update(prefix + pc for pc in re.findall(
            rf"(?m)^\s*{macro}\s*\(\s*([0-9A-Fa-f]{{8}})\s*,", clean))
    if check_lines and len(path.read_text(encoding="utf-8-sig").splitlines()) > 400:
        problems.append("manifest.json: >400 lines")
    if console == "dc" and re.search(r"\(\s*DcAround\s*\)", clean):
        problems.append("Dreamcast hook binding")
    counts, errors = hooks.scan(code)
    problems.extend(errors)
    problems.extend(f"{p}: hook/patch {call[:100]}" for p, call, _ in counts)
    names = set(functions.values()) | {spec[k] for k in ("on_init", "on_reset") if k in spec}
    if missing := names - definitions:
        problems.append(f"missing C definitions: {', '.join(sorted(missing))}")
    if problems:
        raise ValueError("\n".join(problems))
    return spec, sources


def ids(path, base=10):
    values = [int(line.split()[1], base) for line in path.read_text(encoding="ascii").splitlines()
              if line.startswith("V ")]
    if not values or len(set(values)) != len(values):
        raise ValueError(f"{path}: empty or duplicate vector IDs")
    return values


def check_clock(expected, actual, label):
    if not isinstance(expected, dict) or not expected or set(expected) != set(actual):
        raise ValueError(f"{label}: missing or extra clock evidence")
    for key, want in expected.items():
        got = actual[key]
        if any(type(v) is not int or v < 0 for v in (want, got)) or want != got:
            raise ValueError(f"{label}: {key} delta expected {want}, got {got}")


def xb_references(pc, inputs, harness, meta):
    ref = harness / "expected.txt"
    ghidra = harness / "expected_ghidra.txt"
    if "ghidra" in meta.get("references", []) and not ghidra.exists():
        raise ValueError("missing Ghidra answer key")
    if "xb_oracle" in meta:
        code = "from targets.x86_core.tools.kit_harness import oracle_hash; print(oracle_hash())"
        with TemporaryDirectory(prefix="nc-stamp-") as d:
            if runner.kit_python(Path(d), "xbox_x86", code).strip() != meta["xb_oracle"]:
                raise ValueError("stale xbref harness, prepare again")
    records = []
    for file in [ref, ghidra] if ghidra.exists() else [ref]:
        data = slice_compare.parse(file)
        if set(data) != {pc} or set(ids(file)) != set(inputs) or set(data[pc]["v"]) != set(inputs):
            raise ValueError(f"{file}: Xbox function/vector IDs differ")
        records.append(data[pc]["v"])
    result = slice_compare.judge_vectors(records[-1], records[0], None, Counter())
    if result["refdis"] or not result["counted"]:
        raise ValueError((result["refdis"] or ["no valid Xbox vectors"])[0])
    counted = set(result["counted"])
    summary = harness / "oracle_summary.json"
    if summary.exists():
        boundary = int(json.loads(summary.read_text(encoding="utf-8"))["dev_count"])
        dev = sum(i < boundary for i in counted)
        if min(dev, len(counted) - dev) < int(toolcfg.load(ROOT)["min_valid_vectors"]):
            raise ValueError("too few valid Xbox dev or hidden vectors")
    if len(counted) < len(inputs):
        print(f"{pc}: excluded {len(inputs) - len(counted)} invalid reference vectors: {result['bad']}")
    return records[0], records[-1], [i for i in inputs if i in counted]


def xb_results(pc, references, out, clocks):
    expected, ghidra, inputs = references
    data = slice_compare.parse(out)
    if set(data) != {pc} or ids(out) != inputs:
        raise ValueError("Xbox runner function/vector IDs differ")
    actual = data[pc]["v"]
    result = slice_compare.judge_vectors(ghidra, expected, actual, Counter(), ids=inputs)
    if result["refdis"] or result["fails"]:
        raise ValueError((result["refdis"] or list(result["fails"].values()))[0])
    if set(result["counted"]) != set(inputs):
        raise ValueError(f"unjudged Xbox vectors: {result['bad']}")
    if len(clocks) != len(inputs):
        raise ValueError("missing Xbox clock samples")
    samples = {}
    for i, sample in zip(inputs, clocks):
        if (expected[i]["x"] is None) != (actual[i]["x"] is None):
            raise ValueError(f"vector {i}: missing XMM state")
        ticks, rdtsc, calls = sample
        check_clock({"calls": len(expected[i]["calls"])}, {"calls": calls}, f"vector {i}")
        samples[str(i)] = dict(ticks=ticks, rdtsc=rdtsc, calls=calls)
    return samples


def tc_results(console, inputs, vectors, harness, out, meta, image, clocks):
    comp = compare if console == "dc" else ppc_compare
    ctx = {"frame_lo": compare.caller_visible_lo()} if console == "dc" else {}
    if console == "dc" and (ctx["frame_lo"] != 0x8cff0000 or compare.WORD != "<I"):
        raise ValueError("core.compare bound to a different CPU workspace")
    if console == "gc" and len(clocks) != len(inputs):
        raise ValueError("missing GameCube clock samples")
    if console == "gc":
        image = comp.dol_sections(image)
    vecs = comp.parse_vectors(vectors)
    expected = harness / "expected.txt"
    if any(set(ids(path)) != set(inputs) for path in (expected, out)):
        raise ValueError("reference or runner vector IDs differ")
    exp, act = comp.parse_results(expected), comp.parse_results(out)
    for index, i in enumerate(inputs):
        e, a = exp[i], act[i]
        if (not e["done"] or e["faults"] or "crash" in e or e.get("coderead")
                or e["set"] != vecs[i]["set"] or a["set"] != e["set"]):
            raise ValueError(f"vector {i}: invalid reference or mismatched set")
        check_clock({"tc_call": len(e["calls"])}, {"tc_call": len(a["calls"])}, f"vector {i}")
        if console == "gc":
            calls, bias = clocks[index]
            check_clock(dict(gc_calls=len(e["calls"]), poll_bias=0),
                        dict(gc_calls=calls, poll_bias=bias), f"vector {i}")
        if diffs := comp.compare_vector(meta, image, vecs[i], e, a, **ctx):
            raise ValueError(f"vector {i}: {' | '.join(diffs[:4])}")


def judge(console, pc, spec, sources, workspace, image, *, vectors=None, reference_c=None,
          includes=(), support=()):
    harness = workspace / "harness" / pc
    if vectors is None:
        vectors = harness / "vectors.txt"
        if not vectors.exists():
            vectors = harness / "vectors.vec"
    inputs = ids(vectors, 16 if console == "xbox" else 10)
    meta = json.loads((harness / "meta.json").read_text(encoding="utf-8"))
    if not isinstance(meta, dict) or meta.get("unsupported") or int(meta.get("addr", pc), 16) != int(pc, 16):
        raise ValueError(f"{pc}: unsupported or wrong harness")
    meta = ret_reg.judged(meta, ret_reg.listed(workspace / "state"), pc)
    if console == "xbox":
        references = xb_references(pc, inputs, harness, meta)
        inputs = references[-1]
        if not reference_c:
            evidence = json.loads((harness / "clocks.json").read_text(), object_pairs_hook=manifest.unique)
        else:
            with TemporaryDirectory(prefix="nc-ref-") as d:
                tmp = Path(d)
                runner.build(tmp, console, pc, "xb_fn_" + pc, meta, [reference_c], {}, includes)
                out, clocks = runner.execute(tmp, console, workspace, image, vectors, inputs)
                evidence = xb_results(pc, references, out, clocks)
    with TemporaryDirectory(prefix="nc-judge-") as d:
        tmp = Path(d)
        runner.build(tmp, console, pc, spec["functions"][pc], meta, [*sources, *support],
                     spec.get("defines", {}), includes)
        out, clocks = runner.execute(tmp, console, workspace, image, vectors, inputs)
        if console == "xbox":
            actual = xb_results(pc, references, out, clocks)
            if set(evidence) != set(actual):
                raise ValueError("clock vector IDs differ")
            for key in actual:
                check_clock(evidence[key], actual[key], f"vector {key}")
        else:
            tc_results(console, inputs, vectors, harness, out, meta, image.read_bytes(), clocks)
    return len(inputs)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("console", choices=ALIGN)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--check-lines", action="store_true")
    parser.add_argument("--game-id")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--static", action="store_true")
    mode.add_argument("--workspace", type=Path)
    parser.add_argument("--image", type=Path, help="workspace image.bin, SH-4 binary or DOL")
    parser.add_argument("--binary", type=Path, help="original executable to verify manifest sha256")
    parser.add_argument("--pc", help="one hex PC (default all)")
    parser.add_argument("--vectors", type=Path)
    parser.add_argument("--reference-c", type=Path)
    parser.add_argument("--unit", action="append", default=[], type=Path,
                        help="for --pc, compile only these manifest sources (relative to native_c)")
    parser.add_argument("--include", action="append", default=[], type=Path)
    parser.add_argument("--support", action="append", default=[], type=Path)
    args = parser.parse_args(argv)
    if args.unit and not args.pc:
        parser.error("--unit requires --pc")
    if (args.vectors or args.reference_c) and not args.pc:
        parser.error("--vectors and --reference-c require --pc")
    if args.reference_c and args.console != "xbox":
        parser.error("--reference-c is for Xbox")
    if args.static and (args.pc or args.image or args.support or args.include):
        parser.error("--static cannot run vectors")
    try:
        binary = args.binary
        if args.workspace and args.console != "xbox":
            binary = binary or args.image or args.workspace / "image.bin"
        digest = hashlib.sha256(binary.read_bytes()).hexdigest() if binary else None
        spec, sources = audit(args.manifest, args.console, args.check_lines, args.game_id, digest)
        print(f"STATIC {len(spec['functions'])} entries, {len(sources)} sources, 0 hooks/patches")
        if args.static:
            return 0
        if args.unit:
            units = {(args.manifest.parent / p).resolve() for p in args.unit}
            if not units.issubset(sources):
                raise ValueError("--unit outside manifest sources")
            sources = sorted(units)
        ws = args.workspace.resolve()
        image = (args.image or ws / "image.bin").resolve()
        pcs = [f"{int(args.pc, 16):08x}"] if args.pc else list(spec["functions"])
        if not pcs or not set(pcs) <= spec["functions"].keys():
            raise ValueError("no matching manifest entries")
        for pc in pcs:
            n = judge(args.console, pc, spec, sources, ws, image,
                      vectors=args.vectors.resolve() if args.vectors else None,
                      reference_c=args.reference_c.resolve() if args.reference_c else None,
                      includes=[d.resolve() for d in args.include], support=[p.resolve() for p in args.support])
            print(f"PASS {pc} {n} vectors")
        return 0
    except (ValueError, RuntimeError, OSError, KeyError, TypeError, IndexError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
