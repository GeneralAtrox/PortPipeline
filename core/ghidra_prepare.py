"""Per-function Ghidra preparation, target facts and queued bookmarks.

Nearest existing: core/ghidra.py owns project setup and slots and re-exports this preparation API.
"""
import os
import shutil
import threading

from . import (callee_drift, compare, ghidra_server, hw_ops, oracle_limits, oracle_stamp, paths, prepare_timing,
               ret_reg, sig_override, stack_uninit, strict_judge, sz_entry, target_hooks)
from .packet_split import split_packet, strip_status

_MARKS_LOCK = threading.Lock()
_FACTS_LOCK = threading.Lock()


def _hexes(values):
    return " ".join(f"{int(str(v), 16):08x}" for v in values)


def write_facts(cfg):
    """The target's calling convention and memory map (target.json "abi", "memory") as TcFacts reads them, plus the
    project's code ranges: state/target_facts/<content_name>.txt. Returns its path, or "-".
    Written once, never changed: a checkout (or a regress fixture) with another config gets another file, so no
    checkout rewrites the facts another checkout's Ghidra is about to read. One shared target_facts.txt let any
    checkout's config reach every other's prepares (Spawn 2026-10-21 05:48-06:52: oracle_deadline_s 450 from some
    checkout, every config 900, changed live harness 8c04a900). The stamp hashes the file Ghidra read."""
    text = facts_body(cfg)
    if text is None:
        return "-"
    folder = paths.STATE / "target_facts"
    out = folder / f"{paths.content_name({'facts': text.encode('utf-8')})}.txt"
    if paths.touch_held(paths._HELD, ("facts", str(out)), out):  # made and refreshed within TOUCH_S: nothing to do
        return str(out)
    with _FACTS_LOCK:
        if not out.exists():
            folder.mkdir(parents=True, exist_ok=True)
            tmp = folder / f".tmp-{out.stem}-{os.getpid()}-{threading.get_ident()}"
            tmp.write_text(text, encoding="utf-8")
            try:
                os.replace(tmp, out)
            except OSError:  # another process made it meanwhile (the same content) and a Ghidra has it open
                tmp.unlink(missing_ok=True)
        os.utime(out)
        paths.prune_unused(folder, out.name)
    return str(out)


def frame_lo(cfg):
    """The own frame bottom for cfg: entry r15 less "readable_frame_max" (readable_stack.frame_lo)."""
    from .compare import FRAME_MAX, SP, STACK_LO
    v = cfg.get("readable_frame_max", FRAME_MAX)
    return max(STACK_LO, SP - (int(v, 0) if isinstance(v, str) else int(v)))


def facts_body(cfg):
    """The facts file's text (write_facts writes it), or None when the target has no "abi"/"memory". Writes nothing:
    core/oracle_fresh computes today's oracle stamp from it without touching the project."""
    abi, mem = cfg.get("abi"), cfg.get("memory")
    if not abi or not mem:
        return None
    ret = abi["returns"]
    lines = [f"int_args {' '.join(abi['int_args'])}", f"float_args {' '.join(abi['float_args'])}",
             f"extra_inputs {' '.join(abi.get('extra_inputs_allowed', []))}",
             f"callee_saved {' '.join(abi['callee_saved'])}", f"return_int {ret['int']}", f"return_float {ret['float']}",
             f"return_int64_hi {ret['int64'][1]}", f"ram {_hexes(mem['ram'])}", f"entry_sp {_hexes([abi['entry_sp']])}",
             f"stack_lo {_hexes(mem['stack'][:1])}", f"return_sentinel {_hexes([abi['return_sentinel']])}",
             f"scratch {_hexes(mem['scratch'])}"]
    lines += [f"mmio {_hexes(r)}" for r in mem.get("mmio", [])]
    lines.append(f"code_ranges {paths.CODE_RANGES}")
    if cfg.get("fpscr_entry"):  # FPSCR at entry; "fpscr_model": model its RM and every field exactly (TcFpu)
        lines.append(f"fpscr_entry {_hexes([cfg['fpscr_entry']])}")
    if cfg.get("fpscr_model"):
        lines.append("fpscr_model 1")
    if cfg.get("param_summaries"):  # callee summaries decide the registers compared at calls (TcSum)
        lines.append("param_summaries 1")
    if cfg.get("readable_frame_max") is not None:  # the own frame bottom, the judge one (readable_stack.frame_lo)
        lines.append(f"frame_lo {frame_lo(cfg):08x}")
    if cfg.get("branch_coverage"):  # record branch directions (TcDirs; report only: the verdict's coverage grade)
        lines.append("branch_coverage 1")
    if cfg.get("targeted_vectors"):  # boundary-value vectors for branch directions no vector took (TcBound)
        lines.append("targeted_vectors 1")
    if cfg.get("boundary_vectors"):  # vectors at the compares' edges, operands equal or one apart (TcBound.Edges)
        lines.append("boundary_vectors 1")
    if cfg.get("tcout_tail_exports"):  # a tail jump passes on its jumper's callers' reads (TcOut.readAfter; Dreamcast)
        lines.append("tcout_tail_exports 1")
    if cfg.get("coverage_inputs"):  # constant-guided inputs in about a third of the vectors (TcGuide)
        lines.append("coverage_inputs 1")
    if cfg.get("ghidra_timeout_s"):  # vector generation stops (the function is refused) before Ghidra's timeout
        deadline = max(60, int(cfg['ghidra_timeout_s']) - 150)
        if cfg.get("oracle_work_per_s"):  # budgets in work, never the clock (DC TcBudget): the same harness under load
            lines.append(f"oracle_work_per_s {int(cfg['oracle_work_per_s'])}")
            lines.append(f"oracle_budget_s {deadline}")
        else:
            lines.append(f"oracle_deadline_s {deadline}")
        # a first pass out of time gets this long more for a rescue with loop counts cut (TcCount); config
        # oracle_rescue_s overrides it (0: none, the refusal fixture of the deadline itself)
        rescue = min(90, (int(cfg['ghidra_timeout_s']) - deadline) * 3 // 5)
        lines.append(f"oracle_rescue_s {int(cfg.get('oracle_rescue_s', rescue))}")
    reach = cfg.get("reach_calls") or {}
    if int(reach.get("runs") or 0) > 0:  # the reach pass: vectors for call sites no vector reached (TcReach)
        lines.append(f"reach_calls {int(reach['runs'])} {int(reach.get('seconds') or 150)}")
    if cfg.get("min_valid_vectors"):  # a set with fewer valid vectors gets a rescue pass (TcVectors)
        lines.append(f"min_valid {int(cfg['min_valid_vectors'])}")
    if cfg.get("fpu_state"):  # mode-switching functions: every float register, XMTRX and FPSCR mode are state
        lines.append("fpu_state 1")
    lines += strict_judge.facts_lines(cfg)  # the stricter judge's flags and write facts (none while all are off)
    lines += [f"sq_copy {c} {r} {s}" for c, regs in (cfg.get("sq_copy_callees") or {}).items() for r, s in regs.items()]  # TcSq.copies
    lines += [f"fixed_reg {n} {_hexes([v])}" for n, v in (cfg.get("fixed_regs") or {}).items()]  # kept fixed (PowerPC r2/r13)
    for lo, hi in cfg.get("global_ranges") or []:  # where vectors may randomise globals (the writable sections)
        lines.append(f"global_range {_hexes([lo, hi])}")
    return "\n".join(lines) + "\n"


def dev_vectors(cfg, addr, over=None):
    """The dev vector count for addr: config "vectors_dev", or state/vectors.json {addr: count} (a function whose edge case
    only the hidden set showed gets more). over: that file read once by a scan (oracle_fresh.Stamper), not per function."""
    over = paths.read_json(paths.STATE / "vectors.json") or {} if over is None else over
    return int(over.get(addr, cfg["vectors_dev"]))


def prepare(cfg, addr, on_line=None, stop_flag=None, slot_index=0, staging=None, timing=None):
    """Caller holds Ghidra slot `slot_index` (see slot()). Only slot 0 (the master) writes queued marks.

    staging: {"scripts": dir, "packet": dir, "harness": dir, "hints": file or None, "callees": dir} runs a trial with
    other oracle scripts into other folders, read-only and without marks (the watcher's sandboxed experiments).
    Callee records take the callees' own harness signatures from paths.HARNESS (staging: "callees", default the
    same; core/callee_drift.adopt).
    Each step is timed (core/prepare_timing: state/prepare_timing.jsonl; `timing`, a dict, receives the record)."""
    hook = target_hooks.get("prepare")  # a target whose harness is not Ghidra's (core/target_hooks)
    if hook and not staging:
        return hook(cfg, addr, on_line)
    clock = prepare_timing.Clock(addr, slot_index, staging)
    try:
        res = _prepare(cfg, addr, clock.watch(on_line), stop_flag, slot_index, staging, clock)
    except BaseException:
        clock.finish(timing, ok=False)
        raise
    clock.finish(timing)
    return res


def _swap_in(new, pairs):
    """Each (new folder, old folder) pair: the new one takes the old one's place. The old ones move aside into
    new/old first and come back if a rename fails (a file held open), so the function keeps one whole set."""
    moved = []
    try:
        for _, d in pairs:
            if d.exists():
                o = new / "old" / d.parent.name
                o.parent.mkdir(parents=True, exist_ok=True)
                os.replace(d, o)
                moved.append((d, o))
        for n, d in pairs:
            d.parent.mkdir(parents=True, exist_ok=True)
            os.replace(n, d)
    except OSError:
        for n, d in pairs:
            if d.exists() and not n.exists():  # already moved in: back out
                os.replace(d, n)
        for d, o in moved:
            os.replace(o, d)
        raise


SEED_OFFSET_ENV = "DP_SEED_OFFSET"


def vector_seed(addr, environ=None):
    """The vector generator's seed for a function: its address with the top bit cleared. Developer only: the
    environment variable DP_SEED_OFFSET (a decimal or 0x number, set by prepare_list --seed-offset) adds an offset, to
    re-run a check on other seeds. Unset or 0 gives the seed every earlier result used. Not a player or game setting."""
    off = int((environ if environ is not None else os.environ).get(SEED_OFFSET_ENV) or "0", 0)
    return (int(addr, 16) + off) & 0x7FFFFFFF


def _prepare(cfg, addr, on_line, stop_flag, slot_index, staging, clock):
    from .ghidra import _env, _headless, _stamp
    packet = paths.PACKETS / addr if not staging else staging["packet"]
    harness = paths.HARNESS / addr if not staging else staging["harness"]
    hints = paths.HINTS / f"{addr}.txt" if not staging else staging.get("hints")
    was = callee_drift.own_signature(paths.read_json(harness / "meta.json"))
    # Ghidra writes a new packet and harness under state/prepare_new/, and they take the old ones' place only once it
    # succeeded: a failed, timed-out or killed prepare keeps the old ones. A staging trial writes in place.
    new = None if staging else paths.STATE / "prepare_new" / f"{addr}.slot{slot_index}"
    out_packet, out_harness = (new / "packet", new / "harness") if new else (packet, harness)
    for d in [new] if new else [packet, harness]:
        shutil.rmtree(d, ignore_errors=True)
    inflight = paths.MARKS.with_suffix(".inflight")
    if slot_index == 0 and not staging:
        with _MARKS_LOCK:  # take the queued marks; new ones keep appending to MARKS meanwhile
            if paths.MARKS.exists():
                with open(inflight, "a", encoding="utf-8") as dst:
                    dst.write(paths.MARKS.read_text(encoding="utf-8"))
                paths.MARKS.unlink()
    marks = str(inflight) if slot_index == 0 and not staging and inflight.exists() else "-"
    seed, run_cfg = vector_seed(addr), oracle_limits.run_cfg(cfg, addr)  # run_cfg: its own time budget
    project = paths.GHIDRA_PROJECT if slot_index == 0 else paths.GHIDRA_SLOTS / f"slot{slot_index}"
    scripts = staging["scripts"] if staging else paths.sync_scripts()
    facts, ndev, hints = write_facts(cfg), dev_vectors(cfg, addr), hints if hints and hints.exists() else None
    if cfg.get("fsca_table"):  # TcPrepare refuses any other table; a stale one failed every prepare (c346302)
        paths.fsca_table()  # (the PowerPC targets' TcPrepare never reads it: a 1 MB read and hash a prepare saved)
    tc_args = [addr, str(out_packet), str(out_harness), str(ndev), str(cfg["vectors_hidden"]), str(seed),
               str(paths.FSCA_TABLE), marks, str(hints) if hints else "-", write_facts(run_cfg), compare.spin_arg(cfg, addr)]
    tc_args.append(hw_ops.arg(cfg, addr))  # script arg 11: the hardware ops project.json "hw_ops" lists (TcHw)
    if compare.run_flag(cfg, addr):  # script arg 12: the run flag project.json "run_flags" lists (TcCalls)
        tc_args.append(compare.run_flag_arg(cfg, addr))
    for k, arg in ((13, sz_entry.arg(cfg, paths, addr)), (14, oracle_limits.arg(cfg, addr)),  # FPSCR.SZ (TcFpscr.Sz), limits
                   (15, ret_reg.fret_arg(paths.STATE, addr))):  # callees to draw float results for (TcFret)
        tc_args += [] if arg == "-" else ["-"] * (k - len(tc_args)) + [arg]  # script args 13, 14 (TcCalls.limits), 15
    log_name = f"ghidra_prepare{'_staging' if staging else ''}_slot{slot_index}.log"
    try:
        if ghidra_server.serves(cfg, slot_index, staging):  # the slot's long-lived Ghidra (core/ghidra_server)
            out = ghidra_server.run(run_cfg, slot_index, project, scripts, _stamp(), tc_args, _env(cfg), on_line, stop_flag)
            clock.mark("exit")
            clock.wait_s = ghidra_server.waited()
            (paths.STATE / log_name).write_text(out, encoding="utf-8")
        else:
            out = _headless(run_cfg, [
                "-process", paths.config()["binary_path"].name, "-noanalysis", "-scriptPath", str(scripts),
                *([] if slot_index == 0 and not staging else ["-readOnly"]), "-postScript", "TcPrepare.java", *tc_args,
            ], log_name, on_line=on_line, stop_flag=stop_flag, project=project, clock=clock)
        if marks != "-":
            inflight.unlink()  # only reached when Ghidra succeeded; otherwise they are retried next time
        strip_status(out_packet)  # the status plate is the Ghidra project's, not the function's (core/packet_split)
        split_packet(out_packet)
        clock.mark("split_packet")
        meta = paths.read_json(out_harness / "meta.json")
        if meta is None:
            raise RuntimeError("TcPrepare produced no meta.json:\n" + "\n".join(out.splitlines()[-25:]))
        if new:
            _swap_in(new, [(out_packet, packet), (out_harness, harness)])
    finally:
        if new:
            shutil.rmtree(new, ignore_errors=True)
    # callee records take the callees' own harness signatures (Ghidra's view of a callee can be stale: callee_drift)
    callee_drift.adopt(meta, callee_drift.Signatures((staging or {}).get("callees") or paths.HARNESS))
    clock.mark("adopt")
    # batch 27: a names entry's raw_ret (core/sig_override); frame words read before any write (core/stack_uninit)
    sig_override.apply_from_names(meta, addr, paths.ROOT / "readable" / "names")
    clock.mark("sig_override")
    uninit = target_hooks.get("uninit_stack")  # SH-4 asm by default (core/target_hooks)
    meta["uninit_stack"] = uninit(packet, meta) if uninit else stack_uninit.scan_packet(packet, callees=meta.get("callees") or [])
    clock.mark("stack_uninit")
    meta["oracle_stamp"] = oracle_stamp.stamp(cfg, addr, scripts, facts, hints, ndev, cfg["vectors_hidden"])
    paths.write_json(harness / "meta.json", meta)  # once, stamp included (oracle_stamp.record's bytes, one write fewer)
    clock.mark("oracle_stamp")
    if not staging and was and was != callee_drift.own_signature(meta):  # its callers' records of it are stale now
        meta["stale_callers"] = callee_drift.callers_left_stale(paths.HARNESS, addr, meta["signature"])
    return meta, paths.read_json(harness / "oracle_summary.json")


def queue_mark(addr, status, note):
    """Queue a bookmark + plate comment, written into the Ghidra project on the next prepare run."""
    paths.STATE.mkdir(parents=True, exist_ok=True)
    with _MARKS_LOCK, open(paths.MARKS, "a", encoding="utf-8") as f:
        f.write(f"{addr}\t{status}\t{note}\n")
