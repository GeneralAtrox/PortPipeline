"""The translator stage (core/translate_stage, docs/TRANSLATOR_STAGE.md) over the harnesses a workspace already has:
what the stage would have done for each function, and with --record what a worker does at a translated PASS. Never
starts Ghidra (its prepare and slot raise here): only functions with harness/ADDR/meta.json are tried, and one
whose oracle made too few valid vectors is reported NOVECTORS untried (a worker skips it before any attempt; tools/wave_game.py re-prepares it once, wider, then marks it NEEDS_INPUTS). Each
row says whether its harness is current (core/oracle_fresh.scan) or what a prepare now would change.

usage: python tools/bounded.py 3600 python tools/translate_backlog.py --project WS [--only a,b | @FILE | --follow FILE]
           [--jobs N] [--procs P] [--record [--rejudge] | --keep DIR] [--json OUT] [--rows TSV] [--history TSV]
       python tools/translate_backlog.py --project WS --merge-from JSON
  --follow  the functions come from FILE as lines are appended to it, until a line END: each is judged as it comes
            (once per run; one with no harness/ADDR/meta.json is skipped), its harness checked when its judge starts,
            not at the run's start (tools/wave_game.py streams its prepares' harnesses here)
  --jobs    translate+judge jobs at once (default: sized to the machine, tools/machine_size.plan, printed)
  --procs   judge processes the jobs are spread over (default config "judge_procs", 4, more past 8 jobs a process; 1 = one process as before; never more than --jobs): the list split
            into P parts, P children of jobs/P threads, their rows merged back (tools/judge_split.py)
  Without --record the attempts' runs/ and build/ go to a folder of the tool's own (removed at the end; --keep DIR
  keeps them there), not the workspace's build/ADDR/official, which a live worker uses too: no private copy needed.
  --record  a PASS of a function not yet matched, on a current harness and not unsupported, is finished as a worker
            finishes it (core/job.finish: matched/ADDR.c, proof gates, ledger "source": "translated"; the row's
            earlier attempts kept); a FAIL is kept in the row's "translated_fail" (core/translate_stage), so the
            job does not translate and judge the same C again on the same inputs. Refused while the project's
            server answers (the server owns the ledger): run it on a private copy, or with the server stopped.
  --rejudge  with --record: a translated match that no longer passes leaves matched (tools/rejudge_matched). A NOVECTORS row
            of xbox_x86 says how many starting vectors were drawn and how many the generator dropped, per function and per run
  --json    one row per function: verdict, translate_s, judge_s, the first differences or why there was no C, and the
            ledger's agent figures for it before this run (attempts, tokens, cost, agent seconds), for comparison.
  --rows    appends one short line per function to TSV as soon as it is judged (a run killed part way keeps them): addr, verdict, stage, harness, why (the translator's reason,
            or the FAIL's summary and first lint, build, run or diff line, at most 300 characters): onboard_gaps groups them
  --history  appends one line for the run to TSV (when, record or judge, workspace, judged, pass, fail, seconds): onboard_gaps.append_history
  config "ledger_save_s" (default 5; 0: every pass, as before 2026-11-29): with --record the ledger is written at most every that many seconds,
            at the run's end and on an error or interrupt; a hard kill loses the last rows' ledger entries (judged again)
  Every run also merges its verdicts into state/translator_verdicts.json (the dashboard's view of progress).
  --merge-from  judges nothing: merges another run's --json rows (a side workspace judged elsewhere) into WS's verdicts file
"""
import argparse
import concurrent.futures as cf
import json
import os
import pathlib
import shutil
import sys
import tempfile
import threading
import time

import judge_platform  # who judged, when it was not MSVC on Windows
import tool_fault  # a failure of the test tools is never a verdict
import spot_stop  # AWS take-back: no further function is started once the watcher asks (tools/spot_stop.py)

TOOL = pathlib.Path(__file__).resolve().parents[1]


SAVE_SHARE = 0.02  # of a core a process's timed saves may take (Dynamite Cop's 10 MB ledger: 0.23 CPU-s a save, 4 every 5 s)


class O:
    """Just what core/translate_stage.attempt, core/job.judge and core/job.finish use of an Orchestrator.

    save: with config "ledger_save_s" 0 every call writes the ledger, as before; above 0 (5 by default) a call only marks
    it changed, and the write happens at most that often (a timer thread), at the end of the run and in a finally on an
    error or interrupt (close); the wait is longer when a save costs more than SAVE_SHARE of a core over it (a big ledger read,
    merged and written whole). A verdict then reaches the disk up to that many seconds late, and a hard kill loses
    those rows (their functions are judged again by the next run); the --rows lines are still written per function."""

    def __init__(self, paths, filelock, cfg):
        self.paths, self.filelock, self.cfg = paths, filelock, cfg
        self.ledger, self.base = filelock.load_rows(paths.LEDGER, {"loop": False, "functions": {}})
        self.lock, self.proof_states = threading.RLock(), {}
        self.every, self.dirty, self.done = float(cfg.get("ledger_save_s") or 0), False, threading.Event()
        self.saves, self.cost = 0, 0.0
        if self.every > 0:
            threading.Thread(target=self._timer, daemon=True).start()

    def rec(self, addr):
        with self.lock:
            return self.ledger["functions"].setdefault(addr, {"addr": addr, "status": "queued", "attempts": []})

    def save(self):
        with self.lock:
            if self.every > 0:
                self.dirty = True
            else:
                self._write()

    def _write(self):
        with self.lock:  # merged with what other processes saved since (filelock.save_rows)
            t0 = time.thread_time()
            self.base = self.filelock.save_rows(self.paths.LEDGER, self.ledger, self.base)
            self.dirty, self.saves, self.cost = False, self.saves + 1, time.thread_time() - t0

    def _timer(self):  # a save reads, merges and writes the whole ledger: at most SAVE_SHARE of a core on it
        while not self.done.wait(max(self.every, self.cost / SAVE_SHARE)):
            if self.dirty:
                self._write()

    def close(self):
        """The last batched rows to disk (a no-op when every pass was written at once)."""
        self.done.set()
        if self.dirty:
            self._write()

    def log(self, msg):
        print(f"{msg}\n", end="", flush=True)  # one write: another thread's text cannot land between the line and its newline


class Probe:
    """An O whose rec is a scratch row: the attempt's own writes stay out of the ledger."""

    def __init__(self, o):
        self.cfg, self.log, self.row = o.cfg, o.log, {"status": "queued", "attempts": []}

    def rec(self, addr):
        return self.row

    def save(self):
        pass


class W:
    id, stop_reason = 0, "stopped"

    def __init__(self):
        self.stop_flag = threading.Event()

    def set_phase(self, *a):
        pass


def agent_figures(rec):
    """The agent's own attempts in a ledger row (attempt 0 imports, earlier C and translations left out)."""
    atts = [a for a in (rec or {}).get("attempts") or [] if a.get("model") not in ("import", "previous", "translated")]
    return {"status": (rec or {}).get("status"), "agent_attempts": len(atts),
            "agent_tokens_in": sum(a.get("tokens_in") or 0 for a in atts),
            "agent_tokens_out": sum(a.get("tokens_out") or 0 for a in atts),
            "agent_cost_usd": round(sum(a.get("cost_usd") or 0 for a in atts), 6),
            "agent_s": round(sum(a.get("duration_s") or 0 for a in atts), 1)}


def no_ghidra(*a, **k):
    raise RuntimeError("translate_backlog never starts Ghidra")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--project", required=True)
    ap.add_argument("--only", default="")
    ap.add_argument("--follow", default="")
    ap.add_argument("--jobs", type=int, default=0)
    ap.add_argument("--record", action="store_true")
    ap.add_argument("--rejudge", action="store_true")
    ap.add_argument("--keep", default="")
    ap.add_argument("--json", default="")
    ap.add_argument("--rows", default="")
    ap.add_argument("--history", default="")
    ap.add_argument("--merge-from", default="")
    ap.add_argument("--procs", type=int, default=0)
    ap.add_argument("--child", action="store_true", help=argparse.SUPPRESS)  # one of tools/judge_split.py's processes
    a = ap.parse_args()
    import rows_check
    a.rows_from = rows_check.size(a.rows)  # the --rows file as this run found it: the end-of-run check reads from here
    if a.merge_from:
        os.environ["DECOMP_PROJECT"] = str(pathlib.Path(a.project).resolve())
        sys.path[:0] = [str(TOOL), str(TOOL / "tools")]
        from core import paths
        d = json.loads(pathlib.Path(a.merge_from).read_text(encoding="utf-8"))
        keep_verdicts(paths, d["translator"], d["rows"])
        print(f"{paths.ROOT.name}: merged {len(d['rows'])} verdicts from {d.get('workspace')} into state/translator_verdicts.json")
        return
    if not a.jobs:  # sized to this machine (tools/machine_size; no Ghidra runs here)
        sys.path.insert(0, str(TOOL / "tools"))
        import machine_size
        p = machine_size.plan(ghidra=False, gated=True)
        a.jobs = max(1, p["jobs"])  # no room even for one: one all the same, said in why
        machine_size.say("translate_backlog", p, jobs=(a.jobs, False))
    if a.record and a.keep:
        sys.exit("--keep is for a report: --record finishes PASSes from the workspace's own runs/")
    os.environ["DECOMP_PROJECT"] = str(pathlib.Path(a.project).resolve())
    sys.path[:0] = [str(TOOL), str(TOOL / "tools")]
    if a.record:
        from common import server_state
        if server_state(pathlib.Path(a.project).resolve(), timeout=3) is not None:  # the server owns the ledger
            sys.exit("the project's server is running: stop it first (--record writes the ledger)")
    from core import check, filelock, ghidra, job, oracle_fresh, paths, translate_stage
    ghidra.prepare = ghidra.slot = no_ghidra
    a.procs = max(1, min(a.procs or __import__("judge_split").procs(paths.config(), a.jobs), a.jobs))  # never more processes than jobs
    if a.procs > 1 and not a.child:  # several judge processes (tools/judge_split.py)
        import judge_split
        return judge_split.run(a, sys.modules[__name__], paths, translate_stage, None if a.follow else listed(a, paths))
    out = None
    if not a.record:  # a report's runs and builds: its own folder (core/job and check read paths.RUNS/BUILD per call)
        out = pathlib.Path(a.keep).resolve() if a.keep else pathlib.Path(tempfile.mkdtemp(prefix="dp_backlog_"))
        paths.RUNS, paths.BUILD = out / "runs", out / "build"
    try:
        report(a, paths, filelock, check, job, oracle_fresh, translate_stage)
    finally:
        if out is not None and not a.keep:
            shutil.rmtree(out, ignore_errors=True)


def listed(a, paths):
    """A list run's functions: every harness with a meta.json, those of --only when given."""
    addrs = sorted(p.parent.name for p in paths.HARNESS.glob("*/meta.json"))
    if a.only:
        want = (pathlib.Path(a.only[1:]).read_text(encoding="utf-8").split() if a.only.startswith("@")
                else a.only.split(","))
        want = {paths.norm_addr(v) for v in want}  # once, not per harness
        addrs = [x for x in addrs if x in want]
    return addrs


def report(a, paths, filelock, check, job, oracle_fresh, translate_stage):
    import rows_check
    from core import build_prune
    cfg = paths.config()
    st, why = translate_stage.settings(cfg)
    if st is None:
        sys.exit(f"translator stage is off for this workspace: {why}")
    addrs = [] if a.follow else listed(a, paths)
    o = O(paths, filelock, cfg)
    before = {x: agent_figures(o.ledger["functions"].get(x)) for x in addrs}
    from core import ccdriver  # the shared runtime objects once, before parallel builds race to make them
    ccdriver.warm(cfg)

    stale = oracle_fresh.scan(cfg, addrs)  # {addr: (kind, detail)} of harnesses a prepare now would change
    mv = cfg["min_valid_vectors"]

    def one(addr):
        w, t0 = W(), time.monotonic()
        summary = paths.read_json(paths.HARNESS / addr / "oracle_summary.json") or {}
        harness = " ".join(stale[addr]) if addr in stale else "current"
        meta = paths.read_json(paths.HARNESS / addr / "meta.json") or {}
        if meta.get("notranslate"):  # the target's prepare is its translator's walk, which refused it: no C, no vectors
            return dict(addr=addr, **before[addr], harness=harness, verdict="NOTRANSLATE", why=meta.get("unsupported"))
        if summary.get("dev_valid", 0) < mv or summary.get("hidden_valid", 0) < mv:  # job.investigate skips it
            gen = summary.get("generator")  # xbox_x86: starts drawn (its "starts" since draw-until-valid, 2 x vectors_dev before)
            drawn = (gen.get("starts") or 2 * int(cfg["vectors_dev"])) if gen is not None else None
            return dict(addr=addr, **before[addr], harness=harness, verdict="NOVECTORS", why=novectors_why(summary, mv, drawn),
                        drawn=drawn, valid=summary.get("dev_valid", 0) + summary.get("hidden_valid", 0))
        # the attempt writes its row to a Probe; only --record's PASS reaches the ledger. why: the tester cannot handle it
        probe, att, why = tool_fault.attempt(lambda: Probe(o), lambda p: judge_platform.mark(
            cfg, translate_stage.attempt(p, w, addr, job.judge), paths.STATE, addr))
        if why:
            return dict(addr=addr, **before[addr], harness=harness, verdict="NOJUDGE", why=why)
        tx = probe.row.get("translator") or {}
        row = dict(addr=addr, **before[addr], harness=harness, translator=tx)
        if att is None:
            return dict(row, verdict="NOTRANSLATE", why=tx.get("why"))
        d = att.get("first_diffs") or []
        row.update(verdict=att["verdict"], stage=att["stage"], score=att["score"], summary=att["summary"],
                   translate_s=att["duration_s"], judge_s=att["judge_s"], lint=att["lint"][:3],
                   build=att["build"][:4], run_error=att.get("run_error"), diff=d[0]["diffs"][:4] if d else [],
                   coverage=att.get("coverage"), wall_s=round(time.monotonic() - t0, 2), **{k: att[k] for k in ("judged_by",) if k in att})
        meta = paths.read_json(paths.HARNESS / addr / "meta.json") or {}
        if (a.record and att["verdict"] == "PASS" and before[addr]["status"] != "matched"
                and addr not in stale and not meta.get("unsupported")):  # a worker judges on a current harness only
            rec = o.rec(addr)
            rec.update(attempts=(rec.get("attempts") or []) + [att], translator=tx, started=att["started"])
            job.finish(o, addr, "matched", f"PASS: translated by {att['translator']} {att['translator_rev']}, "
                                           f"no agent run" + job.weak_note(att))
            row["recorded"] = o.rec(addr).get("source")
            build_prune.after_pass(o.cfg, addr, raw_rows=o.ledger["functions"])  # its scratch, when the setting is on
        elif (a.record and probe.row.get("translated_fail") and before[addr]["status"] != "matched"
                and addr not in stale and not meta.get("unsupported")):  # the job takes it on these inputs
            with o.lock:
                o.rec(addr)["translated_fail"] = probe.row["translated_fail"]
            o.save()
            row["recorded"] = "translated_fail"
        return row

    sink, came = threading.Lock(), threading.Lock()

    def arrive(addr):  # --follow: what a list run reads at its start, read for this function as its judge starts
        got = oracle_fresh.scan(cfg, [addr])
        with came:
            before[addr] = agent_figures(o.ledger["functions"].get(addr))
            stale.pop(addr, None)
            stale.update(got)

    def one_kept(addr):  # --rows: each function's line as soon as it is judged, so a run killed part way keeps them
        if tool_fault.stopped() or spot_stop.skip():
            return None  # the tools failed, or the server is being taken back: left for the next press
        if a.follow:
            arrive(addr)
        with __import__("core.admit").admit.job_gate(cfg):  # memory admits each job as it starts (core/admit): the pool is the most
            r = one(addr)
        if a.rejudge and a.record:  # tools/rejudge_matched: the ledger says what the judge says today
            r["recorded"] = __import__("rejudge_matched").apply(o, job, r, before[addr], stale, mv) or r.get("recorded")
        if a.rows:  # a --child's file is its own: tools/judge_split.py forwards it to the parent's
            with sink:
                rows_check.short_rows(pathlib.Path(a.rows), [r])
        return r

    t0 = time.monotonic()
    try:
        with cf.ThreadPoolExecutor(max(1, a.jobs)) as ex:
            if a.follow:
                rows = [f.result() for f in [ex.submit(one_kept, x) for x in follow(pathlib.Path(a.follow), paths)]]
            else:
                rows = list(ex.map(one_kept, addrs))
        tool_fault.end(rows := [r for r in rows if r is not None])
        from core import run_consts
        try:
            run_consts.end()  # config "judge_run_consts": the judge stamp once more; a judge file changed stops the run
        except run_consts.JudgeChanged as e:
            sys.exit(f"translate_backlog: {e}")
    finally:
        o.close()  # config "ledger_save_s": the rows still in memory, on an error or interrupt too
    total = round(time.monotonic() - t0, 1)
    summarise(a, paths, translate_stage, st, rows, total, addrs, f"{a.jobs} jobs")
    if not a.child:
        spot_stop.finish("translate_backlog", len(rows), len(addrs) if addrs else None)


def summarise(a, paths, translate_stage, st, rows, total, addrs, how):
    """The end of a run: the summary, the non-PASS lines, state/translator_verdicts.json, --history, --json (a
    tools/judge_split.py child leaves the verdicts file and the history line to its parent)."""
    from collections import Counter
    c = Counter(r["verdict"] for r in rows)
    print(f"{paths.ROOT.name}: {len(rows)} functions with a harness, {dict(c)} in {total} s "
          f"({st[0]} {translate_stage.revision(st[2])}, {how})")
    few = [r for r in rows if r["verdict"] == "NOVECTORS" and r.get("drawn")]  # the generator's silent drop, said per run
    if few:
        print(f"  too few cases: {len(few)} function(s): drew {sum(r['drawn'] for r in few)} starting vectors, "
              f"{sum(r['valid'] for r in few)} valid; the generator's repair dropped the rest")
    for ln in judge_platform.lines(judge_platform.of(rows)):
        print("  " + ln)
    import rows_check
    rows_check.verify(a, paths, rows)  # every judged function has a whole --rows line (and a recorded one its ledger entry)
    for r in rows:
        if r["verdict"] != "PASS":
            print(" ", r["addr"], r["status"], r["verdict"], r["harness"], r.get("summary") or r.get("why") or "",
                  r.get("lint") or "", r.get("build") or "", r.get("run_error") or "", r.get("diff") or "")
    if not a.child:
        keep_verdicts(paths, st[0], rows)
    if a.history and not a.child:
        sys.path.insert(0, str(TOOL / "tools" / "AutoOnboard"))
        import onboard_gaps
        onboard_gaps.append_history(a.history, "record" if a.record else "judge", paths.ROOT, len(rows), c.get("PASS", 0), total,
                                    f"{len(addrs)} asked" if a.only else "")
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"workspace": str(paths.ROOT), "translator": st[0],
                                                    "rev": translate_stage.revision(st[2]), "jobs": a.jobs,
                                                    "procs": a.procs, "wall_s": total, "rows": rows}, indent=1),
                                        encoding="utf-8")

FOLLOW_POLL_S = 0.5


def follow(path, paths):
    """--follow: each address as its line is appended to path (whole lines only), until a line END; each once, and
    only one with a harness meta.json."""
    pos, seen = 0, set()
    while True:
        if tool_fault.stopped() or spot_stop.skip():
            return
        try:
            data = path.read_bytes()
        except OSError:
            data = b""
        end = data.rfind(b"\n") + 1
        words, pos = data[pos:end].decode("utf-8", "replace").split(), max(pos, end)
        for w in words:
            if w == "END":
                return
            x = paths.norm_addr(w)
            if x not in seen and (paths.HARNESS / x / "meta.json").is_file():
                seen.add(x)
                yield x
        time.sleep(FOLLOW_POLL_S)


def novectors_why(summary, mv, drawn=None):
    """The NOVECTORS reason: the valid counts and the oracle's commonest reason a vector was invalid. tools/wave_game.py
    acts on it (one wider re-prepare, then NEEDS_INPUTS); nothing here asks anyone to."""
    inv = sorted((summary.get("invalid") or {}).items(), key=lambda kv: -kv[1])
    return (f"{summary.get('dev_valid', 0)}/{summary.get('dev_tried', '?')} dev and {summary.get('hidden_valid', 0)}/"
            f"{summary.get('hidden_tried', '?')} hidden vectors valid (need {mv} per set)"
            + (f"; invalid: {inv[0][0]} (x{inv[0][1]})" if inv else "")
            + (f"; drew {drawn} starting vectors in all, {drawn - (summary['generator'].get('base') or 0)} of them "
               "dropped by the generator's repair" if drawn else "")
            + ("; commonest drop: %s (x%d)" % next(iter(summary["dropped"].items())) if summary.get("dropped") else "") + ": no attempt")


def keep_verdicts(paths, translator, rows):
    """state/translator_verdicts.json: each function's latest verdict from this tool, merged over earlier runs (an
    --only run updates only its own). Read by tools/dashboard.py, so translator-only progress shows without a ledger."""
    f = paths.STATE / "translator_verdicts.json"
    try:
        old = json.loads(f.read_text(encoding="utf-8")).get("functions", {}) if f.is_file() else {}
    except ValueError:
        old = {}
    old.update({r["addr"]: r["verdict"] for r in rows})
    tmp = f.with_suffix(".tmp")
    tmp.write_text(json.dumps({"translator": translator, "functions": old}, indent=0), encoding="utf-8")
    os.replace(tmp, f)
    judge_platform.settle(paths.STATE, rows)


if __name__ == "__main__":
    main()
