r"""The performance tracker's one command: play a game's fixed test level headless on the real clock, three times, time
every frame of its gameplay window, rank the top 5 game and kit functions from one sampled run, and log the result to
the game's history. The Game Monitor's Performance page runs exactly this (tools/GameMonitor/app/gm_perftest.py).

    py -3.12 port/tools/perf_test.py run --game GAME_DIR --test TEST [--exe EXE] [--runs 3] [--profile on|off]
        [--label TEXT] [--history on|off] [--json OUT.json] [--wait-min 45]
    py -3.12 port/tools/perf_test.py list --game GAME_DIR
    py -3.12 port/tools/perf_test.py history --game GAME_DIR --test TEST [--json]

A test is GAME_DIR/perf/tests/TEST.json: the console, the build, the scripted route (--input) and pokes that reach the
level, how long to play, the tick from which gameplay is measured, the size and switches, the bar. Results go to
GAME_DIR/perf/results/ and one line per test to GAME_DIR/perf/history.jsonl. Output format: .work/perf-tracker/INTERFACE.md
(docs/PERF_TOOLKIT.md, "Performance tests"). Exit codes: 0 valid, 1 usage, 2 not valid, 3 the game failed, 4 no quiet machine.

Nearest existing: perf.py (`all`, `segment`) - it times a recorded replay (.ptrec) of one build, A/B against another, and
writes a long report; a test here is a scripted route any build of the game can play (so a new build needs no new
recording), keeps a history across builds, waits for a quiet machine under a shared lock, and answers in 15 lines.
"""
import argparse
import datetime
import json
import os
import pathlib
import platform
import re
import shutil
import statistics
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import perf_test_fn as fn  # noqa: E402
import perf_test_run as tr  # noqa: E402
from perf_machine import sha256_file  # noqa: E402

KEYS = ("p50_ms", "p99_ms", "over_bar", "late_per_1000")
MAIN_LAPTOP = os.environ.get("DP_MAIN_LAPTOP", "").upper()
CONTENTION_RCS = ("aborted_foreign", "aborted_busy")


def main_laptop_allowed(from_ui=False):
    if platform.node().upper() != MAIN_LAPTOP:
        return True
    return bool(from_ui) or os.environ.get("MAIN_LAPTOP_OK") in ("final-timing", "perf-test")


def load_test(game_dir, name):
    f = pathlib.Path(game_dir) / "perf" / "tests" / f"{name}.json"
    t = json.loads(f.read_text(encoding="utf-8"))
    t.setdefault("name", name)
    t["_file"] = f
    return t


def tests(game_dir):
    d = pathlib.Path(game_dir) / "perf" / "tests"
    return [load_test(game_dir, f.stem) for f in sorted(d.glob("*.json"))] if d.is_dir() else []


def kit_of(exe):
    """The kit commit a build was made from: its build_stamp.json, else a 'Kit ... <hash>' line in a README beside it."""
    d = pathlib.Path(exe).parent
    try:
        s = json.loads((d / "build_stamp.json").read_text())
        return (s.get("join4_head") or s.get("target_commit") or "")[:8] or "unknown"
    except (OSError, ValueError):
        pass
    for f in d.glob("README*.txt"):
        m = re.search(r"\bKit\b[^\n]*?\b([0-9a-f]{8,40})\b", f.read_text(errors="replace"))
        if m:
            return m.group(1)[:8]
    return "unknown"


def game_cmd(t, game_dir, exe, d, sample=False):
    c = fn.CONSOLES[t["console"]]
    disc = pathlib.Path(game_dir) / t["disc"]
    args = [str(exe), c["disc"], str(disc), "--headless", "--live-input", "off", "--record", "off", "--size", t.get("size", "2560x1600"),
            "--aspect", "fit", "--data-directory", str(d / "data"), "--log", str(d / "run.log"), "--stop-at", str(t["stop_at"]),
            "--play-summary", "on",
            "--play-frames", str(d / "frames.csv")] + c["extra"]
    if t.get("input"):
        args += ["--input", t["input"]]
    if t.get("pokes"):
        args += [c["pokes"], "@" + str(t["_file"].parent / t["pokes"])]
    args += [str(s) for s in t.get("switches", [])]
    if sample:
        args += ["--perf-samples", str(d / "samples.bin"), "--perf-sample", str(t.get("sample_us", 250)), "--perf-from", str(t["measure_from"])]
    return args


def route_ok(t, d):
    chk = t.get("check_log")
    if not chk:
        return True, ""
    try:
        n = len(re.findall(chk["pattern"], (d / "run.log").read_text(errors="replace"), re.M))
    except OSError:
        n = 0
    return n >= chk.get("min", 1), "" if n >= chk.get("min", 1) else f"the route did not reach its level ({chk.get('says', chk['pattern'])}: {n} of {chk.get('min', 1)})"


def one(t, game_dir, exe, out, tag, sample=False):
    d = out / tag
    (d / "tmp").mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", TEMP=str(d / "tmp"), TMP=str(d / "tmp"))
    rc, secs, cpu, others = tr.run_bounded(game_cmd(t, game_dir, exe, d, sample), d, d / "out.txt", t.get("timeout_s", 840), env)
    loads = sorted(c[1] for c in cpu) or [0]
    r = {"tag": tag, "rc": rc, "seconds": round(secs), "cpu_during_p50": loads[len(loads) // 2], "cpu_during_max": loads[-1],
         "others_share": round(others["share"], 3), "others_top": others["top"], "valid": False, "why": ""}
    if rc in CONTENTION_RCS:
        r["why"] = ("another game build ran during the run (aborted early)" if rc == "aborted_foreign"
                    else f"sustained other-process load during the run (aborted early, {others['share']:.0%})")
        shutil.rmtree(d / "data", ignore_errors=True)
        shutil.rmtree(d / "tmp", ignore_errors=True)
        return r, d
    if rc != 0 or not (d / "frames.csv").is_file():
        r["why"] = f"the game stopped with {rc}" + ("" if (d / "frames.csv").is_file() else " and wrote no frame rows")
        return r, d
    ticks, names = tr.read_ticks(d / "frames.csv.ticks.csv")
    st = tr.frame_stats(tr.read_rows(d / "frames.csv"), ticks, t["measure_from"], t.get("bar_ms", 16.67), names)
    ok, why = route_ok(t, d)
    foreign = max((c[2] for c in cpu), default=0)
    busy = foreign or others["share"] > tr.BUSY_OTHERS
    r.update(st or {})
    for junk in ("data", "tmp"):  # the game's own save data and temp files: not needed once the run is read
        shutil.rmtree(d / junk, ignore_errors=True)
    r["valid"] = bool(st) and ok and not busy
    r["why"] = why or ("no gameplay frames" if not st else "") or (
        ("another game build ran during the run (one this test did not start)" if foreign else
         f"the machine got busy during the run (other programs {others['share']:.0%}: {', '.join(n for n, _ in others['top'])})") if busy else "")
    return r, d


def summarise(t, runs):
    good = [r for r in runs if r["valid"]]
    if len(good) < max(1, (len(runs) + 1) // 2):
        return {"valid": False, "why_not_valid": "; ".join(sorted({r["why"] for r in runs if r["why"]})) or "too few good runs"}
    s = {k: round(statistics.median_high([r[k] for r in good]), 2) for k in KEYS}  # an even count: the slower middle run
    s["spread"] = {k: round(max(r[k] for r in good) - min(r[k] for r in good), 2) for k in ("p50_ms", "p99_ms")}
    s["worst"] = max((r["worst"] for r in good), key=lambda w: w["ms"])
    s["valid"], s["why_not_valid"] = True, ""
    bar = t.get("bar_ms", 16.67)
    s["verdict"] = "pass" if s["p99_ms"] <= bar else "fail"  # the bar: 99% of frames made within it (docs/RUNTIME_TARGET.md)
    s["margin_ms"] = round(bar - s["p99_ms"], 2)
    return s


def changed_line(prev, res):
    if not prev:
        return "First run of this test: nothing to compare with yet."
    dp, d5 = res["p99_ms"] - prev["p99_ms"], res["p50_ms"] - prev["p50_ms"]
    sp = max(res["spread"]["p99_ms"], (prev.get("spread") or {}).get("p99_ms", 0), 0.2)
    real = abs(dp) > sp
    kit = f"kit {prev.get('kit')} -> {res['kit']}" if prev.get("kit") != res["kit"] else "same kit"
    return (f"Since {prev['when']}: p99 {prev['p99_ms']} -> {res['p99_ms']} ms ({dp:+.2f}), typical {d5:+.2f} ms; "
            f"{'a real change' if real else 'within the run-to-run spread'} ({sp:.2f} ms); {kit}.")


def history(game_dir, test=None):
    f = pathlib.Path(game_dir) / "perf" / "history.jsonl"
    rows = [json.loads(x) for x in f.read_text(encoding="utf-8").splitlines() if x.strip()] if f.is_file() else []
    return [r for r in rows if test is None or r.get("test") == test]


def _run_with_retries(t, game_dir, exe, out, tag, what, wait_min, sample=False):
    for attempt in range(tr.MAX_CONTENTION_RETRIES + 1):
        ok, before = tr.wait_quiet(what, wait_min)
        if not ok:
            return None, before, None, False
        run_tag = tag if attempt == 0 else f"{tag}-retry{attempt}"
        r, d = one(t, game_dir, exe, out, run_tag, sample=sample)
        if r["rc"] in CONTENTION_RCS and attempt < tr.MAX_CONTENTION_RETRIES:
            print(f"{tag}: {r['why']}; waiting for quiet to retry ({attempt + 1}/{tr.MAX_CONTENTION_RETRIES})", flush=True)
            continue
        return r, before, d, True
    return None, "", None, False


def run(a):
    if not main_laptop_allowed(getattr(a, "from_ui", False)):
        print(f"refused: on {platform.node()}, perf_test.py runs only from the Game Monitor (--from-ui) "
              "or with MAIN_LAPTOP_OK=final-timing")
        return 1
    t = load_test(a.game, a.test)
    exe = pathlib.Path(a.exe or t["exe"] if (a.exe or pathlib.Path(t["exe"]).is_absolute()) else pathlib.Path(a.game) / t["exe"])
    if not exe.is_file():
        print(f"The build to time was not found: {exe}. Build the game first or pass --exe.")
        return 3
    stamp = datetime.datetime.now()
    out = pathlib.Path(a.work or tr.kit_root() / ".work" / "perf-tests").resolve() / f"{stamp:%Y%m%d-%H%M%S}-{t['name']}"
    what = f"{pathlib.Path(a.game).name} {t['name']}"
    runs, before, no_quiet = [], None, False
    try:
        for i in range(a.runs):
            r, load, _, got_quiet = _run_with_retries(t, a.game, exe, out, f"run{i + 1}", what, a.wait_min)
            if before is None:
                before = load
            if not got_quiet:
                no_quiet = True
                if not runs:
                    print(f"No quiet machine within {a.wait_min} minutes: {load}. Nothing was run; try again later.")
                    return 4
                print(f"run {i + 1} of {a.runs}: no quiet machine within {a.wait_min} minutes: {load}", flush=True)
                runs.append({"tag": f"run{i + 1}", "rc": "aborted_busy", "seconds": 0, "cpu_during_p50": 0,
                             "cpu_during_max": 0, "others_share": 0.0, "others_top": [], "valid": False,
                             "why": f"no quiet machine within {a.wait_min} minutes: {load}"})
                break
            runs.append(r)
            print(f"run {i + 1} of {a.runs}: " + (f"p50 {r['p50_ms']} p99 {r['p99_ms']} ms, over the bar {r['over_bar']}" if "p50_ms" in r else r["why"])
                  + ("" if r["valid"] else " (not valid)"), flush=True)
            if r["rc"] not in (0, *CONTENTION_RCS):
                break
        s = summarise(t, runs)
        funcs, prof = [], {}
        if a.profile == "on" and s["valid"]:
            print("sampled run for the function ranking", flush=True)
            r, _, d, got_quiet = _run_with_retries(t, a.game, exe, out, "sampled", what, a.wait_min, sample=True)
            if not got_quiet:
                print("sampled run skipped: no quiet machine", flush=True)
            elif d and (d / "samples.bin").is_file():
                funcs, prof = fn.rank(d / "samples.bin", exe.with_suffix(".map"), t["measure_from"], x87=fn.game_facts(a.game),
                                      frame_ms=s["p50_ms"])
                (d / "samples.bin").unlink()
    finally:
        tr.drop_lock()
    res = {"schema": 1, "game": pathlib.Path(a.game).name, "game_dir": str(a.game), "test": t["name"], "title": t.get("title", ""),
           "when": f"{stamp:%Y-%m-%d %H:%M}", "machine": platform.node(), "exe": str(exe), "exe_sha": (sha256_file(exe) or "")[:12],
           "kit": kit_of(exe), "label": a.label or "", "bar_ms": t.get("bar_ms", 16.67),
           "settings": {"size": t.get("size", "2560x1600"), "tick_rate": t.get("tick_rate"), "switches": t.get("switches", [])},
           "cpu": {"before": before, "during_p50": max((r["cpu_during_p50"] for r in runs), default=0),
                   "during_max": max((r["cpu_during_max"] for r in runs), default=0)},
           **s, "runs": runs, "functions": funcs, "profile": prof, "folder": str(out)}
    prev = (history(a.game, t["name"]) or [None])[-1]
    res["changed"] = changed_line(prev, res) if res["valid"] else ""
    rdir = pathlib.Path(a.game) / "perf" / "results"
    rdir.mkdir(parents=True, exist_ok=True)
    text = json.dumps(res, indent=1)
    (rdir / f"{stamp:%Y%m%d-%H%M%S}-{t['name']}.json").write_text(text, encoding="utf-8")
    if a.json:
        pathlib.Path(a.json).write_text(text, encoding="utf-8")
    if a.history == "on" and res["valid"]:
        row = {k: v for k, v in res.items() if k not in ("functions", "runs", "profile")}
        row["top"] = [f"{f['name']} {f['self_ms']}" for f in funcs if f["side"] == "game"][:3]
        with open(rdir.parent / "history.jsonl", "a", encoding="utf-8") as h:
            h.write(json.dumps(row) + "\n")
    print_verdict(res)
    if res["valid"]:
        return 0
    if no_quiet:
        return 4
    return 3 if any(r["rc"] not in (0, *CONTENTION_RCS) for r in runs) else 2


def print_verdict(r):
    print(f"== {r['game']} / {r['test']}: {r['title']}  ({r['when']}, {r['machine']}, kit {r['kit']}, exe {r['exe_sha']})")
    if not r["valid"]:
        print(f"NOT VALID: {r['why_not_valid']}")
        return
    word = "PASS" if r["verdict"] == "pass" else "FAIL"
    print(f"{word}: p99 {r['p99_ms']} ms against the {r['bar_ms']} ms bar ({abs(r['margin_ms'])} ms {'under' if r['margin_ms'] >= 0 else 'over'}); "
          f"typical {r['p50_ms']} ms; over the bar {r['over_bar']} ({r['late_per_1000']} per 1,000)")
    print(f"spread over {len([x for x in r['runs'] if x['valid']])} runs: p50 {r['spread']['p50_ms']} ms, p99 {r['spread']['p99_ms']} ms; "
          f"cpu before {r['cpu']['before']}% during p50 {r['cpu']['during_p50']}% max {r['cpu']['during_max']}%")
    w = r["worst"]
    print(f"worst frame {w['ms']} ms at tick {w['tick']}: {w['cause']}")
    print(r["changed"])
    for f in r["functions"]:
        print(f"  {f['side']:4} {f['rank']} {f['name']:<24} self {f['self_ms']:.3f} incl {f['incl_ms']:.3f} ms/tick  {f['kind']}")
    print(f"result: {r['folder']}")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("cmd", choices=("run", "list", "history"))
    p.add_argument("--game", required=True)
    p.add_argument("--test")
    p.add_argument("--exe")
    p.add_argument("--runs", type=int, default=3)
    p.add_argument("--profile", choices=("on", "off"), default="on")
    p.add_argument("--label")
    p.add_argument("--history", choices=("on", "off"), default="on")
    p.add_argument("--json")
    p.add_argument("--work", help="where run folders go (default: the kit's .work/perf-tests)")
    p.add_argument("--wait-min", type=float, default=45)
    p.add_argument("--from-ui", action="store_true", help="run was started from the Game Monitor UI")
    p.add_argument("--rc-file", help="write the exit code here when done (the Game Monitor reads it)")
    a = p.parse_args(argv)
    rc = dispatch(a, p)
    if a.rc_file:
        pathlib.Path(a.rc_file).write_text(str(rc))
    return rc


def dispatch(a, p):
    if a.cmd == "list":
        for t in tests(a.game):
            print(f"{t['name']}: {t.get('title', '')}")
        return 0
    if not a.test:
        p.error("--test is required")
    if a.cmd == "history":
        rows = history(a.game, a.test)
        if a.json:
            print(json.dumps(rows))
        for r in rows if not a.json else []:
            print(f"{r['when']} kit {r['kit']} {r['verdict']} p50 {r['p50_ms']} p99 {r['p99_ms']} over {r['over_bar']} {r.get('label', '')}")
        return 0
    return run(a)


if __name__ == "__main__":
    sys.exit(main())
