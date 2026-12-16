"""Capture an independent reference for --checkpoint route_meta.json.

Nearest existing: tools/qa/dual_oracle.py votes on two N64 references.
Paths are checkpoint-relative. Use source for retail media, gpupack_dir for
GC/Saturn, and optional xemu, flycast, mednafen or xenia settings per route.
"""
import argparse
import math
from contextlib import ExitStack
import json
from pathlib import Path
import shutil
import subprocess
import sys
import psutil
import tempfile

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.qa import disc_overlay, ref_xemu
from port.tools import ptrec_to_fcmr

CONSOLES = dict(xbox="xbox_x86", gamecube="gamecube_ppc", dreamcast="dreamcast_sh4",
                saturn="saturn_sh2", gba="gba_arm7", n64="n64_mips", xbox360="xbox360_ppc")
ERRORS = (psutil.Error, OverflowError, OSError, RuntimeError, ValueError, KeyError, TypeError, ImportError, subprocess.SubprocessError)


def poke(rule):
    if isinstance(rule, dict):
        addr, kind, value = rule["addr"], rule["type"], rule["value"]
        at = int(rule["at_frame"])
    else:
        if "?" in rule or "@" not in rule:
            raise ValueError("xemu requires a timed, unguarded RAM write")
        assignment, at = rule.rsplit("@", 1)
        addr, data = assignment.split("=", 1)
        kind, sep, value = data.partition(":")
        if not sep and data.startswith("0x"):
            kind, value = "u" + str(8 if len(data) <= 4 else 16 if len(data) <= 6 else 32), data
        at = int(at)
    if kind in ("str", "ascii_z"):
        data = value.encode("ascii") + b"\0"
    elif kind == "hex":
        data = bytes.fromhex(value)
    else:
        size = {"u8": 1, "u16": 2, "u32": 4, "be16": 2, "be32": 4}[kind]
        data = int(str(value), 0).to_bytes(size, "big" if kind.startswith("be") else "little")
    return at, (int(str(addr), 16) if isinstance(addr, str) else addr, data)


def xbox_events(rec, writes, start, stop, hz):
    names = {2: "b", 4: "a", 8: "start", 16: "dpad-up", 32: "dpad-down", 64: "dpad-left",
             128: "dpad-right", 512: "y", 1024: "x", 65536: "white", 131072: "black",
             262144: "left-stick", 524288: "right-stick", 1048576: "back"}
    events = []
    if rec:
        for vb, end, (mask, left, right, x, y) in ptrec_to_fcmr.spans(rec, stop):
            if end <= start:
                continue
            pad = {"buttons": [name for bit, name in names.items() if mask & bit],
                   "left-x": x / 128, "left-y": -y / 128, "left-trigger": left / 255, "right-trigger": right / 255}
            events.append((max(0, vb - start) / hz, pad))
    for rule in writes:
        last = None
        if isinstance(rule, str) and "@" in rule and ":" in rule.rsplit("@", 1)[1] and "?" not in rule:
            rule, until = rule.rsplit(":", 1)
            last = min(stop, int(until))
        vb, write = poke(rule)
        last = vb if last is None else last
        if not start <= vb <= last <= stop:
            raise ValueError("RAM write outside xemu replay window")
        events.extend(((n - start) / hz, write) for n in range(vb, last + 1))
    return sorted(events, key=lambda e: e[0])


def flycast(disc, opts, rec, frame, out, native, timeout):
    with tempfile.TemporaryDirectory(dir=out.parent) as folder:
        work = Path(folder)
        cmd = [sys.executable, "-B", str(ROOT / "port/tools/emu_capture.py"), "--disc", str(disc),
               "--out", folder]
        if opts.get("exe"):
            cmd += ["--flycast", opts["exe"]]

        def run(*args):
            subprocess.run([*cmd, *args], check=True, timeout=timeout + 60,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

        replay = opts.get("replay")
        if rec and not replay:
            template = opts.get("template")
            if not template:
                template = work / "boot.fcmr"
                seconds = min(timeout, 15 + frame // 30)
                run("--record", str(template), "--seconds", str(seconds))
            replay = work / "route.fcmr"
            ptrec_to_fcmr.convert(rec, template, replay, first_tick=opts.get("first_tick"), hz=opts.get("hz", 60))
        watch = opts.get("watch")
        target = int(str(opts["value"]), 0) if watch else frame
        keys = ["--watch", hex(watch) if isinstance(watch, int) else str(watch), "--values", str(target)] if watch else ["--frames", str(frame)]
        run(*keys, "--around", "6", "--seconds", str(timeout), *(["--replay", str(replay)] if replay else []))
        if watch:
            return shutil.copyfile(work / f"emu_w{target}.png", out)

        def thumb(path):
            with Image.open(path) as img:
                return np.asarray(img.convert("RGB").resize((80, 60)), dtype=float)
        anchor = thumb(native) if native else None
        candidates = list(work.glob("emu_*.png"))
        if not candidates:
            raise ValueError("Flycast produced no frames")
        best = min(candidates, key=lambda p: (np.abs(thumb(p) - anchor).mean() if native else 0,
                                              abs(int(p.stem[4:]) - frame)))
        print(f"Flycast aligned {frame} to {best.stem}")
        return shutil.copyfile(best, out)


def gpu(console, pack, out, opts, timeout):
    if console == "gamecube_ppc":
        sys.path[:0] = [str(ROOT / "targets/gamecube_ppc/port/tools"), str(ROOT / "port/tools")]
        import gc_dolphin_ref as dolphin
        exe = dolphin.configured_dolphin(ROOT, opts.get("exe"))
        if not exe and not dolphin.find_dolphin()[0]:
            legacy = Path("Integrations/GameCube/SkiesOfArcadia/Legacy/DolphinNoGUI.exe")
            exe = next((p / legacy for p in ROOT.parents if (p / legacy).is_file()), None)
        result = dolphin.dolphin_ref(pack, out.parent / "dolphin", configured=exe, timeout=timeout)
        if result["status"] != "ok":
            raise RuntimeError(result["reason"])
        return shutil.copyfile(result["image"], out)
    from targets.saturn_sh2.tools import sat_gpu_oracle as sat
    result = sat.reference(sat.sat_gpu_pack.read_pack(pack))
    if result["unsupported"]:
        raise ValueError(f"unmodelled Saturn features {result['unsupported']}")
    f = result["frame"]
    Image.fromarray(np.stack([f >> 16, f >> 8, f], axis=-1).astype("uint8")).save(out)
    return out


def n64(meta, rom, rec, frame, out, native, timeout):
    from tools import qa_ares
    from tools.qa import n64_parallel, dual_oracle
    pads = meta.get("pads") or []
    if not pads and rec:
        pads = [f"{a}-{b}:{mask:x}" for a, b, mask in n64_parallel.read_ptrec(rec, frame) if b > a]
    scene = dict(id="ref", pads=pads, ares={"frame": meta.get("ares_frame", frame)})
    _, shots = qa_ares.capture({}, [scene], rom, out.parent / "ares", timeout)
    pngs, _ = n64_parallel.run(rom, frame, out.parent / "parallel", [frame], pads, sound=False, timeout=timeout)
    if native:
        vote = dual_oracle.classify(native, shots["ref"][0], pngs[frame], "visual")
        (out.parent / "dual_oracle.json").write_text(json.dumps(vote, indent=2), encoding="utf-8")
    return shutil.copyfile(shots["ref"][0], out)


class Backends(ExitStack):
    def __init__(self, timeout=240):
        super().__init__()
        self.timeout, self.session, self.key = timeout, None, None
        self.vm = ExitStack()
        self.media = self.enter_context(ExitStack())
        self.overlay = None
        self.rules = []
        self.callback(self.vm.close)

    def xbox_disc(self, iso, vm, swaps, folder):
        """Keep one disposable disc copy. Eject before changing its directory."""
        if (iso, vm) != self.key or not self.session.proc.alive():
            self.vm.close()
            self.media.close()
            self.key, self.overlay, self.rules = None, None, []
            self.session = ref_xemu.XemuSession(iso, vm)
            self.vm.callback(self.session.close)
            self.key = iso, vm
        if self.rules == swaps:
            return
        if self.overlay is None:
            scratch = self.media.enter_context(tempfile.TemporaryDirectory(dir=folder, prefix="xiso-"))
            copy = Path(scratch) / iso.name
            shutil.copyfile(iso, copy)
            self.overlay = copy
            self.plan = {}
        self.session.warmup()
        q = self.session.q
        q.cmd("stop")
        q.cmd("eject", device="ide0-cd1", force=True)
        self.key = None
        with self.overlay.open("r+b") as image:
            disc = disc_overlay.Disc(image)
            disc.apply(self.plan, undo=True)
            self.plan = {}
            self.plan = disc.plan(swaps)
            disc.apply(self.plan)
        q.cmd("blockdev-change-medium", device="ide0-cd1", filename=str(self.overlay), format="raw")
        self.rules, self.key = swaps, (iso, vm)

    def capture(self, checkpoint, out, native=None):
        checkpoint, out = Path(checkpoint).resolve(), Path(out).resolve()
        out.parent.mkdir(parents=True, exist_ok=True)
        m = json.loads(checkpoint.read_text(encoding="utf-8"))
        c = CONSOLES.get(m["console"], m["console"])
        if c not in CONSOLES.values():
            raise ValueError(f"unknown reference console {c}")

        def path(value):
            if not value:
                return None
            p = Path(value)
            if p.parts and p.parts[0] == checkpoint.parent.name:
                return (checkpoint.parent.parent / p).resolve()
            return (checkpoint.parent / p).resolve()

        def options(name):
            cfg = dict(m.get(name) or {})
            for k in ("exe", "replay", "movie", "template", "firmware", "image", "vm", "iso"):
                if cfg.get(k):
                    cfg[k] = path(cfg[k])
            return cfg

        pack = path(m.get("gpupack_dir") or "gpupack")
        if c == "gamecube_ppc" or (c == "saturn_sh2" and not m.get("mednafen")):
            if (pack / "manifest.json").is_file():
                saved = json.loads((pack / "manifest.json").read_text(encoding="utf-8")).get("frame")
                if saved and m.get("capture_frame") and int(saved) != int(m["capture_frame"]):
                    raise ValueError(f"GPU pack is from frame {saved}, expected {m['capture_frame']}")
            return gpu(c, pack, out, options("dolphin"), self.timeout)
        frame = int(m.get("capture_frame", 0))
        force = m.get("forcing", {})
        swaps, writes = force.get("vfs_swaps", []), force.get("ram_writes", [])
        rec = path(m.get("ptrec_file", "session.ptrec"))
        if rec and not rec.exists() and "ptrec_file" not in m:
            rec = None
        source = path(m.get("source") or m.get("rom") or m.get("disc"))
        if "session.ptrec" in m.get("missing", []) and c in ("dreamcast_sh4", "gba_arm7"):
            raise ValueError("no session recording for retail input replay")
        if c == "xbox_x86":
            x = options("xemu")
            iso, vm = x.get("iso", source), x.get("vm") or out.parent / "xemu-vm"
            snap = x.get("snapshot")
            start = int(x.get("start_frame", frame if snap else 0))
            hz = float(x.get("hz", 60))
            if not iso or not 0 <= start <= frame or not math.isfinite(hz) or hz <= 0 or (not snap and not rec):
                raise ValueError("xemu requires a retail ISO and a snapshot or recorded boot route")
            if (frame - start) / hz > self.timeout or frame - start > 1_000_000:
                raise TimeoutError("xemu route exceeds the capture timeout")
            events = xbox_events(rec if frame > start else None, writes, start, frame, hz)
            if (swaps or writes) and frame == start:
                raise ValueError("level forcing needs replay from before the level loads")
            self.xbox_disc(iso, vm, swaps, out.parent)
            return self.session.shot(snap, out, events, (frame - start) / hz)
        if writes:
            raise ValueError(f"{c} requires a GPU pack or a matched retail route for RAM forcing")
        if frame < 1:
            raise ValueError("missing positive capture_frame")
        if c == "xbox360_ppc":
            opts = options("xenia")
            source = opts.pop("image", source)
        if not source:
            raise ValueError("missing retail source")
        with disc_overlay.overlay(source, swaps, out.parent) as disc:
            if c == "dreamcast_sh4":
                cfg = options("flycast")
                anchor = next((a for a in m.get("sync_anchors", []) if "addr" in a and "expected" in a), None)
                if anchor and "watch" not in cfg:
                    cfg.update(watch=anchor["addr"], value=anchor["expected"])
                return flycast(disc, cfg, rec, frame, out, native, self.timeout)
            if c == "saturn_sh2":
                from tools.qa import ref_mednafen
                return ref_mednafen.capture(disc, frame=frame, out=out, timeout=self.timeout, **options("mednafen"))
            if c == "gba_arm7":
                from targets.gba_arm7.port.tools import gba_mgba_oracle as gba
                steps = gba.ptrec_steps(rec, frame) if rec else [f"run:{frame}"]
                return gba.capture_frame(disc, steps, out, self.timeout)
            if c == "n64_mips":
                return n64(m, disc, rec, frame, out, native, self.timeout)
            from tools.qa import ref_xenia
            return ref_xenia.capture(disc, frame, out, input_script=m.get("input_script", ""),
                                     ptrec=rec, timeout=self.timeout, **opts)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--checkpoint", required=True)
    ap.add_argument("--out", required=True, help="reference PNG")
    ap.add_argument("--native", help="native PNG for alignment and N64 voting")
    args = ap.parse_args()
    try:
        with Backends() as drivers:
            print(drivers.capture(args.checkpoint, args.out, args.native))
    except ERRORS as exc:
        ap.error(str(exc))
