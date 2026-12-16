"""Prove online rollback play matches offline play on one recording: every frame's hash, the sound and make_ms.

Nearest existing: port/tools/replay_compare.py - proves two builds or switch sets alike over many recordings, all offline; it
has no online side, no make_ms or audio-gap bound and no report the rig gate reads. Its hash reader and tree kill are used.

usage (one of):
  py -3.12 tools/qa/parity_rollback_gate.py --exe port.exe --disc game.gdi --replay rec.ptrec --out DIR [--no-capture]
  py -3.12 tools/qa/parity_rollback_gate.py --offline RUN_DIR --online RUN_DIR
  py -3.12 tools/qa/parity_rollback_gate.py --offline-json scene.json --online-json scene.json
  [--report parity.json]

A RUN_DIR holds frames.txt (--dump-hashes), port.log and a.wav. Scene dumps carry only make_ms and sound gaps, so that mode
can fail a pair but never pass it. Both sides run headless on the fixed clock. Run mode needs an exe with --net-replay and
--net-force-rollback; one without them is refused, because its online side would read live input and prove nothing.
Exit 0 PASS or WARN, 1 FAIL, 2 input error or UNPROVEN (something needed for a pass was not measured).
"""
import argparse
import json
import os
import re
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "port" / "tools"))
import replay_compare  # noqa: E402
sys.path.insert(0, str(HERE.parents[1]))
from tools.qa import rig_sanity_gate  # noqa: E402

FAIL_RATIO, WARN_RATIO = 2.5, 1.75
FORCE_FRAMES = 4
NET_SWITCHES = ("--net-replay", "--net-force-rollback")
MAKE = re.compile(r"play summary: .*\bmake_ms ([\d.]+)/")
GAPS = re.compile(r"audio(?:_frame)? verdict: .*?\bgaps=(\d+)")
ROLLBACKS = re.compile(r"dc net: seat .*\brollbacks (\d+)")
DUMPED = re.compile(r"gfx: frame (\d+) dumped \(vblank (\d+)\)")


def read_run(folder):
    """What one side's run folder says: frame hashes, the blank each frame was dumped at, cost and sound."""
    folder = Path(folder)
    log_path = folder / "port.log"
    if not log_path.is_file():
        raise ValueError(f"{folder}: no port.log")
    log = log_path.read_text(errors="replace")
    frames = replay_compare.hash_frames(folder / "frames.txt")
    if not frames:
        raise ValueError(f"{folder}: no frame hashes in frames.txt")
    make, gaps, rolls = MAKE.findall(log), GAPS.findall(log), ROLLBACKS.findall(log)
    wav = folder / "a.wav"
    return {"frames": frames, "vblank": {int(n): int(v) for n, v in DUMPED.findall(log)},
            "make": float(make[-1]) if make else None, "gaps": max(map(int, gaps)) if gaps else None,
            "rollbacks": int(rolls[-1]) if rolls else 0, "wav": wav if wav.is_file() else None}


def read_scene(path):
    telemetry = json.loads(Path(path).read_text(encoding="utf-8", errors="replace")).get("telemetry", {})
    return {"make": telemetry.get("make_ms", {}).get("p50"), "gaps": telemetry.get("sound", {}).get("gaps")}


def audio_difference(first, second):
    """None when two 16-bit WAVs agree to 1 LSB, else where they stop agreeing."""
    with wave.open(str(first)) as a, wave.open(str(second)) as b:
        channels, width, rate = a.getparams()[:3]
        if (channels, width, rate) != tuple(b.getparams()[:3]) or width != 2:
            return "the WAV formats differ"
        at = 0
        while True:
            x, y = (np.frombuffer(side.readframes(65536), "<i2") for side in (a, b))
            shared = min(len(x), len(y))
            bad = np.flatnonzero(np.abs(x[:shared].astype(int) - y[:shared]) > 1)
            if bad.size:
                return f"samples differ from {(at + int(bad[0]) // channels) / rate:.3f} s"
            if len(x) != len(y):
                return f"one side's sound stops at {(at + shared // channels) / rate:.3f} s"
            if not shared:
                return None
            at += shared // channels


def judge_cost(report, offline, online, missing):
    """make_ms and audio gaps: all that scene dumps can show."""
    report.update(offline_make_ms_p50=offline["make"], online_make_ms_p50=online["make"], make_ms_ratio=None,
                  offline_audio_gaps=offline["gaps"], online_audio_gaps=online["gaps"])
    if offline["make"] and online["make"] is not None:
        ratio = online["make"] / offline["make"]
        report["make_ms_ratio"] = round(ratio, 2)
        if ratio > WARN_RATIO:
            report["anomalies" if ratio > FAIL_RATIO else "warnings"].append("ROLLBACK_PERF_REGRESSION")
    else:
        missing.append("make_ms p50 on both sides")
    if offline["gaps"] is None or online["gaps"] is None:
        missing.append("audio gap counts on both sides")
    elif online["gaps"] > offline["gaps"]:
        report["anomalies"].append("ROLLBACK_AUDIO_GAPS")


def judge_output(report, offline, online, missing):
    """Frame hashes and sound: the first frame that differs, or that only one side drew, is the divergence."""
    a, b = offline["frames"], online["frames"]
    number = {name: int(re.search(r"\d+", name).group()) for name in set(a) | set(b)}
    shared = sorted(set(a) & set(b), key=number.get)
    report.update(frames_compared=len(shared), offline_frames=len(a), online_frames=len(b),
                  vblanks_compared=offline["vblank"].get(number[shared[-1]]) if shared else None,
                  rollbacks=online["rollbacks"])
    first = next((name for name in sorted(number, key=number.get) if a.get(name) != b.get(name)), None)
    if first:
        frame = number[first]
        report.update(first_diverging_frame=frame, offline_hash=a.get(first), online_hash=b.get(first),
                      first_diverging_vblank=offline["vblank"].get(frame, online["vblank"].get(frame)))
        report["anomalies"].append("ROLLBACK_FRAME_DIVERGENCE")
    if offline["wav"] and online["wav"]:
        report["audio_difference"] = audio_difference(offline["wav"], online["wav"])
        if report["audio_difference"]:
            report["anomalies"].append("ROLLBACK_AUDIO_DIVERGENCE")
    else:
        missing.append("a.wav on both sides")
    if not online["rollbacks"]:
        missing.append("a rollback on the online side")


def judge(offline, online, recording, pixels=True):
    report = {"status": None, "recording": recording, "vblanks_compared": None, "frames_compared": 0,
              "first_diverging_vblank": None, "first_diverging_frame": None, "anomalies": [], "warnings": []}
    missing = []
    if pixels:
        judge_output(report, offline, online, missing)
    else:
        missing.append("frame hashes and sound samples")
    judge_cost(report, offline, online, missing)
    report["not_measured"] = missing
    report["status"] = ("FAIL" if report["anomalies"] else "UNPROVEN" if missing
                        else "WARN" if report["warnings"] else "PASS")
    return report


def command(args, folder, stop, extra):
    return [str(Path(args.exe).resolve()), "--disc", str(Path(args.disc).resolve()), "--log", str(folder / "port.log"),
            "--data-directory", str(folder / "data"), "--dump-dir", str(folder), "--headless", "--fixed-clock", "1",
            "--seconds", str(args.run_seconds), "--size", "640x480", "--record", "off", "--present", "tick",
            "--stop-at", str(stop), "--dump-every", "1", "--dump-hashes", str(folder / "frames.txt"),
            "--dump-hash-v", "2", "--audio-dump", "a.wav", "--play-summary", "on"] + extra


def run_side(cmd, folder, limit):
    """One bounded run with no window. Only this run's own output files are removed first."""
    folder.mkdir(parents=True, exist_ok=True)
    for name in ("frames.txt", "port.log", "a.wav"):
        (folder / name).unlink(missing_ok=True)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with open(folder / "out.txt", "w") as out:
        child = subprocess.Popen(cmd, cwd=folder, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                 creationflags=flags)
        try:
            code = child.wait(timeout=limit)
        except subprocess.TimeoutExpired:
            replay_compare.kill_tree(child)
            child.wait()
            raise ValueError(f"the {folder.name} run was still going after {limit} s and was stopped") from None
    if code:
        raise ValueError(f"the {folder.name} run exited {code}; see {folder / 'port.log'}")


def capture(args, out, stop, sides, report):
    """After a divergence: both sides again, capturing the first differing frame, then the rig gate on the pair."""
    frame, shots = report["first_diverging_frame"], {}
    for side, extra in sides.items():
        folder = out / f"{side}_capture"
        shots[side] = folder / "frame"
        run_side(command(args, folder, stop, extra + ["--fcap-pack", f"{shots[side]}:{frame}"]), folder, args.run_seconds + 120)
    if not all((shot / "frame.jsonl").is_file() for shot in shots.values()):
        return {"frame": frame, "status": "not written"}
    rigs = rig_sanity_gate.analyse([shots["online"]], shots["offline"], report)
    (out / "rig_qa.json").write_text(json.dumps(rigs, indent=1) + "\n", encoding="utf-8")
    return {"frame": frame, "status": rigs["verdict"], "report": "rig_qa.json"}


def run(args):
    program = Path(args.exe).read_bytes()
    lacking = [switch for switch in NET_SWITCHES if switch.encode() not in program]
    if lacking:
        raise ValueError(f"{args.exe} has no {' or '.join(lacking)} switch, so rollback cannot be forced on a recording")
    data = Path(args.replay).read_bytes()
    if data[:8] != b"PORTREC1":
        raise ValueError(f"{args.replay} is not a session recording")
    stop, record = replay_compare.last_vblank(data), str(Path(args.replay).resolve())
    # no --net-wait: the kit waits for a second player whenever that switch is present, whatever its value
    sides = {"offline": ["--replay", record],
             "online": ["--net", "host", "--net-delay", "0", "--net-replay", record,
                        "--net-force-rollback", str(FORCE_FRAMES)]}
    out = Path(args.out).resolve()
    for side, extra in sides.items():
        run_side(command(args, out / side, stop, extra), out / side, args.run_seconds + 120)
    report = judge(read_run(out / "offline"), read_run(out / "online"), Path(args.replay).name)
    if report["first_diverging_frame"] is not None and not args.no_capture:
        report["capture"] = capture(args, out, stop, sides, report)
    args.report = args.report or str(out / "parity.json")
    return report


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("--exe", "--disc", "--replay", "--out", "--offline", "--online", "--offline-json", "--online-json"):
        ap.add_argument(name)
    ap.add_argument("--run-seconds", type=int, default=600, help="bound on each side's run")
    ap.add_argument("--no-capture", action="store_true", help="do not capture the first differing frame")
    ap.add_argument("--report", help="write the JSON report here (run mode: OUT/parity.json)")
    args = ap.parse_args(argv)
    modes = [group for group in ((args.exe, args.disc, args.replay, args.out), (args.offline, args.online),
                                 (args.offline_json, args.online_json)) if any(group)]
    if len(modes) != 1 or not all(modes[0]):
        ap.error("give exactly one whole mode: --exe --disc --replay --out, --offline --online, or the two -json")
    try:
        if args.exe:
            report = run(args)
        elif args.offline:
            report = judge(read_run(args.offline), read_run(args.online), Path(args.offline).name)
        else:
            report = judge(read_scene(args.offline_json), read_scene(args.online_json), Path(args.online_json).name, False)
        if args.report:
            Path(args.report).write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError, EOFError, wave.Error) as error:
        print(f"parity_rollback_gate: {error}", file=sys.stderr)
        return 2
    print(f"parity_rollback_gate: {report['status']} frames={report['frames_compared']} "
          f"make_ms={report['offline_make_ms_p50']}->{report['online_make_ms_p50']} ratio={report['make_ms_ratio']} "
          f"gaps={report['offline_audio_gaps']}->{report['online_audio_gaps']}")
    if report["first_diverging_frame"] is not None:
        print(f"  first difference: frame {report['first_diverging_frame']} (vblank {report['first_diverging_vblank']}) "
              f"{report['offline_hash']} != {report['online_hash']}")
    for label, key in (("FAIL", "anomalies"), ("WARN", "warnings"), ("not measured", "not_measured")):
        if report[key]:
            print(f"  {label}: {', '.join(report[key])}")
    return {"FAIL": 1, "UNPROVEN": 2}.get(report["status"], 0)


if __name__ == "__main__":
    sys.exit(main())
