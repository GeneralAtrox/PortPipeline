"""Route check: one game's disc through the Game Monitor's own steps, exactly as his buttons start them, on a fresh folder.

    py -3.12 tools/route_check.py --disc "<disc .cue/.gdi/...>" [--machine laptop2|MAGNUS] [--minutes 150] [--keep] [--out FILE]
        it runs on its own, outside the shell or session that starts it, and prints where its log and verdict will be;
        --attached stays in this shell; --status says what is running; --threads 10-19 keeps the build machine's jobs on those threads
    (also `py -3.12 tools/gm.py route <disc>`, which adds the fixer between tries)

A proof tool, not a test suite (the user's rule: no test cases). It starts a private copy of the Game Monitor from THIS kit
(tools/gm_app.py: no browser, its own data folder) and presses the same routes his page presses, in his order:
  1. Onboard        POST /api/wizard/start  (the "Onboard a new game" wizard: disc, name, machine; machine: its first offer)
  2. Raw C          POST /api/run/start step 1 (his press; the chain carries the passes on by itself, gm_chain.py)
  3. Boot to menu   POST /api/run/start step 2, unless Raw C's route already tried the boot (the page then shows that result)
Each step's answer is read back from GET /api/run/<game>?step=N, the same answer his page draws, and said as one of:
  pass | fault (the first error) | edge (the named kit gap from tools/AutoOnboard/support.json, onboard_support.py).
Nothing is set by hand: the only differences from his app are the data folder (fresh), a private launcher catalogue, the games folder (a fresh folder in
the main checkout's .work/rr, a short path, holding hard links to the disc's files) and the build machine's kit copy (its own, own_dp(): a route
never moves his shared copy under a run of his). Everything else in his settings file is used as it is; a kit
settings file that differs from his app's is a fault. The fresh folders (here and on the build machine) are deleted at the end;
the verdict stays in .work/route-check/last/<console>.json. A route that was killed is cleared by the next one (tools/route_left.py). The checkout must be committed: the build machine gets the commit.

Nearest existing: gm_auto.py - the app's own whole-route runner; it walks the same steps inside the app through gm_steps.py; this
drives the app from outside, as his clicks do, so the HTTP routes, the wizard and the settings are proven too.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path, PureWindowsPath

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gm_app  # noqa: E402
import onboard_paths  # noqa: E402
import route_left  # noqa: E402
from gm_app import STEPS, Fault, Spent, Unfinished, judge  # noqa: E402

WORK = gm_app.KIT / ".work" / "route-check"
ORDER = (0, 1, 2)


def own_dp(shared):
    """The route's own kit copy on a build machine: `route` beside his shared copy (laptop2 Projects/DecompPipeline/.work/route,
    MAGNUS dpx/DecompPipeline/route). The route brings it to this commit; his shared copy and the runs on it are never touched."""
    return str(Path(str(shared).replace("\\", "/")).parent / "route").replace("\\", "/")


class Route:
    def __init__(self, a):
        self.a, self.t0, self.app, self.gid, self.remote, self.host = a, time.time(), None, None, None, None
        self.remote_run = None
        self.disc = Path(a.disc).resolve()
        self.his = gm_app.his_settings()
        integ = Path(self.his["game_monitor"]["integrations"])
        try:
            self.con_folder = self.disc.relative_to(integ).parts[0]
        except ValueError:
            raise SystemExit("The disc must be under his games folder (%s), so its console is known." % integ)
        self.con = gm_app.con_key(self.con_folder)
        self.name = a.name or "RouteCheck%s" % re.sub(r"\W", "", self.con_folder)
        self.rec = route_left.Record(self.con_folder, a.keep)
        self.run = self.rec.run
        self.integ = self.run / "Integrations"
        self.game_dir = self.integ / self.con_folder / self.name

    def press_limit(self):
        """Each press (and each press again after a fix) gets the full --minutes from when it starts. One deadline for the whole
        route let earlier steps and the fixer's time eat a later press's budget: a Raw C press after two fixes was stopped 5 minutes
        in, while still translating, at the route's 170-minute mark."""
        assert self.a.minutes >= 5, "--minutes %s is too short for a step press" % self.a.minutes
        # The private app must be up for the whole press: start() reuses it when it answers, else starts it again on the same data
        # folder (the game, its runs and chain stay), as after a fix (gm.py stops it so the fixed app code loads).
        left = self.t0 + self.a.total * 60 - time.time()
        if left < 300:  # the whole route's bound: said as the check's own state, so no fixer starts and clean() still runs
            raise Spent("setup", "the route's total limit (%d min) is reached; nothing more is pressed" % self.a.total)
        self.app.start(int(left) + 600)
        return time.time() + min(self.a.minutes * 60, left)

    def setup(self):
        gm_app.same_settings()
        # Register runs locally at the end of Raw C. Check its destination before starting any remote work.
        private = onboard_paths.route_catalogue(self.game_dir)
        if (self.game_dir.resolve().parent != (self.integ / self.con_folder).resolve()
                or private != self.run.resolve() / "Base" / "data" / "catalogue.json"):
            raise Fault("setup", "the route project is outside its private run folder")
        self.rec.save()
        game = self.game_dir / self.disc.parent.name
        game.mkdir(parents=True)
        for f in self.disc.parent.iterdir():  # the disc's own folder: the image and the tracks it names
            if f.is_file():
                try:
                    os.link(f, game / f.name)
                except OSError:
                    shutil.copyfile(f, game / f.name)
        s = json.loads(json.dumps(self.his))
        source = Path(s["game_monitor"]["phangrade"]) / "Base" / "data" / "catalogue.json"
        if not source.is_file():
            raise Fault("setup", f"cannot copy the Game Monitor catalogue from {source}")
        private.parent.mkdir(parents=True)
        shutil.copyfile(source, private)
        s["phangrade_base"] = str(private.parents[1])
        s["game_monitor"]["route_catalogue"] = str(private)
        s["game_monitor"]["integrations"] = str(self.integ).replace("\\", "/")
        s["onboard_remote_dp"] = {h: own_dp(v) for h, v in (self.his.get("onboard_remote_dp") or {}).items()}
        (self.run / "settings.json").write_text(json.dumps(s, indent=1), encoding="utf-8")
        # The private app outlives every press it may make: each step, and each press again after a fix (gm.py --fix, at most 3).
        # clean() stops it at the end, so this only bounds a route that died without cleaning.
        self.app = gm_app.App(self.run / "data", self.run / "settings.json").start(self.a.total * 60 + 600)

    def busy_guard(self):
        """A run on the build machine (his or an agent's) shares the kit copy there that this route brings to this commit: never under it."""
        self.host = next((h for h in self.his.get("onboard_remote_dp", {}) if h.lower() == self.a.machine.lower()), None)
        if not self.host:
            raise Fault("setup", "%s is not a build machine in his settings (onboard_remote_dp)" % self.a.machine)
        # Only jobs of THAT kit copy (onboard_remote_dp) share what this route syncs: a job run from another checkout there (his own
        # cards, other clones) neither blocks it nor is touched by it, so it is not counted. A job is of the copy when its own command
        # line names the copy's folder, or a parent's (never one younger than its child: that number was another program's before) does (autoonboard's children run with cwd there and may use relative paths).
        kit = own_dp(self.his["onboard_remote_dp"][self.host]).replace("/", "\\").rstrip("\\").lower() + "\\"
        assert len(kit) > 4, "onboard_remote_dp[%s] is not a folder: %r" % (self.host, kit)
        ps = ("$k='%s'; $all=@(Get-CimInstance Win32_Process); $by=@{}; foreach ($p in $all) { $by[[int]$p.ProcessId]=$p }; "
              "function Test-Kit($p) { for ($i=0; $p -and $i -lt 32; $i++) { if ((\"$($p.CommandLine)\" -replace '/', '\\').ToLower().Contains($k)) { return $true }; "
              "$q=$by[[int]$p.ParentProcessId]; if ($q -and $q.CreationDate -gt $p.CreationDate) { return $false }; $p=$q }; return $false }; "
              "@($all | Where-Object { $_.CommandLine -match 'autoonboard|dp_judge|translate_backlog|build\\.py' -and (Test-Kit $_) }).Count"
              % kit.replace("'", "''"))
        # It waits (bounded) for the jobs there to end, as it says, rather than faulting at once: a busy machine is not a kit fault.
        w0 = time.time()
        until = min(self.t0 + self.a.minutes * 60, w0 + self.a.wait * 60)  # the route's setup bound, not a press's
        while True:
            r = subprocess.run(["ssh", self.host, "powershell", "-NoProfile", "-Command", "-"], input=ps, capture_output=True, text=True, timeout=60)
            n = ((r.stdout or "").strip().splitlines() or ["?"])[-1].strip()
            if r.returncode:
                raise Fault("setup", "could not ask %s for its running kit jobs (ssh rc %s): %s" % (self.a.machine, r.returncode, (r.stderr or "").strip()[-120:]))
            if n == "0":
                return
            if time.time() + 60 > until:
                raise Fault("setup", "%s is busy (%s job process(es) of its kit copy still running after a %d min wait); the route check needs that copy free"
                            % (self.a.machine, n, round((time.time() - w0) / 60)))
            print("  %s busy (%s kit job process(es)); waiting for a free machine" % (self.a.machine, n), flush=True)
            time.sleep(60)

    def there(self):
        """The route's folder on the build machine, noted before anything is made there, so a killed route can be cleared; its threads."""
        sys.path.insert(0, str(gm_app.APP))
        import gm_hosts
        fresh = gm_hosts.new_game_dir({"dir": str(self.game_dir)}, self.a.machine)
        self.remote_run = str(PureWindowsPath(fresh).parents[2]).replace("\\", "/") if fresh else None
        self.rec.save(host=self.host, machine=self.a.machine, remote=self.remote_run)
        if self.a.threads:
            kit = own_dp(self.his["onboard_remote_dp"][self.host])
            self.rec.save(threads=kit + "/.work/threads.txt")
            why = route_left.set_threads(self.host, kit, self.a.threads)
            if why:
                raise Fault("setup", "could not set the threads on %s: %s" % (self.a.machine, why))

    def neighbours(self):
        """Optional (--neighbours), never the gate's run. A new game in his console folder sits beside his other games there, and the Dreamcast symbols stage names library
        functions from those neighbours (onboard_dclib.sources). So the fresh console folder on the build machine gets a junction
        (a link, read only by the stage) to each folder of his console folder there; clean() unlinks them before deleting."""
        sys.path.insert(0, str(gm_app.APP))
        import gm_hosts
        real = Path(self.his["game_monitor"]["integrations"]) / self.con_folder
        there = gm_hosts.new_game_dir({"dir": str(real / "x")}, self.a.machine)
        fresh = gm_hosts.new_game_dir({"dir": str(self.game_dir)}, self.a.machine)
        if not there or not fresh:
            raise Fault("setup", "no projects root for %s in his settings" % self.a.machine)
        ps = ("$r='%s'; $f='%s'; New-Item -ItemType Directory -Force -Path $f | Out-Null; $n=0; "
              "if (Test-Path -LiteralPath $r) { Get-ChildItem -LiteralPath $r -Directory | Where-Object { $_.Name -ne 'play' -and $_.Name -ne '%s' } | "
              "ForEach-Object { New-Item -ItemType Junction -Path (Join-Path $f $_.Name) -Target $_.FullName | Out-Null; $n++ } }; $n"
              % (Path(there).parent, Path(fresh).parent, self.name))
        r = subprocess.run(["ssh", self.host, "powershell", "-NoProfile", "-Command", "-"], input=ps, capture_output=True, text=True, timeout=120)
        if r.returncode:
            raise Fault("setup", "could not link his %s folder on %s: %s" % (self.con_folder, self.a.machine, (r.stderr or r.stdout).strip()[-120:]))

    def onboard(self):
        """The wizard's Onboard the first time; Onboard's own button (step 0) on a try after a fix."""
        if self.gid:
            return self.app.press(self.gid, 0, self.a.machine, self.con, self.press_limit())
        w = self.app.call("/api/wizard")
        c = next((c for c in w["consoles"] if c["folder"] == self.con_folder), None)
        if not c:
            raise Fault(STEPS[0], "the wizard lists no %s console" % self.con_folder)
        d = next((d for d in c.get("discs") or [] if Path(d["dir"]).name == self.name), None)
        if not d:
            raise Fault(STEPS[0], "the wizard did not find the disc in %s (level %s: %s)" % (self.integ / self.con_folder, c.get("level"), c.get("why", "")))
        img = next((x["path"] for x in d["images"] if Path(x["path"]).name == self.disc.name), d["images"][0]["path"])
        body = {"con": c["name"], "folder": d["dir"], "disc": img, "name": self.name}
        pv = self.app.call("/api/wizard/preview", body)
        if not pv.get("ok"):
            raise Fault(STEPS[0], "the wizard will not start it: " + pv.get("why", ""))
        if not self.a.machine:  # the wizard's own first offer, as his page preselects it
            self.a.machine = next((p["m"] for p in pv["picks"] if p.get("ok") and p["m"] != "Main laptop"), "")
        self.busy_guard()
        self.there()
        if self.a.neighbours:
            self.neighbours()
        p = next((p for p in pv["picks"] if p["m"] == self.a.machine), None)
        if not p or not p.get("ok"):
            raise Fault(STEPS[0], "%s is not offered: %s" % (self.a.machine, (p or {}).get("why") or "not listed"))
        self.gid = self.app.call("/api/wizard/start", dict(body, machine=self.a.machine))["gid"]
        i = self.app.wait(self.gid, 0, self.press_limit())
        argv = [str(x) for x in i["last"].get("argv") or []]
        if "--remote-project" in argv:
            self.remote = argv[argv.index("--remote-project") + 1]
        return judge(0, i)

    def step(self, n):
        if n == 0:
            return self.onboard()
        end = self.press_limit()
        if n == 2:
            i = self.app.info(self.gid, 2)
            if i.get("plain_fail"):  # Raw C's route (Dreamcast) already tried the boot: the page shows that result and offers no press
                return judge(2, i)
        return self.app.press(self.gid, n, self.a.machine, self.con, end)

    def clean(self):
        if self.app and self.gid:
            try:
                self.app.call("/api/run/stop", {"gid": self.gid, "step": 1})
            except Fault:  # nothing running: the usual case
                pass
        if self.app:
            self.app.stop()
        if self.a.keep:
            self.rec.save(ended=True)
            return ["kept %s and %s:%s" % (self.run, self.a.machine, self.remote)]
        return self.rec.clear()


def walk(step_fn, rows, fixer=None, tries=3, ctx=None):
    """The steps in his order; on a fault the fixer (gm.py) gets the step and its first error, then the same step is pressed again,
    up to `tries` fixes per step. A step still running at its press limit is unfinished: pressed again (it resumes) with no fixer,
    until the total limit ends the route there. Stops at the first edge or at a fault left after the last fix. True when it got to the end."""
    for n in (ctx or {}).get("order", ORDER):
        k = 0
        while k <= tries:
            t = time.time()
            setup = False
            try:
                v, text = step_fn(n)
            except Spent as e:
                if rows and rows[-1]["verdict"] == "unfinished":
                    return False  # the step was still going: the route ends unfinished there, not with a fault
                v, text, setup = "fault", e.first, True
            except Unfinished as e:
                v, text = "unfinished", e.first
            except Fault as e:
                v, text, setup = "fault", e.first, e.step == "setup"
            rows.append({"step": STEPS[n], "verdict": v, "text": text, "minutes": round((time.time() - t) / 60, 1), "try": k + 1,
                         **({"edge": gm_app.edge_id(ctx["con"], n, text)} if v == "edge" else {})})
            # A setup fault (the build machine still busy after the bounded wait, its settings) is the check's own state before the
            # step ran: no kit fix changes it, so it stops the route instead of starting the fixer and pressing again at once.
            if v == "unfinished":
                continue
            if v != "fault" or setup or not fixer or k == tries or not fixer(n, text, k + 1):
                break
            k += 1
        if rows[-1]["verdict"] != "pass":
            return False
    return True


def verdict(rows, con_folder, con, disc, machine, t0, cleared, out_path=None):
    reached = [x["step"] for x in rows if x["verdict"] == "pass"]
    out = {"console": con_folder, "disc": str(disc), "machine": machine, "kit": gm_app.git("rev-parse", "HEAD")[:12],
           "tree": gm_app.git("rev-parse", "HEAD^{tree}"), "dirty": bool(gm_app.git("status", "--porcelain", "--untracked-files=no")),
           "at": time.strftime("%Y-%m-%d %H:%M"), "minutes": round((time.time() - t0) / 60, 1), "steps": rows,
           "reached": reached[-1] if reached else "nothing", "ok": bool(rows) and rows[-1]["verdict"] in ("pass", "edge", "unfinished"),
           "up_to": gm_app.onboard_support.up_to(con), "cleared": cleared}
    dest = Path(out_path) if out_path else WORK / "last" / ("%s.json" % con_folder)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(json.dumps(out, indent=1), encoding="utf-8")
    print("ROUTE %s on %s, %s min, kit %s: %s" % (con_folder, machine or "?", out["minutes"], out["kit"], "OK" if out["ok"] else "FAULT"))
    for x in rows:
        print("  %-28s %-5s %s%s" % (x["step"], x["verdict"], "(try %d) " % x["try"] if x.get("try", 1) > 1 else "", x["text"][:300]))
    for c in cleared:
        print("  " + c)
    print("  verdict: %s" % dest)
    return out


def run(a, fixer=None, tries=3):
    if gm_app.git("status", "--porcelain", "--untracked-files=no"):
        print("note: this checkout has uncommitted changes; the build machine gets the last commit only (onboard_remote.sync), and no Route: line can be made")
    left = route_left.clear_dead()  # what a killed route left, here and on the build machine
    for ln in left:
        print("  " + ln, flush=True)
    r, rows, cleared = Route(a), [], []
    try:
        r.setup()
        walk(r.step, rows, (lambda n, text, k: fixer(r, n, text, k)) if fixer else None, tries, {"con": r.con})
    except Fault as e:
        rows.append({"step": e.step, "verdict": "fault", "text": e.first, "minutes": 0})
    except Exception as e:  # noqa: BLE001 (the route check itself failed: said as a fault of the check, never a pass)
        rows.append({"step": "route check", "verdict": "fault", "text": "%s: %s" % (type(e).__name__, e), "minutes": 0})
    finally:
        cleared = left + r.clean()
    return verdict(rows, r.con_folder, r.con, r.disc, a.machine, r.t0, cleared, a.out)


def args(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--disc", required=True)
    ap.add_argument("--machine", default="", help="default: the first machine the wizard offers, as his page preselects")
    ap.add_argument("--name", default="")
    ap.add_argument("--minutes", type=int, default=150, help="each press's limit (every step, and every press again after a fix)")
    ap.add_argument("--total", type=int, default=330, help="the whole route's limit, fixes included; it then cleans up and reports")
    ap.add_argument("--wait", type=int, default=45, help="minutes to wait for the build machine's running kit jobs to end (within --minutes)")
    ap.add_argument("--keep", action="store_true", help="leave the fresh folders (here and there) for an agent to read")
    ap.add_argument("--out", default="")
    ap.add_argument("--neighbours", action="store_true", help="link his console folder's games beside the fresh one (faster naming; "
                    "not the gate's run, which proves a lone new game)")
    ap.add_argument("--threads", default="", help="the build machine's threads this route's jobs may use, e.g. 10-19 (default: all)")
    ap.add_argument("--attached", action="store_true", help="run in this shell, and end with it")
    a = ap.parse_args(argv)
    if a.threads:
        import onboard_room
        onboard_room.parse(a.threads)
    return a


if __name__ == "__main__":
    if sys.argv[1:] == ["--status"]:
        sys.exit(route_left.status(WORK))
    o = args()
    if o.attached:
        sys.exit(0 if run(o)["ok"] else 1)
    sys.exit(route_left.start(sys.argv[1:], Route(o), WORK, (o.total + o.wait) * 60 + 3600))
