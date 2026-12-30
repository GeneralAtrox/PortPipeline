"""What a route check (tools/route_check.py) leaves while it runs, so it can run on its own and a killed one is cleared.

Each route has a short folder, <main checkout>/.work/rr/<5 hex digits>, the same one under the build machine's projects root, and
a record beside it (<id>.json): its process and start time, its folder on the build machine, the thread list it set there.
- start(): the route as a process of its own, made by Windows itself (WMI), no window: it outlives the shell, session or time
  limit that asked for it. The Game Monitor's runner (gm_runner.py) holds its log and its own time limit.
- clear_dead(): at the next start, every record whose process is gone: its processes stopped, its folders deleted.
  A record whose process still runs, or that was kept with --keep, is left alone.
Route check on a build laptop, 2026-12-28: a run started inside a session's 2-hour limit was killed there, and its 16.5 GB, its app and
its jobs on the build machine stayed behind.

Which programs are a route's, and how they are stopped, is tools/own_stop.py, run here and, from the same text, on the build
machine. A folder is deleted only when its path is exactly .../.work/rr/<5 hex digits>.

Nearest existing: tools/GameMonitor/app/gm_remote.py START - the same detached start, on a build machine, for a game's run with
its lock; gm_retire.py - closes the app's own older copies, not a route's folders or jobs.
"""
import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

import psutil

import gm_app
import own_stop

RUNS = gm_app._DP / ".work" / "rr"
KEEP_ENV = ("ROUTE_CHECK_APP", "TEMP", "TMP", "PATH")  # WMI starts a process with the machine's own environment, not the caller's


def _slash(p):
    return str(p).replace("\\", "/").rstrip("/")


def _alive(d):
    try:
        return abs(psutil.Process(int(d["pid"])).create_time() - d["created"]) < 2
    except (psutil.Error, KeyError, ValueError, TypeError):
        return False


def _ps(host, script, seconds):
    r = subprocess.run(["ssh", host, "powershell", "-NoProfile", "-Command", "-"], input=script, capture_output=True, text=True,
                       timeout=seconds)
    return r.returncode, r.stdout.strip(), (r.stderr or r.stdout).strip()[-160:]


class Record:
    def __init__(self, console, keep):
        n = int(time.time())
        while (RUNS / ("%05x" % (n & 0xFFFFF))).exists() or (RUNS / ("%05x.json" % (n & 0xFFFFF))).exists():
            n += 1
        me = psutil.Process()
        self.run = RUNS / ("%05x" % (n & 0xFFFFF))
        self.d = {"console": console, "keep": bool(keep), "pid": me.pid, "created": me.create_time(), "run": _slash(self.run)}

    def save(self, **more):
        self.d.update(more)
        RUNS.mkdir(parents=True, exist_ok=True)
        tmp = self.run.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.d, indent=1), encoding="utf-8")
        os.replace(tmp, self.run.with_suffix(".json"))

    def clear(self):
        return clear(self.d)


def clear(d):
    """A route's processes and folders, on the build machine then here; the record goes last, and stays when something is left."""
    out, ok, run = [], True, d["run"]
    assert own_stop.RUN.match(run), "not a route's own folder: %s" % run
    host, there = d.get("host"), _slash(d.get("remote") or "")
    there = there if own_stop.RUN.match(there) else None
    first = own_stop.stop_folder(run)[0]  # here first: this side is what starts jobs over there
    if host and (there or d.get("threads")):
        got = _there(host, {"folder": there, "remove": d.get("threads")})
        ok = not got.get("fail") and not got.get("remove") and (not there or bool(got.get("gone")))
        if got.get("remove") or got.get("fail") and d.get("threads"):
            out.append("thread list NOT removed on %s: %s" % (host, got.get("remove") or got["fail"]))
        if there:
            out.append(_said("%s:%s" % (d.get("machine") or host, there), got))
    got = own_stop.clear(run)
    got["stopped"] += first
    out.append(_said(run, got))
    if ok and got["gone"]:
        Path(run + ".json").unlink(missing_ok=True)
    return out


def _said(where, got):
    how = "gone" if got.get("gone") else "NOT gone: %s" % (got.get("held") or got.get("fail") or "no reason given")
    return "cleared %s (%s)%s" % (where, how, ", %d process(es) stopped" % got["stopped"] if got.get("stopped") else "")


def _there(host, params):
    """tools/own_stop.py run on host from its text over stdin; what it says it stops is printed as it comes. Its answer, or {"fail"}."""
    body = "OWN_STOP = %r\n" % json.dumps(params) + Path(own_stop.__file__).read_text(encoding="utf-8")
    try:
        p = subprocess.Popen(["ssh", host, "py", "-3.12", "-I", "-"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding="utf-8", errors="replace")
    except OSError as e:
        return {"fail": "ssh could not start: %s" % e}
    late = threading.Timer(900, p.kill)
    late.start()
    got, last = None, ""
    try:
        p.stdin.write(body)
        p.stdin.close()
        for ln in p.stdout:
            if ln.startswith("OWN-STOP "):
                got = json.loads(ln[len("OWN-STOP "):])
            elif ln.strip():
                last = ln.strip()
                print("  %s: %s" % (host, last), flush=True)
    except OSError as e:
        last = last or str(e)
    finally:
        rc = p.wait()
        late.cancel()
    return got or {"fail": "no answer (exit %s) %s" % (rc, last[-200:])}


def records():
    for f in sorted(RUNS.glob("?????.json")):
        try:
            yield json.loads(f.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue


def clear_dead():
    out = []
    for d in records():
        if not d.get("keep") and not _alive(d):
            out += ["left by a route that was killed: " + ln for ln in clear(d)]
    return out


def start(argv, route, work, seconds):
    """The route on its own; route: one built here first, so a missing setting or a wrong disc is said now, not in a log."""
    last = work / "last"
    last.mkdir(parents=True, exist_ok=True)
    log, state = last / ("%s.log" % route.con_folder), last / ("%s.state.json" % route.con_folder)
    dest = Path(route.a.out).resolve() if route.a.out else last / ("%s.json" % route.con_folder)
    if any(_alive(d) and d["console"] == route.con_folder for d in records()):
        print("A route of %s is already running: tools/route_check.py --status" % route.con_folder)
        return 1
    log.unlink(missing_ok=True)
    dest.unlink(missing_ok=True)  # an older run's verdict is never read as this one's
    env = ["%s=%s" % (k, os.environ[k]) for k in KEEP_ENV if os.environ.get(k)] + ["PYTHONUNBUFFERED=1"]
    quiet = Path(sys.executable).with_name("pythonw.exe")  # no console of its own; gm_runner starts the route with a hidden one
    assert quiet.is_file(), "no pythonw.exe beside %s" % sys.executable
    cl = subprocess.list2cmdline([str(quiet), str(gm_app.APP / "gm_runner.py"), str(state), str(log), str(int(seconds)), *env, "--",
                                  sys.executable, str(gm_app.KIT / "tools" / "route_check.py"), "--attached", *argv])
    ps = ("$si = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ShowWindow=[uint16]0}; "
          "$r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{CommandLine=$env:RC_CL; CurrentDirectory=$env:RC_CWD; "
          "ProcessStartupInformation=$si}; '' + $r.ReturnValue + ' ' + $r.ProcessId")
    r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps], capture_output=True, text=True, timeout=120,
                       env=dict(os.environ, RC_CL=cl, RC_CWD=str(gm_app.KIT)), creationflags=0x08000000)
    w = r.stdout.split()
    if len(w) != 2 or w[0] != "0":
        print("the route did not start: " + (r.stderr or r.stdout).strip()[-300:])
        return 1
    print("ROUTE %s started on its own (process %s). Log: %s\nVerdict, once it ends: %s" % (route.con_folder, w[1], log, dest))
    return 0


def status(work):
    n = 0
    for d in records():
        n += 1
        log = work / "last" / ("%s.log" % d["console"])
        tail = [ln for ln in log.read_text(encoding="utf-8", errors="replace").splitlines() if ln.strip()][-1:] if log.is_file() else []
        what = "running" if _alive(d) else "kept" if d.get("keep") else "killed; the next route clears it"
        print("%s %s: %s, since %s%s" % (d["console"], d["run"], what, time.strftime("%Y-%m-%d %H:%M", time.localtime(d["created"])),
                                         " | " + tail[0][:200] if tail else ""))
    if not n:
        print("no route is running or left over")
    return 0


def set_threads(host, kit, threads):
    """The kit copy's .work/threads.txt on host (onboard_room.threads reads it at each start); None, or why not."""
    rc, got, err = _ps(host, "$k='%s'; if (Test-Path -LiteralPath \"$k/.git\") { New-Item -ItemType Directory -Force \"$k/.work\" | Out-Null; "
                             "Set-Content -LiteralPath \"$k/.work/threads.txt\" -Value '%s' -Encoding ascii; 'SET' } else { 'no kit copy at ' + $k }"
                       % (kit, threads), 60)
    return None if rc == 0 and got.endswith("SET") else got or err
