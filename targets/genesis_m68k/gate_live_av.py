"""Exercise the CPU presenter, input pump and audio queue on the crystal clock.

Nearest existing: equivalence.py compares offline video and audio without a device.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import wave

AUDIO = (r"audio verdict: pass rate=48000 submitted=(\d+) expected=(\d+) gaps=(\d+) gap_ms=([\d.]+) "
         r"queue_ms_min=([\d.]+)/avg=[\d.]+/max=[\d.]+ steer_pct=[-.\d]+/trim_pct=([-.\d]+)")
DISPLAY = (r"present check: (\d+) shown, (\d+) of them new frames \((\d+) posted\), "
           r"(\d+) torn, (\d+) not the newest, (\d+) older")
LIVE = (r"live av: ticks=(\d+) pad_reads=(\d+) wall_us=(\d+) wait_us=(\d+) "
        r"worst_5s_us=(\d+) crystal=([\d.]+)")


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def check(log, pal, start, end):
    def fields(pattern):
        found = re.findall(pattern, log)
        require(len(found) == 1, "missing or duplicate verdict " + pattern.split(":")[0])
        return map(float, found[0])

    crystal, clocks = (53203424, 313 * 3420) if pal else (53693175, 262 * 3420)
    submitted, expected, gaps, missing, low, trim = fields(AUDIO)
    n = end * clocks * 48000 // crystal - start * clocks * 48000 // crystal
    require(submitted == expected == n and not gaps and not missing, "PCM count or underrun")
    require(low >= 12 and abs(trim) <= .25, "queue headroom or trim")
    shown, fresh, posts, torn, stale, back = fields(DISPLAY)
    require(shown >= fresh >= 1 and posts >= end-start and not (torn or stale or back), "frame handoff")
    ticks, reads, us, wait, worst, hz = fields(LIVE)
    require(ticks == end-start and reads == end and "replay out of step" not in log, "pad timeline")
    require(worst <= 10000 and wait <= 10000 * (1 + us // 5000000), "context lock contention")
    measured = ticks * 1000000 / us
    require(abs(hz - crystal/clocks) < .00001 and abs(measured/hz-1) <= .0015, "crystal cadence")
    axes = [int(x) for x in re.findall(r"input stress: axis event (\d+)", log)]
    require(axes and axes[-1] >= int((ticks-1)/hz) * 60, "missing SDL axis events")
    require("play summary:" in log and "play verdict:" in log, "missing play stats")
    if start < 7940 and end >= 8010 and pal:
        board = {int(i): (int(ack), int(fm), int(dac)) for i, ack, fm, dac in
                 re.findall(r"board: (\d+) irq=(\d+) fm=(\d+) dac=(\d+)", log)}
        window = range(7940, 8011)
        acks = sum(board[i][0] > board[i-1][0] for i in window)
        require(acks == len(window), f"Hydrocity Z80 IRQs {acks}/{len(window)}")
        require(all(board[i][1] > board[i-1][1] for i in window), "Hydrocity music stopped")
        print("Hydrocity", acks, "IRQs, DAC writes", board[8010][2] - board[7939][2])
    return f"{ticks:.0f} ticks, {measured:.5f} Hz, {worst/1000:.3f} ms wait, {low:.3f} ms min, trim {trim:.4f}%"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("rom", type=Path)
    parser.add_argument("replay", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--save", type=Path)
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--driver", default="wasapi" if os.name == "nt" else "dummy")
    parser.add_argument("--wav", action="store_true")
    parser.add_argument("--window", action="store_true")
    args = parser.parse_args()
    require(args.start >= 0 and args.frames >= 300, "at least 300 live ticks required")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if args.save:
        shutil.copy2(args.save, out / args.save.name)
    end = args.start + args.frames
    cmd = [args.exe.resolve(), "--rom", args.rom.resolve(), "--replay", args.replay.resolve(),
           "--live-replay", "--live-input", "off", "--trace-audio", "--record", "off",
           "--settings", "none", "--no-dialog", "--seconds", "0", "--volume", "0",
           "--data-directory", out, "--save-dir", out, "--log", out / "play.log",
           "--frames", str(end), "--fast-until", str(args.start), "--fps", "144",
           "--present-thread", "on", "--present-check", "on", "--present-stall-us", "7000",
           "--axis-hz", "60", "--pause-unfocused", "off"]
    cmd += ["--window", "960x672"] if args.window else ["--headless"]
    if args.wav:
        cmd += ["--wav", out / "audio.wav"]
    env = dict(os.environ, SDL_AUDIO_DRIVER=args.driver)
    env.pop("GENESIS_SAVE_DIR", None)
    with (out / "console.log").open("wb") as log:
        subprocess.run(cmd, cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=30 + end/30)
    log = (out / "console.log").read_text(encoding="utf-8", errors="replace")
    pal = args.exe.name.lower().startswith("europe")
    result = check(log, pal, args.start, end)
    if args.wav:
        with wave.open(str(out / "audio.wav")) as f:
            n = end * (313 if pal else 262) * 3420 * 48000 // (53203424 if pal else 53693175)
            require(f.getparams()[:4] == (2, 2, 48000, n), "WAV length or format")
    print("PASS", args.replay.name, result)


if __name__ == "__main__":
    main()
