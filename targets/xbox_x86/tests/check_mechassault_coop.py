"""Replay Going Down Hard on a shared Xbox Mode A room.

Pass a disposable MechWarrior profile seed as described in COOP_CAMPAIGN_NOTES.md.
The two guests use separate copies. Keep screenshots for visual review.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import time


HOST = ("START@300,START@1000,A@1100,START@1200,A@1350,A@1500,START@1650,"
        "A@1800,A@3540+3,A@3750+3,A@3900+3,LSUP@3910+490,R@3950+125,"
        "LSLEFT@4450+80,R@4550+160,LSUP@4760+270,R@4800+140")
CLIENT = ("LSUP@3900+200,R@3950+120,LSLEFT@4140+45,R@4220+160,"
          "LSUP@4450+660,R@4580+160,R@4860+160")
SHOTS = (2100, 3500, 3930, 4050, 4210, 4350, 4440, 4620, 4800, 5000)


def launch(args, client):
    out = args.out / ("client" if client else "host")
    out.mkdir()
    shutil.copytree(args.seed, out / "hdd")
    cmd = [args.exe, "--iso", args.iso, "--no-window", "--xbox-display-audit",
           "--addon", "mechassault_coop_campaign=on", "--live-input", "off",
           "--settings", "none", "--data-directory", out, "--log", out / "run.log",
           "--size", "640x480", "--xbox-deterministic", "1", "--seconds", "540",
           "--xbox-net-frames", "5040", "--xbox-net-jitter", "2",
           "--input", CLIENT if client else HOST, "--shot-frames", ",".join(map(str, SHOTS))]
    if client:
        cmd += ["--xbox-net-join", f"127.0.0.1:{args.port}", "--xbox-net-plant", "4320"]
    else:
        cmd += ["--xbox-net-host", str(args.port)]
    with (out / "stdout.log").open("wb") as log:
        return subprocess.Popen(cmd, cwd=out, stdout=log, stderr=subprocess.STDOUT,
                                creationflags=subprocess.CREATE_NO_WINDOW)


def check(out):
    hashes = []
    checkpoints = []
    for seat, side in enumerate(("host", "client")):
        log = (out / side / "run.log").read_text(errors="replace")
        result = re.search(rf"online: seat={seat} ticks=5040 hash=([0-9a-f]{{16}}) "
                           r"checks=83 resyncs=1 jitter=2 barrier=1", log)
        if not result or not int(result[1], 16) or "EXIT: Xbox network run complete" not in log:
            raise SystemExit(f"missing barrier or unexpected repair count on {side}")
        if log.count("Campaign co-op: Mission01.wdf P1=") != 1:
            raise SystemExit(f"expected one Mission 1 co-op spawn on {side}")
        if not seat and "resync tick 4320 " not in log:
            raise SystemExit("host missed the planted error")
        if seat and "injected guest MMIO bit error at tick 4320" not in log:
            raise SystemExit("client missed injection")
        # The barrier may be reached a few frames later under jitter.
        # Exclude admission at frame zero and compare the actual repair.
        event = "applied checkpoint at frame" if seat else "checkpoint frame"
        frames = [int(n) for n in re.findall(rf"xbox online: {event} (\d+)", log) if int(n)]
        if len(frames) != 1 or not 4320 <= frames[0] < 4380:
            raise SystemExit(f"unexpected repair on {side} at {frames}")
        checkpoints.append(frames[0])
        hashes.append(result[1])
        print(result[0])
    if checkpoints[0] != checkpoints[1] or hashes[0] != hashes[1]:
        raise SystemExit("final peer states differ")
    for frame in SHOTS:
        file = Path("shots") / f"frame_{frame}.png"
        same = (out / "host" / file).read_bytes() == (out / "client" / file).read_bytes()
        if frame >= 3930 and same:
            raise SystemExit(f"expected distinct co-op cameras at {frame}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("exe", "iso", "out", "seed"):
        parser.add_argument("--" + key, type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--port", type=int, default=27967)
    args = parser.parse_args()
    if args.out.is_relative_to(args.seed):
        parser.error("choose an output directory outside the HDD seed")
    args.out.mkdir(parents=True)
    peers = []
    try:
        peers.append(launch(args, False))
        time.sleep(0.6)
        peers.append(launch(args, True))
        for peer in peers:
            if peer.wait(timeout=560):
                raise SystemExit(f"room failed, inspect {args.out}")
    finally:
        for peer in peers:
            if peer.poll() is None:
                peer.kill()
                peer.wait(timeout=10)
    check(args.out)


if __name__ == "__main__":
    main()
