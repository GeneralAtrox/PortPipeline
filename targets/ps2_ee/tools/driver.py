"""One workspace through the pipeline's own stages: prepare, translate, sandbox, judge, a wrong version, and Ghidra.

    py -3.12 targets/ps2_ee/tools/driver.py WORKSPACE --addr 002243d0,0019a400 [--ghidra]

--ghidra also imports the program and makes the catalogue (several minutes; the project stays in the workspace)."""
import argparse
import json
import os
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))


def need(truth, what):
    if not truth:
        raise SystemExit(f"FAILED: {what}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("workspace", type=Path)
    p.add_argument("--addr", required=True)
    p.add_argument("--ghidra", action="store_true")
    args = p.parse_args()
    os.environ["DECOMP_PROJECT"] = str(args.workspace.resolve())
    from core import agent, check, ghidra, judge_selfcheck, paths, translate_stage, tx_child
    from core.javalint import lint_inputs
    cfg = paths.config()
    need(not lint_inputs(paths.INPUTS.read_text()), "TcInputs lint")
    work = args.workspace.resolve()/"work"/f"driver{os.getpid()}.c"
    work.parent.mkdir(parents=True, exist_ok=True)
    total, addresses = 0, args.addr.split(",")
    for addr in addresses:
        meta, summary = ghidra.prepare(cfg, addr)
        need(summary, f"prepare {addr}: {meta.get('unsupported')}")
        info = translate_stage.translate(cfg, addr, work)
        need(info["ok"], f"translate {addr}: {info}")
        box, task = agent.build_sandbox(cfg, addr, meta, summary, work, "")
        need("PlayStation 2" in task and (box/"work.c").read_bytes() == work.read_bytes(), f"sandbox {addr}")
        result = check.run_check(cfg, addr, work)
        need(result["verdict"] == "PASS", f"judge {addr}: {result}")
        total += result["total"]
    need(len(addresses) < 2 or any(c.served >= 2 for group in tx_child._IDLE.values() for c in group), "kept translator")
    need(judge_selfcheck.before_run(lambda a: check.run_check(cfg, a, work), [addr], check), "judge self-check")
    good = work.read_text()
    work.write_text(good.replace("c->r[29] = sx(c->r[29] + ", "c->r[29] = sx(c->r[29] - ", 1))
    need(work.read_text() != good, "the last function given must move the stack pointer")
    result = check.run_check(cfg, addr, work, sets=("dev",))
    need(result["verdict"] == "FAIL" and result["failing"], f"wrong C was not rejected on its vectors: {result}")
    print(f"{len(addresses)} functions prepared, translated and judged on {total} vectors; a wrong version was rejected")
    work.unlink()
    if args.ghidra:
        ghidra.setup(cfg, force=True)
        rows = {f["addr"]: f for f in json.loads(paths.CATALOG.read_text())["functions"]}
        entries = [n.split() for n in (args.workspace/cfg["seed_entries"]).read_text().splitlines() if n.strip()]
        need(set(rows) == {e[0] for e in entries}, "the catalogue holds other functions than the entries file")
        off = [a for a, end, *_ in entries if rows[a]["size"] != int(end, 16) - int(a, 16)]
        need(not off, f"sizes differ: {off[:5]}")
        short = [a for a in rows if rows[a]["insns"]*4 != rows[a]["size"]]
        print(f"Ghidra catalogue: {len(rows)} functions with the entries' bounds; {len(short)} hold words Ghidra did not "
              f"decode as code, e.g. {short[:3]}")


if __name__ == "__main__":
    main()
