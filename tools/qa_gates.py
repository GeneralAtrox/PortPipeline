"""QA gate decisions from raw captures, process samples and peer logs.

Nearest existing: port/tools/motion_check.py - supplies the pixel noise model
but does not test A/B/A reversals or the other four gates.
"""
import re
import numpy as np

from port.tools import audio_oracle, motion_check
from tools import qa_baselines


def verdict(metrics, issues=(), missing=()):
    return dict(status="FAIL" if issues else "PARTIAL" if missing else "PASS",
                metrics=metrics, issues=list(issues), missing=list(missing))


def audio(r, ref):
    x = audio_oracle.load(r.out/"capture"/r.audio)
    metrics = {}
    issues, missing = [], []
    if "audio" in ref:
        y = audio_oracle.load(ref["audio"])
        metrics.update(audio_oracle.ambience(x, y))
        delta = metrics["rms_dbfs_cand"] - metrics["rms_dbfs_ref"]
        metrics["rms_delta_db"] = delta
        if abs(len(x)-len(y)) > 1200:
            issues.append("different capture durations")
        if abs(delta) > 2.5:
            issues.append("RMS delta > 2.5 dB")
        if abs(metrics["mid_high_tilt_db"]) > 2.5:
            issues.append("mid/high tilt > 2.5 dB")
        if metrics["unmatched_silence_gaps"]:
            issues.append("unmatched silence >= 10 ms")
    else:
        metrics = audio_oracle.levels(x)
        metrics["rms_dbfs_cand"] = metrics.pop("rms_dbfs")
        missing.append("no reference audio for balance or dropout comparison")
    if metrics["ceiling_hit_pct"] > .50:
        issues.append("ceiling hits > 0.50%")
    if metrics["soft_knee_pct"] > r.scene.get("soft_knee_limit_pct", 5):
        issues.append("soft knee above limit")
    return verdict(metrics, issues, missing)


def stems(r):
    # Stems are disabled by --addons off. Compare against a separate enabled
    # control, and only exercise buses known to be audible in this scene.
    buses = r.scene.get("stems", [])
    if not buses:
        return verdict({}, missing=["no audible stems specified"])
    r.run("control", stem="control")
    control = audio_oracle.load(r.out/"control"/r.audio)
    metrics, issues = {}, []
    for bus in buses:
        r.run(bus, stem=bus)
        muted = audio_oracle.load(r.out/bus/r.audio)
        if muted.shape != control.shape:
            issues.append(f"{bus} duration changed")
            continue
        diff = np.sqrt(np.mean((control-muted)**2, dtype="d"))
        metrics[bus+"_removed_rms"] = float(diff)
        if diff <= 1 or not np.any(muted):
            issues.append(f"{bus} mute ineffective or muted whole mix")
    return verdict(metrics, issues)


def frames(r, name):
    paths = {int(p.stem[6:]): p for p in (r.out/name/"shots").glob("frame_*.png")
             if p.stem[6:].isdigit()}
    want = range(r.first, r.first+12)
    if not all(i in paths for i in want):
        raise ValueError(f"need frames {want.start} through {want.stop-1}, got {sorted(paths)}")
    return [paths[i] for i in want]


def parity(r, ref):
    if r.console == "n64":
        from tools import qa_ares
        return verdict(*qa_ares.parity(r.scene, ref, frames(r, "capture")[r.frame-r.first]))
    if "image" not in ref:
        return verdict({}, missing=["no reference image"])
    delta = qa_baselines.compare(frames(r, "capture")[r.frame-r.first], ref["image"])
    return verdict(dict(changed_pct=delta, source=ref["source"]),
                   ["reference mismatch"] if delta > r.scene.get("image_limit_pct", .5) else [])


def wings(r):
    if not r.scene.get("world"):
        return dict(status="N/A", missing=["2D or non-gameplay scene"])
    r.run("wide", wide=True)
    path = frames(r, "wide")[r.frame-r.first]
    image = motion_check.load(path)
    h, w = image.shape[:2]
    width = (w - h*4//3)//2
    if width <= 0 or min(abs(w/h-ratio) for ratio in (16/9, 16/10)) > .01:
        raise ValueError(f"expected a wide render, got {w}x{h}")
    wings = [float(100*np.mean(wing.max(axis=2) > 8))
             for wing in (image[:, :width], image[:, -width:])]
    metrics = dict(wing_nonblack_pct=min(wings), sides_pct=wings)
    issues = ["4:3 scissor or empty wing"] if min(wings) < 5 else []
    if r.scene.get("wide_seam"):
        from port.tools import gfx_oracle
        seam = gfx_oracle.check_widescreen_seam(path)
        metrics["wide_seam"] = dict(verdict=seam["verdict"], failed=seam.get("failed", []))
        if seam["verdict"] != "PASS":
            issues.append("wide seam: " + ", ".join(seam.get("failed", [])))
    return verdict(metrics, issues)


def flicker(r):
    a, b, worst = None, None, 0.
    for path in frames(r, "capture"):
        c = motion_check.load(path)
        if a is not None:
            changed = motion_check.differs
            reversal = changed(a, b) & changed(b, c) & ~changed(a, c)
            worst = max(worst, float(np.mean(reversal)*100))
        a, b = b, c
    return verdict(dict(flicker_aba_pct=worst), ["A/B/A > 0.50%"] if worst > .5 else [])


def purity(log):
    masks = re.findall(r"addons: (?:active|mask) ([0-9a-fA-F]+)", log)
    hooks = re.findall(r"guest hooks (\d+)", log)
    metrics = {}
    if masks:
        metrics["mask"] = max(int(m, 16) for m in masks)
    if hooks:
        metrics["guest_hooks"] = max(map(int, hooks))
    return verdict(metrics, ["add-ons active when off"] if any(metrics.values()) else [],
                   [] if hooks else ["no guest-hook count"])


def perf(log, scene):
    metrics, issues, missing = {}, [], []
    summary = re.search(r"make_ms [\d.]+/([\d.]+)/([\d.]+)", log)
    if summary:
        p99, worst = map(float, summary.groups())
        metrics.update(make_ms_p99=p99, worst_ms=worst)
        if p99 > 16.67:
            issues.append("make_ms p99 > 16.67 ms")
        if worst > scene.get("stall_ms", 50):
            issues.append("worst frame over stall limit")
    else:
        missing.append("no make_ms summary")
    counts = re.findall(r"\b(?:interpreter_)?fallback=(\d+)|(\d+) instructions interpreted", log)
    if counts:
        metrics["interpreter_fallback"] = max(int(a or b) for a, b in counts)
        if metrics["interpreter_fallback"]:
            issues.append("interpreter fallback")
    else:
        missing.append("no interpreter counter")
    return verdict(metrics, issues, missing)


def lockstep(r, perturb=False):
    if not r.game.get("net") or "replay" in r.scene or "state" in r.scene:
        return verdict({}, missing=["no scripted peer hash transport for this scene"])
    if perturb and not r.boundary:
        return verdict({}, missing=["build lacks DP_BOUNDARY_PERTURB hook"])
    exits, (host, guest) = r.peers(perturb)
    if r.console == "dreamcast":
        # Preserve the first mismatch even if a later resync succeeds or
        # the peers terminate before producing a final hash.
        trace = []
        for log in (host, guest):
            ticks = {}
            for tick, value in re.findall(r"dc net: tick (\d+) hash ([0-9a-f]+)", log):
                ticks.setdefault(int(tick), value)
            trace.append(ticks)
        for tick in sorted(trace[0].keys() & trace[1].keys()):
            if trace[0][tick] != trace[1][tick]:
                return verdict(dict(first_mismatch=tick, hashes=[t[tick] for t in trace],
                                    exit_codes=exits, clock_perturbed="QA boundary: clock" in guest),
                               ["guest state diverged"])
    if any(code != 0 for code in exits):
        return verdict(dict(exit_codes=exits), ["peer exited early, see peer logs"])
    hashes, issues = [], []
    resyncs = desyncs = 0
    for seat, log in enumerate((host, guest)):
        desyncs += len(re.findall(r"\bdesync\b|hash mismatch", log, re.I))
        resyncs += len(re.findall(r"netplay: resync tick", log))
        if r.console == "xbox":
            expected = "1280x720 MSAA 2x" if seat else "2560x1600 MSAA 1x"
            if "internal " + expected not in log:
                issues.append(f"peer {seat} did not render at {expected}")
            match = re.search(rf"online: seat={seat} ticks={r.frame} hash=([0-9a-f]+) "
                              r"checks=(\d+) resyncs=(\d+) jitter=\d+ barrier=1", log)
            if not match or int(match[2]) == 0:
                raise ValueError(f"missing final confirmed Xbox barrier for seat {seat}")
            resyncs += int(match[3])
            hashes.append(match[1])
        else:
            resyncs += max(map(int, re.findall(r"resyncs (\d+)", log)), default=0)
            checks = dict(re.findall(r"dc net: tick (\d+) hash ([0-9a-f]+)", log))
            if str(r.frame) not in checks or not re.search(r"tick \d+ peers \d+ mask 3 ", log):
                raise ValueError(f"missing paired final state for seat {seat}")
            hashes.append(checks[str(r.frame)])
    if perturb and ("QA boundary: clock" not in guest or "QA boundary: clock" in host):
        issues.append("boundary not exercised on guest alone")
    if desyncs or resyncs or hashes[0] != hashes[1] or not int(hashes[0], 16):
        issues.append("guest state diverged")
    return verdict(dict(final_hashes=hashes, desyncs=desyncs, resyncs=resyncs), issues)


def resources(samples, limits):
    issues = []
    if len(samples) < 3:
        raise ValueError("need three or more loads")
    growth = {}
    for key, limit in limits.items():
        if not any(key in s for s in samples) and key in ("live_objects", "vram_bytes"):
            continue
        values = [s[key] for s in samples]
        growth[key] = values[-1]-values[0]
        if growth[key] > limit and all(a <= b for a, b in zip(values, values[1:])):
            issues.append(f"monotonic {key} growth > {limit}")
    return verdict(dict(samples=samples, growth=growth), issues)


def cycles(r, first):
    limits = dict(rss=32*1024**2, handles=4, temp_files=0, live_objects=2, vram_bytes=16*1024**2)
    limits.update(r.scene.get("leak_limits", {}))
    scripted = "replay" not in r.scene and "state" not in r.scene
    if r.console == "dreamcast" and scripted:
        # Dreamcast states can restart the executable to replay from boot.
        # Verify every restore using the kit's RAM/SH-4/AICA/VRAM check.
        r.run("seed", seed=True)
        samples = []
        for i in range(3):
            name = f"restore{i+1}"
            samples.append(r.run(name, restore=True))
            if "the machine is the state's" not in r.log(name):
                raise ValueError(f"{name} could not verify state")
        result = resources(samples, limits)
        result["metrics"]["mode"] = "verified boot state restores, process peaks"
        return result
    if r.reload and scripted:
        samples = r.run("reload", reload=True)
        result = resources(samples, limits)
        result["metrics"]["mode"] = "in-process state loads"
        return result
    samples = [first]
    for i in (2, 3):
        sample = r.run(f"reload{i}")
        frames(r, f"reload{i}")
        samples.append(sample)
    result = resources(samples, limits)
    result["metrics"]["mode"] = "cold scene loads, process peaks"
    return result


def evaluate(r, ref):
    first = r.run("capture")
    log = r.log("capture")
    gates = {}
    checks = {"1": lambda: audio(r, ref), "1 stems": lambda: stems(r),
              "2A": lambda: parity(r, ref), "2B": lambda: wings(r),
              "2C": lambda: flicker(r), "2D": lambda: purity(log),
              "3": lambda: perf(log, r.scene), "4": lambda: lockstep(r),
              "5A": lambda: cycles(r, first), "5B": lambda: lockstep(r, True)}
    for name, check in checks.items():
        try:
            gates[name] = check()
        except Exception as exc:
            gates[name] = verdict({}, [f"{type(exc).__name__} {exc}"])
    return gates
