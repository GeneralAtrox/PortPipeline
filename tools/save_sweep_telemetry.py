"""Run and classify isolated headless save replays.

Nearest existing: tools/run_timing.py - extracts timing from one run without save or proof gates.
"""
import csv
import json
import math
import os
import re
import struct
import subprocess
import time
import zlib

from bounded import kill_tree
from save_sweep_png import decode, describe, resample

FLOAT = r"[\d.]+"
STOP = re.compile(r"^STOP (\S+)(?: ([0-9a-f]{8}) (.*)| - (.*))?$", re.I | re.M)
EXIT = re.compile(r"^EXIT: (.+) after (\d+) (?:vertical blanks|frames).*? \(code (-?\d+)\)", re.M)
AI = re.compile(r"^ai: .*? (\d+) frames played .*?, (\d+) not silent \(([\d.]+)%, from game frame (\d+)\), peak (\d+), rms ([\d.]+)", re.M)
ASAN = re.compile(r"ERROR: AddressSanitizer: ([^\r\n]+)")
XBOX_AUDIO = re.compile(rf"^dsound mix: .*? ({FLOAT}) s mixed, ({FLOAT}) s with sound \(peak (\d+)\)", re.M)
X360_AUDIO = re.compile(rf"^sound: stereo downmix peak ({FLOAT})", re.M)
STORAGE = {
    "exi_dma_bytes": r"^exi: .*? (\d+) bytes by DMA",
    "hdd_opens": r"^hard disk \(.*?\): (\d+) opens",
    "content_opens": r'^content "[^"\r\n]*" as \S+, flags [0-9a-f]+: error 0, disposition 1\b',
}
DONOR_OPTIONS = ("allow_donor_identical_final", "expect_new_scene")
NEAR_RGB_L1 = 4.0


def execute(cmd, run_dir, timeout, asan, perf_mode):
    env = os.environ.copy()
    # A parent process may point at an installed profile. Keep each run isolated.
    if "--save-dir" in cmd:
        for name in ("XB_SAVE_DIR", "GENESIS_SAVE_DIR"):
            env.pop(name, None)
    if asan:
        env["ASAN_OPTIONS"] = "continue_on_error=1:halt_on_error=0"
    claimed = time.monotonic()
    with (run_dir / "process.log").open("wb") as output:
        flags = 0
        if os.name == "nt":
            priority = (subprocess.BELOW_NORMAL_PRIORITY_CLASS if perf_mode == "parallel_contended"
                        else subprocess.NORMAL_PRIORITY_CLASS)
            flags = subprocess.CREATE_NO_WINDOW | priority
        proc = subprocess.Popen(cmd, cwd=run_dir, stdout=output, stderr=subprocess.STDOUT, env=env,
                                creationflags=flags, start_new_session=os.name != "nt")
        try:
            proc.wait(timeout=timeout + 30)
        except subprocess.TimeoutExpired:
            # An overloaded host can time out during tree termination too. Keep
            # the timeout verdict and let the rest of the batch publish its proof.
            try:
                kill_tree(proc.pid)
                proc.wait(timeout=15)
            except (OSError, subprocess.TimeoutExpired):
                if proc.poll() is None:
                    proc.kill()
                    try:
                        proc.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        return -1, True, time.monotonic() - claimed
            return proc.returncode, True, time.monotonic() - claimed
    return proc.returncode, False, time.monotonic() - claimed


def read(path):
    return path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""


def shot_at(run_dir, number):
    path = run_dir / "shots" / f"frame_{number:04d}.png"
    if path.is_file():
        return path
    other = run_dir / "shots" / f"frame_{number:06d}.png"
    return other if other.is_file() else None


def proof(path, out):
    if path is None:
        return {}
    result = {"path": path.relative_to(out).as_posix()}
    try:
        result.update(describe(path))
    except (OSError, ValueError, TypeError, struct.error, zlib.error) as exc:
        result["error"] = str(exc)
    return result


def captures(log, run_dir, out, final, menu):
    frames = {}
    for match in re.finditer(r"^shot frame (\d+): .* written, (\d+)x(\d+), ([\d.]+)% not black, mean colour (\d+),(\d+),(\d+)", log, re.M):
        number, w, h, lit, r, g, b = match.groups()
        path = shot_at(run_dir, int(number))
        frames[number] = {"path": path.relative_to(out).as_posix() if path else None,
                          "width": int(w), "height": int(h), "not_black_pct": float(lit),
                          "mean_rgb": list(map(int, (r, g, b)))}
    final_frame = proof(shot_at(run_dir, final), out)
    menu_frame = proof(shot_at(run_dir, menu), out)
    for number, entry in [(final, final_frame), (menu, menu_frame)]:
        if entry:
            frames.setdefault(str(number), {}).update(entry)
    fallback = sorted((run_dir / "shots").glob("frame_*.png"), key=lambda p: int(p.stem.split("_")[-1]))
    return frames, final_frame, menu_frame, final_frame.get("path") or (
        fallback[-1].relative_to(out).as_posix() if fallback else None)


def audio_signals(log):
    if audio := AI.search(log):
        played, active, pct, start, peak, rms = audio.groups()
        return {"audio_frames": int(played), "audio_not_silent_frames": int(active),
                "audio_not_silent_pct": float(pct), "audio_from_frame": int(start),
                "audio_peak": int(peak), "audio_rms": float(rms)}
    if audio := XBOX_AUDIO.search(log):
        mixed, active = map(float, audio.groups()[:2])
        return {"audio_mixed_seconds": mixed, "audio_not_silent_seconds": active,
                "audio_not_silent_pct": 100 * active / mixed if mixed else 0, "audio_peak": int(audio[3])}
    if audio := X360_AUDIO.search(log):
        return {"audio_peak": float(audio[1])}
    if audio := re.search(rf"^(?:sound|dsound): .*?peak ({FLOAT}).*?rms ({FLOAT})", log, re.M | re.I):
        return {"audio_peak": float(audio[1]), "audio_rms": float(audio[2])}
    return {}


def log_signals(log):
    end = EXIT.search(log)
    stack = re.search(r"^call stack \(\d+ deep.*?\): (.*)", log, re.M)
    storage = {}
    for kind, pattern in STORAGE.items():
        matches = re.findall(pattern, log, re.M)
        if matches:
            storage[kind] = len(matches) if kind == "content_opens" else int(matches[-1])
    make = re.search(rf"^play summary: .* make_ms ({FLOAT})/({FLOAT})/({FLOAT})", log, re.M)
    skipped = [int(x) for x in re.findall(r"(?: (\d+) draws not drawn;)", log) if x]
    skipped += [int(x) for x in re.findall(r"not drawn: (\d+) under a vertex shader program", log)]
    skipped += [int(x) for x in re.findall(r"d3d draw skipped \((\d+) so far\):[^\n]*no converted copy", log)]
    shaders = sorted(set(re.findall(r"container ([0-9a-f]{8}) has no converted copy", log, re.I)))
    return {"exit_reason": end[1] if end else None, "exit_frame": int(end[2]) if end else None,
            "logged_exit_code": int(end[3]) if end else None, "call_stack": stack[1].split() if stack else [],
            "exi_dma_bytes": storage.get("exi_dma_bytes"), "storage_io": storage,
            "skipped_draws": max(skipped, default=0),
            "unconverted_shaders": shaders, "unconverted_shader_count": len(shaders),
            "tev_compile_errors": len(re.findall(r"gx: the TEV shader's [^\n]*does not compile", log)),
            "make_ms_p50": float(make[1]) if make else None, "make_ms_p99": float(make[2]) if make else None,
            "make_ms_worst": float(make[3]) if make else None, "make_ms_source": "play_summary" if make else None,
            "headless_confirmed": "(headless)" in log,
            "no_live_audio_confirmed": "headless: no sound device" in log, **audio_signals(log)}


def case_criteria(schema, case):
    criteria = dict(schema.get("pass_criteria", {}))
    baseline_overrides = criteria.pop("baseline_overrides", {})
    overrides = baseline_overrides if case.get("baseline") else case.get("pass_criteria", {})
    required = set(criteria.get("touched_required", []))
    required.update(criteria.get("extra_touched_required", []))
    criteria.update(overrides)
    required.update(criteria.get("touched_required", []))
    required.update(criteria.get("extra_touched_required", []))
    required.update(case.get("extra_touched_required", []))
    criteria["touched_required"] = sorted(required)
    return criteria


def classify(r, criteria, frames, console="gamecube"):
    if r["timed_out"] or r["stop_kind"] == "timeout" or (r["exit_code"] in (2, 4) and r["exit_reason"] == "watchdog"):
        return "HANG", ["watchdog or wall timeout"]
    if r["asan_errors"] or r["exit_code"] in (1, -1) or abs(r["exit_code"]) >= 128:
        return "CRASH", [r["asan_first_error"] or r["stop_detail"] or "process fault"]
    if r["stop_kind"] or r["has_stop_sidecar"] or r["exit_code"] == 3:
        return "STOP", [r["stop_detail"] or r["stop_kind"] or "STOP sidecar"]
    if r["exit_code"] or r["logged_exit_code"] != 0 or r["exit_frame"] != frames or r["exit_reason"] != "--stop-at reached":
        return "FAIL", ["did not finish at the requested frame"]
    headless = r["headless_confirmed"] and (console != "gamecube" or r["no_live_audio_confirmed"])
    if criteria.get("require_headless_evidence") and not headless:
        return "FAIL", ["headless or no-live-audio proof missing"]
    missing = set(criteria.get("touched_required", [])) - set(r["touched"])
    if missing:
        return "FAIL", ["missing load-path trace: " + ", ".join(sorted(missing))]
    storage = r.get("storage_io", {})
    for kind in STORAGE:
        if (storage.get(kind, r.get(kind)) or 0) < criteria.get("min_" + kind, 0):
            return "FAIL", [f"insufficient storage I/O ({kind})"]
    visual = []
    if not r["final_frame"].get("pixel_sha256"):
        visual.append("missing or unreadable final PNG")
    if (r["not_black_pct"] or 0) < criteria.get("min_not_black_pct", 5.0) or r["varying_channels"] < 2:
        visual.append("black or nearly uniform final frame")
    if criteria.get("require_frame_change_from_menu"):
        before, after = (r[k].get("pixel_sha256") for k in ("menu_frame", "final_frame"))
        if not before or before == after:
            visual.append("no verified menu-to-scene pixel change")
    if (r["unconverted_shader_count"] > criteria.get("max_unconverted_shaders", 0) or r["tev_compile_errors"] or
            r["skipped_draws"] > criteria.get("max_skipped_draws", 0)):
        visual.append("shader compilation failure or skipped draws")
    if visual:
        return "VISUAL_BUG", visual
    if criteria.get("require_audio_not_silent"):
        signals = ("audio_not_silent_pct", "audio_peak", "audio_rms")
        if not r.get("audio_peak") or any(
                r.get(key, 0) <= criteria.get("min_" + key, 0)
                for key in signals if key in r or "min_" + key in criteria):
            return "FAIL", ["insufficient non-silent audio"]
    return "PASS", []


def compare_donor(row, donor):
    if donor is None:
        return
    options = row.get("donor_options", {})
    pixel = row["final_frame"].get("pixel_sha256")
    row["donor_identical_final"] = bool(pixel and pixel == donor["final_frame"].get("pixel_sha256"))
    row["new_touched_vs_base"] = sorted(set(row["touched"]) - set(donor["touched"]))
    row["new_touched_count"] = len(row["new_touched_vs_base"])
    if row["verdict"] != "PASS":
        return
    reasons = []
    if row["donor_identical_final"] and options.get("allow_donor_identical_final") is not True:
        reasons.append("final frame is pixel-identical to donor baseline (silent no-op or fallback)")
    if (options.get("expect_new_scene") is not False and row.get("field") != donor.get("field")
            and row["new_touched_count"] == 0):
        reasons.append("scene mutation executed 0 new translated functions vs donor")
    if reasons:
        row["verdict"], row["reasons"] = "FAIL", reasons


def screen_sample(out, frame):
    if not frame.get("path") or not frame.get("pixel_sha256"):
        return None
    try:
        return b"".join(resample(decode(out / frame["path"]), 16, 12))
    except (OSError, ValueError, TypeError, struct.error, zlib.error):
        return None


def novelty(out, cases):
    """Compare mutations in plan order. Donors and serial timing reruns are excluded."""
    touched, first, samples = set(), {}, {}
    curve = []
    for index, row in enumerate(cases, 1):
        before = len(touched)
        touched.update(row["touched"])
        delta = len(touched) - before
        frame = row["final_frame"]
        pixel = frame.get("pixel_sha256")
        duplicate = first.get(pixel)
        nearest, distance = duplicate, 0.0 if duplicate else None
        if pixel and not duplicate:
            first[pixel] = row["id"]
            sample = screen_sample(out, frame)
            if sample:
                for previous, other in samples.items():
                    diff = sum(abs(a - b) for a, b in zip(sample, other)) / len(sample)
                    if distance is None or diff < distance:
                        nearest, distance = previous, diff
                samples[row["id"]] = sample
        near = not duplicate and distance is not None and distance <= NEAR_RGB_L1
        point = {"index": index, "id": row["id"], "marginal_functions": delta,
                 "cumulative_functions": len(touched), "zero_new_functions": delta == 0,
                 "cumulative_visual_states": len(first), "duplicate_screen": bool(duplicate),
                 "near_duplicate_screen": near, "nearest_screen": nearest,
                 "rgb_l1": round(distance, 4) if distance is not None else None,
                 "zero_novelty": delta == 0 and (bool(duplicate) or near)}
        row["novelty"] = point
        curve.append(point)
    return {"unique_visual_states": len(first), "near_rgb_l1_threshold": NEAR_RGB_L1,
            "duplicate_screens": sum(p["duplicate_screen"] for p in curve),
            "near_duplicate_screens": sum(p["near_duplicate_screen"] for p in curve),
            "zero_novelty_cases": sum(p["zero_novelty"] for p in curve), "coverage_curve": curve}


def performance(run_dir, out):
    trace = run_dir / "play.frames.csv"
    if not trace.is_file():
        return {}
    with trace.open(encoding="utf-8", newline="") as fh:
        rows = list(csv.DictReader(fh))
    samples = sorted(int(row["make_us"]) / 1000 for row in rows if int(row["make_us"]) > 0)
    if not samples:
        return {}
    return {"make_ms_p50": samples[math.ceil(len(samples) * 0.50) - 1],
            "make_ms_p99": samples[math.ceil(len(samples) * 0.99) - 1],
            "make_ms_worst": samples[-1], "make_ms_source": "post_load_frame_trace",
            "make_ms_frame_count": len(samples), "perf_trace": trace.relative_to(out).as_posix()}


def gather(run_dir, out, case, process, schema, asan=False, *, donor=None, perf_mode="serial"):
    log_file = run_dir / "run.log"
    console_log, process_log = read(log_file), read(run_dir / "process.log")
    # The process log also contains stderr from native and ASan crashes.
    log = console_log or process_log
    stop_file = run_dir / "run.log.stop"
    stops = list(STOP.finditer(log + "\n" + read(stop_file)))
    stop = stops[0] if stops else None
    kind, addr, detail = (stop[1].lower(), stop[2], stop[3] or stop[4]) if stop else (None, None, None)
    touched = sorted(set(re.findall(r"(?m)^([0-9a-f]{8})(?:\s|$)", read(run_dir / "run.log.touched"))))
    asan_hits = ASAN.findall(process_log)
    if asan and not asan_hits:
        asan_hits = ASAN.findall(console_log)
    frames = case.get("frames", schema["frames"])
    criteria = case_criteria(schema, case)
    baseline = case.get("baseline", False)
    shots, final, menu, evidence = captures(log, run_dir, out, frames, criteria.get("menu_frame", 2500))
    exit_code, timed_out, wall_seconds = process
    r = {"id": case["id"], "base": case["base"], "baseline": baseline, "requested_frames": frames,
         "field": case.get("field"), "category": case.get("category"), "mutation": case.get("set", {}),
         "append_input": case.get("append_input", ""), "goal": case.get("goal"),
         "donor_options": {k: case[k] for k in DONOR_OPTIONS if k in case},
         "pass_criteria": criteria, "perf_mode": perf_mode,
         "exit_code": exit_code, "timed_out": timed_out, "wall_seconds": round(wall_seconds, 3),
         "run_log": log_file.relative_to(out).as_posix() if console_log else None,
         "stop_kind": kind, "stop_addr": addr, "stop_detail": detail, "has_stop_sidecar": stop_file.exists(),
         "missing_functions": [addr] if addr and kind == "missing_function" else [],
         "missing_rels": [addr] if addr and kind == "rel_section" else [],
         "shots": shots, "final_frame": final, "menu_frame": menu, "proof_png": evidence,
         "not_black_pct": final.get("not_black_pct"), "varying_channels": final.get("varying_channels", 0),
         "touched": touched, "touched_count": len(touched),
         "asan_errors": len(asan_hits), "asan_first_error": asan_hits[0] if asan_hits else None, **log_signals(log)}
    r.update(performance(run_dir, out))
    if "dimensions" in case:
        r["dimensions"] = case["dimensions"]
    r["verdict"], r["reasons"] = classify(r, criteria, frames, schema.get("console"))
    compare_donor(r, donor)
    r["perf_warning"] = (perf_mode == "serial" and r["make_ms_p99"] is not None
                         and r["make_ms_p99"] > criteria.get("max_make_ms_p99", 16.67))
    return r


def write_json(path, data):
    temp = path.with_name(path.name + ".tmp")
    # Keep long address lists inline, with one record per line for batch results.
    def encode(value):
        return json.dumps(value, sort_keys=True, separators=(",", ":"))

    entries = []
    for key, value in sorted(data.items()):
        if key in {"cases", "baselines", "serial_timings"} and value:
            body = "[\n    " + ",\n    ".join(map(encode, value)) + "\n  ]"
        else:
            body = encode(value)
        entries.append(f"  {encode(key)}: {body}")
    temp.write_text("{\n" + ",\n".join(entries) + "\n}\n", encoding="utf-8")
    temp.replace(path)
