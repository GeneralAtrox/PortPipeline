"""perf_test.py's machine side: the one-test-at-a-time lock, jobreg overlap check, the wait for a quiet machine
(with multi-sample and per-core stability checks), one bounded headless run that aborts early on contention, and the
frame numbers of its gameplay window.

Nearest existing: perf.py `run_exe` / perf_machine.py `quiet` and `others_since` (used here) - perf.py times a recorded
replay (.ptrec) and has no lock, so two lanes timing on one laptop overlapped; a test here is a scripted route (input
and pokes) any build can play, and the lock is shared by every lane on the machine.
"""
import csv
import json
import os
import pathlib
import subprocess
import sys
import time

from perf_machine import cpu_snapshot, others_since
import perf_test_sys as ps
sys.path.append(str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import own_stop  # noqa: E402

BELOW_NORMAL, ABOVE_NORMAL, NO_WINDOW = 0x4000, 0x8000, 0x08000000
QUIET_CPU = 15.0             # whole-machine load (percent) under which a test may start
BUSY_OTHERS = 0.15           # other processes' share of all processors (matches docs/PERF_TOOLKIT.md)
ABORT_BUSY_STREAK = 5        # consecutive 1 s samples above BUSY_OTHERS * 100% non-self CPU before aborting
MAX_CONTENTION_RETRIES = 2   # bounded retries per run after an early contention abort
STALE_CORRUPT_S = 10.0       # age after which an unparseable lock file is safely treated as stale
LOADING = 1                  # frame-row flag bit: the kit marked the frame a loading screen (base/play_stats.h)
GAME_EXES = ps.GAME_EXES
CORE_BUSY_PCT = ps.CORE_BUSY_PCT
SINGLE_CORE_PEGGED_PCT = ps.SINGLE_CORE_PEGGED_PCT
FAMILIES = (("compiler", ("cl.exe", "link.exe", "clang", "ninja", "msbuild", "cmake")), ("Ghidra or Java", ("java",)),
            ("another game run", GAME_EXES), ("Python job", ("python", "py.exe")), ("browser", ("chrome", "msedge", "firefox")))


def kit_root():
    """The kit's main checkout (a worktree shares its .git): the lock lives there so every lane sees the same one."""
    here = pathlib.Path(__file__).resolve().parent.parent.parent
    try:
        common = subprocess.run(["git", "rev-parse", "--git-common-dir"], cwd=here, capture_output=True, text=True, timeout=30).stdout.strip()
        if common:
            return (here / common).resolve().parent
    except (OSError, subprocess.SubprocessError):
        pass
    return here


def lock_path():
    return pathlib.Path(os.environ.get("PERF_TEST_LOCK") or kit_root() / ".work" / "perf-tracker.lock")


def _alive(pid, started=None):
    return ps.alive(pid, started)


def _clear_stale_lock(p):
    """Remove p if its recorded holder is dead (or PID reused), or if it is unparseable and older than STALE_CORRUPT_S."""
    if not p.exists():
        return
    try:
        held = json.loads(p.read_text(encoding="utf-8"))
        if not isinstance(held, dict) or not _alive(held.get("pid", 0), held.get("started")):
            p.unlink(missing_ok=True)
    except ValueError:
        try:
            if time.time() - p.stat().st_mtime > STALE_CORRUPT_S:
                p.unlink(missing_ok=True)
        except OSError:
            pass
    except OSError:
        pass


def take_lock(what):
    """True when this process now holds the lock. Idempotent for the current PID; stale locks are safely cleared."""
    p = lock_path()
    p.parent.mkdir(parents=True, exist_ok=True)
    h = lock_holder()
    if h and h.get("pid") == os.getpid():
        return True
    _clear_stale_lock(p)
    try:
        fd = os.open(p, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError:
        return False
    data = {"pid": os.getpid(), "what": what, "since": time.strftime("%Y-%m-%d %H:%M"), "started": time.time()}
    os.write(fd, json.dumps(data).encode("utf-8"))
    os.close(fd)
    return True


def lock_holder():
    try:
        h = json.loads(lock_path().read_text(encoding="utf-8"))
        return h if isinstance(h, dict) else None
    except (OSError, ValueError):
        return None


def drop_lock():
    h = lock_holder()
    if h and h.get("pid") == os.getpid():
        lock_path().unlink(missing_ok=True)


def family(name):
    n = name.lower()
    return next((f for f, keys in FAMILIES if any(k in n for k in keys)), name)


def active_jobreg_jobs():
    return ps.active_jobreg_jobs()


def foreign_games(mine=()):
    return ps.foreign_games(mine)


def sample_cpu(interval_s):
    return ps.sample_cpu(interval_s)


def core_contention(per_core_samples):
    return ps.core_contention(per_core_samples)


def busy_now(window_s=10, n_samples=2):
    """(mean load percent, plain words of what is busy or ''). Multi-sample + per-core check, lock & jobreg aware."""
    before = cpu_snapshot()
    step = max(0.05, window_s / max(1, n_samples))
    loads, cores = [], []
    for _ in range(max(1, n_samples)):
        tot, per = sample_cpu(step)
        loads.append(tot)
        cores.append(per)
    load = sum(loads) / len(loads)
    o = others_since(before, window_s)
    fams = {}
    for n, s in o["top"]:
        fams[family(n)] = fams.get(family(n), 0) + s
    games = foreign_games()
    what = []
    h = lock_holder()
    if h and h.get("pid") != os.getpid() and _alive(int(h.get("pid", 0)), h.get("started")):
        what.append(f"another performance test is running ({h.get('what', '?')}, since {h.get('since', '?')})")
    for j in active_jobreg_jobs():
        what.append(f"a registered job is running ({j})")
    if games:
        what.append(f"a game build is running that this test did not start ({', '.join(sorted(set(games)))})")
    if load > QUIET_CPU or max(loads) > QUIET_CPU:
        top = ", ".join(f for f, _ in sorted(fams.items(), key=lambda kv: -kv[1])[:3])
        extra = f" (busiest: {top})" if top else ""
        what.append(f"processor load {load:.0f}% (peak {max(loads):.0f}%){extra}")
    core_why = core_contention(cores)
    if core_why:
        what.append(core_why)
    return load, "; ".join(what)


def wait_quiet(what, wait_min, say=print):
    """Wait (60 s steps, at most wait_min minutes) until nothing else is timing, no jobreg job runs, no foreign game
    build runs, and load/cores are quiet, then take (or keep) the lock. (True, load) or (False, what was busy)."""
    end = time.time() + wait_min * 60
    while True:
        load, busy = busy_now()
        if not busy and take_lock(what):
            return True, load
        if time.time() >= end:
            return False, busy or "the lock was taken by another test"
        say(f"waiting for a quiet machine: {busy or 'another test took the lock'}", flush=True)
        time.sleep(50)


def _kill_tree(pid):
    own_stop.tree(pid)


def run_bounded(cmd, cwd, out_txt, timeout_s, env, sample_s=1.0):
    """Run one game run headless, ended by its own PID tree on timeout or early contention (foreign game or sustained
    non-self CPU > BUSY_OTHERS). Returns (rc or 'timeout'/'aborted_foreign'/'aborted_busy', secs, cpu samples, others)."""
    before = cpu_snapshot()
    cores = os.cpu_count() or 1
    t0 = time.time()
    aborted = None
    with open(out_txt, "w") as o:
        p = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=o, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                             creationflags=ABOVE_NORMAL | NO_WINDOW)
        cpu, busy_streak = [], 0
        prev_t, prev_self = time.time(), ps.proc_cpu_seconds(p.pid)
        while p.poll() is None and time.time() - t0 < timeout_s:
            tot, _ = sample_cpu(sample_s)
            now_t, now_self = time.time(), ps.proc_cpu_seconds(p.pid)
            dt = max(now_t - prev_t, 1e-3)
            self_pct = max(0.0, 100.0 * (now_self - prev_self) / (dt * cores))
            non_self = max(0.0, tot - self_pct)
            prev_t, prev_self = now_t, now_self
            n_foreign = len(foreign_games((p.pid,)))
            cpu.append((round(now_t - t0, 1), round(tot, 1), n_foreign, round(non_self, 1)))
            if n_foreign:
                aborted = "aborted_foreign"
                break
            if non_self > BUSY_OTHERS * 100.0:
                busy_streak += 1
                if busy_streak >= ABORT_BUSY_STREAK:
                    aborted = "aborted_busy"
                    break
            else:
                busy_streak = 0
        rc = p.poll()
        if aborted:
            if rc is None:
                _kill_tree(p.pid)
                p.wait(timeout=60)
            rc = aborted
        elif rc is None:
            try:
                rc = p.wait(timeout=max(1, timeout_s - (time.time() - t0)))
            except subprocess.TimeoutExpired:
                _kill_tree(p.pid)
                p.wait(timeout=60)
                rc = "timeout"
    secs = time.time() - t0
    others = others_since(before, secs)
    if others["share"] == 0.0 and not others["top"] and cpu:
        mean_non_self = sum(c[3] for c in cpu) / len(cpu) / 100.0
        others = {"share": mean_non_self, "seconds": round(mean_non_self * secs * cores, 1), "top": []}
    return rc, secs, cpu, others


def read_rows(path):
    with open(path, newline="") as f:
        return [{k: int(v) for k, v in r.items() if v not in ("", None)} for r in csv.DictReader(f)]


def pct(vals, p):
    if not vals:
        return 0.0
    v = sorted(vals)
    return v[min(len(v) - 1, max(0, int(p * len(v) + 0.999999) - 1))]


def frame_stats(frames, ticks, start, bar_ms, part_names):
    """The gameplay window's numbers: typical (p50) and p99 make time, frames over the bar, late per 1,000, and the
    worst frame with its tick and the kit part that took most of it (or 'game code' when no part stands out)."""
    rows = [r for r in frames if r.get("tick", 0) >= start and r.get("make_us", 0) > 0 and not r.get("flags", 0) & LOADING]
    loading = sum(1 for r in frames if r.get("tick", 0) >= start and r.get("flags", 0) & LOADING)
    if not rows:
        return None
    make = [r["make_us"] / 1000 for r in rows]
    bar = bar_ms
    over = [r for r in rows if r["make_us"] / 1000 > bar]
    w = max(rows, key=lambda r: r["make_us"])
    by_tick = {t["tick"]: t for t in ticks}
    cause = "game code (no kit part stands out)"
    part = by_tick.get(w["tick"])
    if part:
        named = [(k, v) for k, v in part.items() if k in part_names]
        if named:
            k, v = max(named, key=lambda kv: kv[1])
            if v > 0.3 * w["make_us"]:
                cause = f"kit part: {k} {v / 1000:.1f} ms"
    return {"p50_ms": round(pct(make, 0.5), 2), "p99_ms": round(pct(make, 0.99), 2), "over_bar": len(over),
            "late_per_1000": round(len(over) * 1000 / len(rows), 2), "frames": len(rows), "loading_frames": loading,
            "worst": {"ms": round(w["make_us"] / 1000, 1), "tick": w["tick"], "cause": cause}}


def read_ticks(path):
    """The kit's per-tick parts (Xbox: xbp_late.c), {tick, part: us}; [] when the kit writes none."""
    if not pathlib.Path(path).is_file():
        return [], []
    with open(path, newline="") as f:
        r = csv.DictReader(f)
        names = [n for n in (r.fieldnames or []) if n not in ("t_us", "tick", "vblank")]
        return [{k: int(v) if k in ("tick",) or k in names else v for k, v in row.items() if v not in ("", None)} for row in r], names
