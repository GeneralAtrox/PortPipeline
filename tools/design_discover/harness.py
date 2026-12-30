"""Branch deterministic headless runs from a player-one recording or checkpoint.
Nearest existing: automap.py - explores screens, never branches RAM or Lua interventions.
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.append(str(Path(__file__).resolve().parents[1]))
import own_stop  # noqa: E402

NEUTRAL = (0, 0, 0, 0, 0)
PADS = {"idle": NEUTRAL, "idle_repeat": NEUTRAL, "move_L": (64, 0, 0, -128, 0),
        "move_R": (128, 0, 0, 127, 0), "move_U": (16, 0, 0, 0, -128),
        "move_D": (32, 0, 0, 0, 127), "move_half": (0, 0, 0, 64, 0),
        "act_A": (4, 0, 0, 0, 0), "act_B": (2, 0, 0, 0, 0),
        "act_X": (1024, 0, 0, 0, 0), "act_Y": (512, 0, 0, 0, 0),
        "act_L": (0, 255, 0, 0, 0), "act_R": (0, 0, 255, 0, 0),
        "combat_passive": NEUTRAL}
BASE = ("idle", "idle_repeat", "move_L", "move_R", "move_U", "move_D", "move_half")
ACTS = ("act_A", "act_B", "act_X", "act_Y", "act_L", "act_R")
COMBAT = ("combat_passive", "combat_approach", "combat_attack_A", "combat_attack_B", "combat_attack_XY")
# standard: the fast movement run; combat: movement and the five combat branches; full: everything.
PROFILES = {"standard": BASE + ACTS + COMBAT[:1] + COMBAT[2:3], "combat": BASE + COMBAT, "full": BASE + ACTS + COMBAT}


def schedule(branch, start, end, lead):
    """The scripted pad rows (vblank, buttons, L, R, x, y) of a combat branch: walk into the enemy for `lead` frames, then
    fight. Only changes are written. Buttons: B 2, A 4, UP 16, L 64, R 128, Y 512, X 1024."""
    up, rows, last = PADS["move_U"], [], None
    for v in range(start, end):
        t = v - start
        walk = t < lead
        if branch == "combat_approach":
            state = up if walk else NEUTRAL
        elif branch == "combat_attack_A":  # shot or stomp, with a gentle sweep that changes sides every 30 frames
            side = (64, -64) if t // 30 % 2 else (128, 64)
            state = ((4 if t % 6 < 3 else 0) | side[0], 0, 0, side[1], 0)
        elif branch == "combat_attack_B":
            state = up if walk else ((2 if t % 6 < 3 else 0), 0, 0, 0, 0)
        else:  # combat_attack_XY: punch and kick in turn
            state = up if walk else ((1024 if t // 6 % 2 else 512), 0, 0, 0, 0)
        if state != last:
            rows.append((v, *state))
            last = state
    return rows


def recording(path):
    b = path.read_bytes()
    if b[:8] != b"PORTREC1":
        raise ValueError("invalid ptrec")
    word = lambda k: struct.unpack_from("<I", b, k)[0]
    p = 12 + word(8)
    changes = [row[1:] for row in struct.iter_unpack("<IIIBBbb", b[p+4:p+4+word(p)])]
    for _ in range(4):
        p += 4 + word(p)
    return changes, word(p+4)


def launch(cmd, path, timeout):
    with (path / "output.txt").open("wb") as output:
        p = subprocess.Popen(cmd, cwd=path, creationflags=0x08000000 if os.name == "nt" else 0,
                             env=dict(os.environ, TEMP=str(path), TMP=str(path)),
                             stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT)
        try:
            return p.wait(timeout)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                own_stop.tree(p.pid)
            else:
                p.kill()
            p.wait()
            return 124


def reach(exe, args, work, timeout):
    tool = Path(__file__).resolve().parents[2] / "port/tools/automap.py"
    out = work / "map"
    rc = launch([sys.executable, tool, "--exe", exe, "--out", out, "--work", work,
                 "--jobs", "1", "--budget", str(timeout), "--", *args], work, timeout+120)
    if rc:
        raise RuntimeError(f"automap exit {rc}")
    for node in json.loads((out/"map.json").read_text())["nodes"]:
        if node["status"] == "control":
            return node["point"][1], ",".join(f"{b}@{vb}" for b, vb in node["route"])
    raise ValueError("automap did not reach in_control")


class Harness:
    def __init__(self, exe, args, work, seed=None, start=None, length=60, timeout=120, console="", profile="standard"):
        self.exe, self.args, self.work = exe.resolve(), args, work.resolve()
        self.timeout, self.console, self.branches = timeout, console, PROFILES[profile]
        self.work.mkdir(parents=True, exist_ok=True)
        self.changes, self.options = [], []
        if seed and seed.suffix == ".ptrec":
            self.changes, end = recording(seed)
            start = start or end
        elif seed and seed.suffix == ".state":
            if not start:
                sibling = seed.with_suffix(".json")
                start = json.loads(sibling.read_text())["scene"]["state_vblank"]
            self.options = ["--state-load", f"1:{seed.resolve()}"]
        elif not start:
            start, script = reach(self.exe, args, self.work, timeout)
            self.options = ["--input", script]
        if start < 2 or length < 8:
            raise ValueError("invalid vblank window")
        self.start, self.end = start, start+length

    def run(self, branch, extra=(), label=None):
        d = Path(tempfile.mkdtemp(prefix=(label or branch)+"_", dir=self.work))
        log, trace, pad = d/"game.log", d/"memory.ramf", d/"pad.bin"
        samples = [r for r in self.changes if r[0] < self.start]
        if branch in COMBAT[1:]:
            samples.extend(schedule(branch, self.start, self.end, min(45, (self.end-self.start)//3)))
        else:
            samples.append((self.start, *PADS[branch]))
        pad.write_bytes(struct.pack("<I", len(samples))+b"".join(struct.pack("<IIBBbb", *r) for r in samples))
        (d/"saves").mkdir()
        cmd = [self.exe, *self.args, "--headless", "--no-dialog", "--live-input", "off",
               "--record", "off", "--fixed-clock", "1", "--present", "tick", "--log", log,
               "--data-directory", d, "--save-dir", d/"saves", "--seconds", str(self.timeout),
               "--stop-at", str(self.end), "--qa-pad-route", pad, "--qa-radar", d/"radar.txt",
               "--qa-ram-stream", f"{trace}@{self.start}:{self.end}", *self.options]
        if self.console == "n64":
            cmd += ["--render-from", str(self.start-2), "--frames", str(self.end+1), "--shot", f"{self.end},{d/'end.png'}"]
        else:
            cmd += ["--scene-state", "off", "--scene-dir", d, "--scene-dump-at", str(self.end),
                    "--dump-dir", d, "--dump-frames", str(self.end)]
        if self.console in ("xbox", "gamecube"):
            cmd += ["--shot-frames", str(self.end)]
        if "--mod" not in extra:
            cmd += ["--addons", "off"]
        rc = launch(cmd+list(extra), d, self.timeout+10)
        text = log.read_text(errors="replace") if log.exists() else ""
        if "--state-load" in self.options and self.console == "n64" and "restored VI" not in text:
            rc = rc or 125
        shots = sorted(p for p in d.rglob("*") if p.suffix.lower() in (".bmp", ".png", ".rgb"))
        rgb = None
        if shots:
            from PIL import Image
            p = shots[-1]
            pixels = p.read_bytes() if p.suffix == ".rgb" else Image.open(p).convert("RGB").tobytes()
            rgb = hashlib.sha256(pixels).hexdigest()
        radar = d/"radar.txt"
        frames = radar.read_text().splitlines() if radar.exists() else []
        digest = None
        if trace.exists():
            with trace.open("rb") as f:
                digest = hashlib.file_digest(f, "sha256").hexdigest()
        result = dict(branch=branch, exit=rc, rgb=rgb, log=str(log), trace=str(trace),
                      radar_frames=len(frames), radar_objects=sum(len(json.loads(x.split(" ", 1)[1])["objects"])
                                                                 for x in frames),
                      vm_started="lua_mods: *mod:" in text, disabled="lua_mods: disabling" in text,
                      ram=digest)
        (d/"run.json").write_text(json.dumps(result, indent=2))
        return result

    def collect(self):
        runs = {}
        for key in self.branches:
            run = runs[key] = self.run(key)
            print(key, run["exit"], run["radar_frames"], run["rgb"], flush=True)
            if run["exit"] or not run["ram"] or not run["radar_frames"]:
                break
        return runs
