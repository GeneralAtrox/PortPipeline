"""Core's hooks for the PlayStation 2: vectors and expected answers come from the Python reference, not from Ghidra."""
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
if str(ROOT.parents[1]) not in sys.path:
    sys.path.insert(0, str(ROOT.parents[1]))

from targets.ps2_ee import ee_bounds, ee_compare, ee_image  # noqa: E402
from targets.ps2_ee.ee_agent import build_sandbox  # noqa: E402,F401
from targets.ps2_ee.ee_check import run_check  # noqa: E402,F401
from targets.ps2_ee.eetranslate.cfg import discover  # noqa: E402
from targets.ps2_ee.eetranslate.emit import heads  # noqa: E402
from targets.ps2_ee.eetranslate.lower import check  # noqa: E402


def oracle_files():
    """What decides a harness. The translator's own C lowering is not in it, its control-flow reader is."""
    files = [*ROOT.glob("eeref/*.py"), ROOT/"eetranslate/cfg.py", ROOT/"eetranslate/decode.py", ROOT/"ee_compare.py",
             ROOT/"ee_steer.py", ROOT/"ee_image.py", ROOT/"ee_bounds.py", ROOT/"hooks.py"]
    return {p.relative_to(ROOT).as_posix(): p for p in files}


def stamp_scope(cfg, addr, scope):
    return True


def uninit_stack(packet, meta):
    return []      # every byte a vector's run reads is one of its inputs


def prepare(cfg, addr, on_line=None):
    from core import ghidra, paths
    harness, packet = paths.HARNESS/addr, paths.PACKETS/addr
    meta = dict(addr=addr, name=f"fn_{addr}", signature=f"void fn_{addr}(Cpu *c)", ret="void", params=[], callees=[])
    start = int(addr, 16)
    try:
        image = ee_image.load(cfg["binary_path"])
        end = ee_bounds.end_of(cfg, paths.ROOT, image, start)
        nodes, tables = discover(image, start, end)
        for ins in nodes.values():
            check(ins)
    except ValueError as error:
        return dict(meta, unsupported=str(error)), None
    harness.mkdir(parents=True, exist_ok=True)
    packet.mkdir(parents=True, exist_ok=True)
    (packet/"asm.txt").write_text("".join(f"{i.pc:08x}  {i.word:08x}  {i}\n" for i in nodes.values()))
    meta["end"] = f"{end:08x}"
    marks, gp = heads(nodes, tables), ee_compare.find_gp(image)
    hits, vectors, expected, summary = set(), {}, {}, dict(blocks_total=len(marks))
    for index, name in enumerate(("dev", "hidden")):
        seed = ghidra.vector_seed(addr) + 100000*index
        count = ee_compare.enough(cfg["vectors_" + name], len(marks))
        rows, visited, dropped = ee_compare.suite(image, start, end, seed, count, gp)
        hits |= visited
        vectors[name], expected[name] = [v for v, _ in rows], [e for _, e in rows]
        summary[name + "_valid"] = len(rows)
        summary["blocks_hit_" + ("all" if index else "dev")] = len(hits & marks)
        summary[name + "_dropped"] = dropped
    for name, data in (("meta.json", meta), ("vectors.txt", vectors), ("expected.txt", expected),
                       ("oracle_summary.json", summary)):
        (harness/name).write_text(json.dumps(data))
    return meta, summary
