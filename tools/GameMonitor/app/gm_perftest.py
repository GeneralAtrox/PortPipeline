"""Game Monitor: the Performance page. Pick a game and its test, press Run test: it runs port/tools/perf_test.py (the same
command agents run) with no window, shows its progress line, then the result against the bar, the history, what changed
and the top functions with a copyable work order. One test at a time; Stop ends only the run this page started (its PID).

Nearest existing: gm_timing.py (step 7, Time it on my laptop: perf.py segment over his own recording, the 60 fps verdict
he accepts) - that times a recording he made of one build and keeps no history; a performance test is a scripted level
any build plays, kept as a history across builds, with the top functions ranked. Both stay: this one is for tracking.
"""
import json
import os
import subprocess
import sys
import time
from pathlib import Path

import gm_onboard
from gm_plat import own_stop

TOOL = gm_onboard.KIT / "port" / "tools" / "perf_test.py"
DATA = Path(os.environ.get("GM_DATA") or Path(__file__).resolve().parent.parent / ".data") / "perftest"
NO_WINDOW, DETACHED = 0x08000000, 0x00000008
LIMIT_S = 75 * 60  # the command bounds each game run itself (and waits at most 45 minutes for a quiet machine); this bounds the whole press
SAY = {4: "Your laptop was too busy to give a fair result, so nothing was timed.",
       2: "The result is not valid.",
       3: "The game stopped during the test."}
NEXT = {4: "Close heavy programs (or wait for other jobs to finish), then press Run test again.",
        2: "Press Run test again when the laptop is quiet. If it says the route did not reach its level, copy the work order for an agent.",
        3: "Copy the work order for an agent: it names the run's log."}


def tests_of(game):
    d = Path(game.get("dir") or "") / "perf" / "tests"
    out = []
    for f in sorted(d.glob("*.json")) if game.get("dir") and d.is_dir() else []:
        try:
            t = json.loads(f.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        out.append({"name": f.stem, "title": t.get("title", f.stem)})
    return out


def _state():
    try:
        return json.loads((DATA / "state.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def _save(st):
    DATA.mkdir(parents=True, exist_ok=True)
    (DATA / "state.json").write_text(json.dumps(st), encoding="utf-8")


def _alive(st):
    """The recorded run is still going: its PID exists and was created when the press was made (not a reused PID)."""
    try:
        import psutil
        return psutil.pid_exists(st["pid"]) and psutil.Process(st["pid"]).create_time() <= st.get("started", 0) + 5
    except Exception:  # noqa: BLE001  (no psutil, or the process went: not running)
        return False


def running():
    st = _state()
    if st.get("pid") and _alive(st):
        if time.time() - st.get("started", 0) > LIMIT_S:
            stop()
            return None
        return st
    return None


def _lines(path, n=40):
    try:
        return Path(path).read_text(encoding="utf-8", errors="replace").splitlines()[-n:]
    except OSError:
        return []


def history(game, test):
    f = Path(game["dir"]) / "perf" / "history.jsonl"
    rows = [json.loads(x) for x in f.read_text(encoding="utf-8").splitlines() if x.strip()] if f.is_file() else []
    keep = ("when", "kit", "p50_ms", "p99_ms", "verdict", "over_bar", "label", "machine", "exe_sha")
    return [{k: r.get(k) for k in keep} for r in rows if r.get("test") == test][-40:]


def latest(game, test):
    d = Path(game["dir"]) / "perf" / "results"
    for f in sorted(d.glob(f"*-{test}.json"), reverse=True) if d.is_dir() else []:
        try:
            return json.loads(f.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
    return None


def _exit_code(st):
    try:
        return int(Path(st["log"] + ".rc").read_text().strip())
    except (OSError, ValueError, KeyError):
        return None


def info(games, gid, test):
    """The page's data: games with tests, the run going (with its last line), the newest result, the history and, after
    a press that ended without a valid result, one sentence and one next action."""
    have = [{"id": g["id"], "name": g["name"], "console": g.get("console", ""), "tests": tests_of(g)} for g in games]
    out = {"games": [g for g in have if g["tests"]], "running": None, "result": None, "history": [], "failed": None}
    run = running()
    if run:
        lines = [x for x in _lines(run["log"]) if x.strip()]
        out["running"] = {"gid": run["gid"], "test": run["test"], "line": lines[-1] if lines else "starting",
                          "minutes": round((time.time() - run["started"]) / 60, 1)}
    g = next((x for x in games if x["id"] == gid), None)
    if g and test:
        out["result"], out["history"] = latest(g, test), history(g, test)
        st = _state()
        if not run and st.get("gid") == gid and st.get("test") == test and st.get("pid"):
            rc = _exit_code(st)
            if rc not in (0, None):
                out["failed"] = {"say": SAY.get(rc, "The test did not finish."), "next": NEXT.get(rc, NEXT[3]),
                                 "detail": "\n".join(_lines(st["log"], 6)), "log": st["log"], "rc": rc}
    return out


def start(game, test):
    """Only on HIS click: one performance test, no window. Refused while another test runs."""
    if running():
        raise ValueError("A performance test is already running. Wait for it to finish.")
    if test not in [t["name"] for t in tests_of(game)]:
        raise ValueError("That game has no such test.")
    DATA.mkdir(parents=True, exist_ok=True)
    log = str(DATA / f"{time.strftime('%Y%m%d-%H%M%S')}-{test}.txt")
    argv = [sys.executable, str(TOOL), "run", "--game", game["dir"], "--test", test, "--from-ui", "--rc-file", log + ".rc"]
    py = subprocess.list2cmdline(argv)
    with open(log, "w", encoding="utf-8") as out:
        p = subprocess.Popen(argv, cwd=str(gm_onboard.KIT), stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                             creationflags=NO_WINDOW | DETACHED, env=dict(os.environ, PYTHONUNBUFFERED="1"))
    _save({"pid": p.pid, "gid": game["id"], "test": test, "log": log, "started": time.time(), "shown": py})
    return {"ok": 1}


def stop():
    """Ends only the run this page started, by its recorded PID and its tree."""
    st = _state()
    if st.get("pid") and _alive(st):
        own_stop.tree(st["pid"], names=st["log"])  # its command line names this run's log: still that run
    return {"ok": 1}


def order(game, test, i):
    """The work order text for row i of the newest result's function table (perf_test_fn.work_order)."""
    r = latest(game, test)
    if not r or i >= len(r.get("functions") or []):
        raise ValueError("No such row.")
    sys.path.insert(0, str(TOOL.parent))
    try:
        import perf_test_fn
    finally:
        del sys.path[0]
    return {"text": perf_test_fn.work_order(r["game"], test, r["functions"][i], r)}


def failed_order(game, test):
    st = _state()
    return {"text": (f"Performance test '{test}' of {game['name']} ended without a valid result. Read the run's output "
                     f"{st.get('log', '?')} and the run folders it names; say why in one line and fix the cause (the test "
                     f"definition {game['dir']}\\perf\\tests\\{test}.json, the build, or the tool port/tools/perf_test.py). "
                     f"Command: {st.get('shown', '')}")}


def register(routes):
    one = lambda q, k: (q.get(k) or [""])[0]  # noqa: E731
    routes.GET["/api/perf"] = lambda q: info(routes.GAMES(), one(q, "gid"), one(q, "test"))
    routes.POST["/api/perf/start"] = lambda d: start(routes.GAME(str(d.get("gid", ""))), str(d.get("test", "")))
    routes.POST["/api/perf/stop"] = lambda d: stop()
    routes.POST["/api/perf/order"] = lambda d: order(routes.GAME(str(d.get("gid", ""))), str(d.get("test", "")), int(d.get("i", 0)))
    routes.POST["/api/perf/failorder"] = lambda d: failed_order(routes.GAME(str(d.get("gid", ""))), str(d.get("test", "")))
