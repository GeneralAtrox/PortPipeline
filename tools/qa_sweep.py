"""Run deterministic, isolated headless scene captures and score the five QA gates.

Nearest existing: port/tools/regress.py - checks one kit's goldens, without
asymmetric peers, repeated-load measurements or boundary perturbation.
"""
import argparse
import json
import os
import mmap
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import time
from uuid import uuid4

import psutil

ROOT = Path(__file__).resolve().parents[1]
# tools/wave.py is a job driver, not Python's PCM reader.
if Path(sys.path[0]).resolve() == ROOT / "tools":
    sys.path.pop(0)
sys.path.insert(0, str(ROOT))
from tools import qa_baselines, qa_gates, qa_report
from tools.sync_installed_games import LIB, GAMES


def scene_path(p):
    """A path a QA scene gives (disc, saves): absolute as is; a relative one ("../../../../Integrations/...") is found
    from the kit folder upward, so the scene works from any start folder and from any worktree of the kit."""
    p = Path(p)
    if p.is_absolute():
        return p
    rest = Path(*[part for part in p.parts if part != ".."]) if p.parts else p
    for up in (ROOT, *ROOT.parents):
        if (up / rest).exists():
            return (up / rest).resolve()
    return (ROOT / p).resolve()


def resolve(game):
    slug = game["game"]
    entry = LIB.get(game.get("catalogue", slug), {})
    if game["console"] == "n64" and "folder" in game:
        root = GAMES / game["folder"]
        entry = dict(exe=root/"n64_run.exe", source=root/"cart.z64")
    paths = {key: scene_path(game[key]) if key in game else Path(entry.get(key, ROOT/".work"/slug/key)).resolve()
             for key in ("exe", "source")}
    if "image" in entry:
        paths["image"] = entry["root"] / entry["image"]
    if "gameDir" in entry:
        paths["game_dir"] = entry["root"] / entry["gameDir"]
    # QA builds (tools/qa/n64_build.py, relink_build.py) carry the boundary probe.
    built, name = ROOT/".work/qa-builds"/game["console"]/slug, paths["exe"].name
    if (built/name).is_file():
        paths["exe"] = built/name
        if (built/"cart.z64").is_file():
            paths["source"] = built/"cart.z64"
    asan = built.with_name(slug+"-asan")/name
    if asan.is_file():
        paths["asan"] = asan
    for key in paths:
        override = os.getenv(f"DP_QA_{slug.upper()}_{key.upper()}")
        if override:
            paths[key] = Path(override).resolve()
    return paths


class Runner:
    def __init__(self, game, scene, paths, out, timeout, extra_args=()):
        self.game, self.scene, self.paths = game, scene, paths
        self.extra_args = extra_args  # port options every run of this Runner adds (tools/qa/level_sweep.py)
        self.console = game["console"]
        self.frame = scene["frame"]
        self.stop = scene.get("vblank", self.frame + 2)
        # A file-only state can start on the requested frame. Capture the
        # next eleven frames in that case instead of requesting past frames.
        self.first = max(1, self.frame-11)
        if "state" in scene and "replay" not in scene:
            self.first = self.frame
        self.stop += max(0, self.first+11-self.frame)
        self.out, self.timeout = out, timeout
        self.temp = out / "temp"
        self.temp.mkdir()
        for key in ("state", "replay", "seed_state"):
            if key in scene and qa_baselines.digest(ROOT/scene[key]) != scene[key+"_sha256"]:
                raise ValueError(f"changed {key} input")
        with paths["exe"].open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as exe:
            self.boundary = exe.find(b"DP_BOUNDARY_PERTURB") >= 0
            self.reload = exe.find(b"DP_QA_RELOAD") >= 0
        self.audio = "mix.pcm" if self.console == "xbox" else "mix.wav"

    def command(self, folder, role="", port=None, **opts):
        c, n, s = self.console, self.frame, self.scene
        xbox, gc, n64 = c == "xbox", c == "gamecube", c == "n64"
        wide, stem = opts.get("wide"), opts.get("stem")
        audit = xbox and (wide or role or stem)
        save_dir = opts.get("save_dir")
        checkpoint = opts.get("checkpoint")
        record = checkpoint or opts.get("checkpoint_state") or opts.get("reload") or opts.get("seed") or "--state-save" in self.extra_args
        cmd = [self.paths["asan" if opts.get("asan") else "exe"]]
        if cmd[0].suffix == ".py":
            cmd.insert(0, sys.executable)
        cmd += ["--no-window" if audit else "--headless", "--no-dialog", "--live-input", "off",
                "--settings", "none", "--record", "on" if record else "off", "--data-directory", folder, "--log",
                folder/"run.log", "--present", "tick", "--iso" if xbox or gc else "--rom" if c == "gba" else "--disc",
                self.paths["source"]]
        if xbox:
            cmd += ["--xbox-deterministic", "1"]
            if audit:
                cmd.append("--xbox-display-audit")
        elif n64:
            cmd += [*(["--save-dir", save_dir] if save_dir else ["--volatile"]),
                    "--measure-from", str(max(1, n-120)), *self.game.get("args", [])]
            if "audio_window" in s:
                cmd += ["--wav-from", str(max(0, n-s["audio_window"]))]
        else:
            cmd += ["--fixed-clock", "1"]
        if "image" in self.paths:
            cmd += ["--image", self.paths["image"]]
        if c == "xbox360":
            entry = LIB.get(self.game.get("catalogue", self.game["game"]), {})
            if "entry" in entry:
                cmd += ["--entry", entry["entry"]]
        if c == "saturn":
            cmd += ["--fallback", "on", "--save", (save_dir or folder)/"save.bin"]
        elif save_dir and not n64:
            cmd += ["--save-dir", save_dir]
        if opts.get("checkpoint_state"):
            cmd += ["--state-keep-vblank", "--state-load", f"1:{opts['checkpoint_state']}"]
            if s.get("input"):
                cmd += ["--input", s["input"]]
            for pad in s.get("pads", self.game.get("pads", [])):
                cmd += ["--pad", pad]
        elif opts.get("restore"):
            cmd += ["--state-load", f"1:{self.out/'seed/states/slot1.state'}"]
        elif "replay" in s or "state" in s:
            if "replay" in s:
                cmd += ["--replay", ROOT/s["replay"]]
                if "seed_state" in s:  # the recording continues from this state
                    cmd += ["--state-load", f"1:{ROOT/s['seed_state']}"]
            else:
                cmd += ["--state-load", f"1:{ROOT/s['state']}"]
        elif role != "guest":
            if s.get("input"):
                cmd += ["--input", s["input"]]
            for pad in s.get("pads", self.game.get("pads", [])):
                cmd += ["--pad", pad]
        size = {"host": "2560x1600", "guest": "1280x720"}.get(role, "1280x720" if wide else "640x480")
        cmd += ["--size", size]
        if wide or role:
            cmd += ["--aspect", "16:10" if role == "host" else "16:9"]
            if xbox:
                cmd += ["--internal-res", size, "--msaa", "2x" if role == "guest" else "1x"]
        elif stem:
            if stem != "control":
                cmd += ["--audio-stem", stem+"=mute"]
        else:
            cmd += ["--addons", "off"]
        if role:
            addr = port if role == "host" else "127.0.0.1:"+port
            if xbox:
                cmd += ["--xbox-net-host" if role == "host" else "--xbox-net-join", addr,
                        "--xbox-net-frames", str(n)]
            else:
                cmd += ["--net-port", port, "--stop-at", str(n)]
                cmd += ["--net", "host", "--net-wait", "1"] if role == "host" else ["--net", "127.0.0.1"]
        else:
            stop = n + 1 if opts.get("checkpoint_state") else self.first+11 if n64 else self.stop
            cmd += ["--frames" if n64 or c == "gba" else "--stop-at", str(stop),
                    "--play-summary", "on"]
            if not wide:
                cmd += ["--audio-pcm" if xbox else "--wav" if n64 or c == "saturn" else "--audio-dump",
                        folder/self.audio]
            if not stem and not opts.get("checkpoint_state"):
                frames = range(self.first, self.first+12)
                if n64:
                    for i in frames:
                        cmd += ["--shot", f"{i},shots/frame_{i:06}.png"]
                elif c == "gba":
                    cmd += ["--gba-frame-dump", folder/"frames.rgba"]
                elif xbox or gc:
                    cmd += ["--shot-frames", ",".join(map(str, frames))]
                else:
                    cmd += ["--dump-frames", ",".join(map(str, frames)), "--dump-dir", folder/"shots"]
        if checkpoint:
            if c not in ("gba", "xbox360"):
                cmd += ["--state-save", f"{max(1, n-2)}:1"]
            cmd += ["--scene-dump-at", str(n), "--scene-state", "off", "--scene-dir", folder/"scene"]
            if c in ("gamecube", "xbox", "gba", "dreamcast", "n64"):
                at = max(1, n-1) if xbox else n
                cmd += ["--fcap-pack", f"{checkpoint / 'gpupack'}:{at}"]
        if opts.get("reload"):
            cmd += ["--state-save", f"{max(1, n-90)}:1", "--state-load", f"{n}:1"]
        if opts.get("seed"):
            cmd += ["--state-save", f"{max(1, n-60)}:1"]
        return list(map(str, [*cmd, *self.extra_args]))

    def start(self, name, perturb=False, **opts):
        folder = self.out/name
        (folder/"shots").mkdir(parents=True)
        env = dict(os.environ, TEMP=str(self.temp), TMP=str(self.temp), TMPDIR=str(self.temp),
                   PORT_DATA_DIR=str(folder), SDL_AUDIO_DRIVER="dummy", SDL_AUDIODRIVER="dummy")
        env.pop("DP_BOUNDARY_PERTURB", None)
        env.pop("DP_QA_RELOAD", None)
        if opts.get("reload"):
            env["DP_QA_RELOAD"] = "1"
        if perturb:
            env["DP_BOUNDARY_PERTURB"] = "clock"
        if "seed_saves" in self.scene and not opts.get("save_dir"):  # a writable copy per run
            shutil.copytree(scene_path(self.scene["seed_saves"]), folder/"saves")
            opts["save_dir"] = folder/"saves"
        if "game_dir" in self.paths:
            env.update(XB_GAME_DIR=str(self.paths["game_dir"]), XB_SAVE_DIR=str(folder/"saves"))
        if opts.get("checkpoint"):
            pack = str(opts["checkpoint"] / "gpupack")
            if self.console == "xbox":
                env.update(XBP_WRITE_GPUPACK=pack, XBP_GPUPACK_FRAME=str(self.frame))
            elif self.console == "dreamcast":
                env["PVR_WRITE_GPUPACK"] = pack
            elif self.console == "saturn":
                env.update(SAT_WRITE_GPUPACK=pack, SAT_GPUPACK_VB=str(self.frame))
            elif self.console == "gamecube":
                env.update(GC_WRITE_GPUPACK=pack, GC_GPUPACK_FRAME=str(self.frame))
            elif self.console == "xbox360":
                env.update(XB_FCAP_DIR=str(folder), XB_FCAP_AT=str(self.frame-1))
        cmd = self.command(folder, **opts)
        (folder/"command.json").write_text(json.dumps(cmd, indent=2), encoding="utf-8")
        with (folder/"stdout.log").open("wb") as log:
            return subprocess.Popen(cmd, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def log(self, name):
        return (self.out/name/"run.log").read_text(encoding="utf-8", errors="replace")

    def run(self, name, **opts):
        proc = self.start(name, **opts)
        deadline = time.monotonic()+self.timeout
        child = psutil.Process(proc.pid)
        peak = {}
        samples = []
        log_path = self.out/name/"run.log"
        offset = 0
        pending = b""

        def observe_loads():
            nonlocal offset, pending
            if not opts.get("reload") or not log_path.exists():
                return
            with log_path.open("rb") as log:
                log.seek(offset)
                lines = (pending + log.read()).split(b"\n")
                pending, offset = lines.pop(), log.tell()
            for line in lines:
                if b"QA reload:" in line:
                    sample = {k.decode(): int(v) for k, v in re.findall(rb"(\w+)=(\d+)", line)}
                    sample["temp_files"] = sum(p.is_file() for p in self.temp.rglob("*"))
                    samples.append(sample)

        try:
            while proc.poll() is None:
                if time.monotonic() > deadline:
                    raise TimeoutError(f"{name} exceeded {self.timeout}s")
                try:
                    rss = child.memory_info().rss
                    handles = child.num_handles() if os.name == "nt" else child.num_fds()
                    peak["rss"] = max(peak.get("rss", 0), rss)
                    peak["handles"] = max(peak.get("handles", 0), handles)
                except psutil.NoSuchProcess:
                    break
                observe_loads()
                time.sleep(.02)
            if proc.wait(timeout=2):
                raise ValueError(f"{name} exit {proc.returncode}, see {name}/run.log and stdout.log")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        if opts.get("reload"):
            observe_loads()
            return samples
        if self.console == "gba" and (self.out/name/"frames.rgba").exists():
            from PIL import Image
            raw = self.out/name/"frames.rgba"
            size = 240 * 160 * 4
            with raw.open("rb") as stream:
                stream.seek((self.first - 1) * size)
                for i in range(self.first, self.first + 12):
                    image = Image.frombytes("RGBA", (240, 160), stream.read(size))
                    image.save(self.out/name/"shots"/f"frame_{i:06d}.png")
            raw.unlink()
        peak["temp_files"] = sum(p.is_file() for p in self.temp.rglob("*"))
        log = self.log(name)
        for key, value in re.findall(r"\b(vram_bytes|live_objects)=(\d+)", log):
            peak[key] = int(value)
        (self.out/name/"resources.json").write_text(json.dumps(peak), encoding="utf-8")
        return peak

    def peers(self, perturb=False):
        prefix = "boundary" if perturb else "net"
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(("127.0.0.1", 0))
            port = str(sock.getsockname()[1])
        procs = []
        deadline = time.monotonic()+self.timeout
        try:
            for role in ("host", "guest"):
                name = f"{prefix}/{role}"
                proc = self.start(name, role=role, port=port, perturb=perturb and role == "guest")
                procs.append(proc)
                if role == "host":
                    time.sleep(.4)
            while any(p.poll() is None for p in procs):
                if any(p.poll() for p in procs):
                    break
                if time.monotonic() >= deadline:
                    raise TimeoutError(f"{prefix} peer timeout")
                time.sleep(.05)
            exits = [p.poll() for p in procs]
        finally:
            for proc in procs:
                if proc.poll() is None:
                    proc.kill()
                proc.wait()
        return exits, [self.log(f"{prefix}/{role}") for role in ("host", "guest")]


def sweep(args, game, scene):
    slug, sid = game["game"], scene["id"]
    folder = args.out / slug / sid / uuid4().hex[:8]
    folder.mkdir(parents=True)
    row = dict(game=slug, console=game["console"], scene=sid, frame=scene["frame"],
               evidence=folder.relative_to(args.out).as_posix())
    paths = resolve(game)
    missing = [f"Missing {k} {p}" for k, p in paths.items() if k != "asan" and not (p.is_dir() if k == "game_dir" else p.is_file())]
    if missing:
        return dict(row, status="SKIP", gates={"capture": dict(status="SKIP", missing=missing)})
    try:
        runner = Runner(game, scene, paths, folder, args.timeout)
        ref = qa_baselines.load(args.baselines / game["console"] / slug / sid, scene["frame"])
        gates = qa_gates.evaluate(runner, ref)
    except Exception as exc:
        gates = {"capture": dict(status="FAIL", issues=[str(exc)])}
    states = {v["status"] for v in gates.values()}
    status = "FAIL" if "FAIL" in states else "PARTIAL" if "PARTIAL" in states else "PASS"
    return dict(row, status=status, gates=gates)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", default="all")
    parser.add_argument("--console", type=str.lower)
    parser.add_argument("--tier", choices=("fast", "full"), default="fast")
    parser.add_argument("--scene")
    parser.add_argument("--out", type=Path, default=ROOT/".work/qa")
    parser.add_argument("--manifests", type=Path, default=qa_baselines.SCENES)
    parser.add_argument("--baselines", type=Path, default=qa_baselines.BASELINES)
    parser.add_argument("--timeout", type=int, default=240, help="seconds per capture or peer pair")
    args = parser.parse_args()
    args.out = args.out.resolve()
    rows = []
    for path in sorted(args.manifests.glob("*.json")):
        if args.game not in ("all", path.stem):
            continue
        game = json.loads(path.read_text(encoding="utf-8"))
        if args.console and args.console != game["console"]:
            continue
        for scene in game["scenes"]:
            if args.scene and args.scene != scene["id"]:
                continue
            if not args.scene and args.tier == "fast" and not scene.get("fast"):
                continue
            print(game["game"], scene["id"], flush=True)
            rows.append(sweep(args, game, scene))
            print(rows[-1]["status"], flush=True)
            status = qa_report.write(args.out, rows)
    if not rows:
        parser.error("no matching scenes")
    print(args.out / "QA_REPORT.md")
    return int(status == "FAIL")


if __name__ == "__main__":
    sys.exit(main())
