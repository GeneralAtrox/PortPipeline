"""Exercise Deathrow EU v2 Single Match in two isolated Xbox Mode A processes.

Run through jobreg with --exe, --iso and a new --out. Keep the logs and
screenshots for review. Both players use their own local controller one.
"""
import argparse
import os
import re
import subprocess
import time
from pathlib import Path


def single_match():
    """Skip the intros, create a profile and choose Single Match / Sports View."""
    inputs = [f"START@{n}+4" for n in range(20, 281, 20)]
    inputs += ["LEFT@360+1", "A@390+2", "START@470+2", "DOWN@550+1",
               "RIGHT@590+1", "A@620+2", "DOWN@660+1"]
    inputs += [f"A@{n}+2" for n in range(700, 1451, 50)]
    inputs += ["LEFT@1470+1", "START@1510+2", "A@1570+2", "START@1650+2",
               "A@1750+2", "LSRIGHT@1880+40", "LSUP@1960+50", "A@2050+2",
               "A@2150+2", "A@2250+2"]
    return ",".join(inputs)


def launch(args, client):
    out = args.out / ("client" if client else "host")
    out.mkdir()
    cmd = [args.exe, "--iso", args.iso, "--headless", "--live-input", "off",
           "--settings", "none", "--data-directory", out, "--log", out / "run.log",
           "--size", "640x480", "--xbox-deterministic", "1", "--seconds", "560",
           "--xbox-net-frames", "2460", "--xbox-net-jitter", "2", "--input",
           ("RIGHT@1170+4,A@1200+2,A@1440+2,A@1490+2,A@1570+2,A@1660+2,A@1720+2,"
            "A@1780+2,A@1830+2,LSLEFT@1870+70,"
            "LSUP@2010+50,B@2090+3,LSRIGHT@2200+80") if client else single_match(),
           "--shot-frames", "640,1190,1500,1800,1920,2040,2160,2280,2400,2459"]
    if client:
        cmd += ["--xbox-net-join", f"127.0.0.1:{args.port}", "--xbox-net-plant", "2100"]
    else:
        cmd += ["--xbox-net-host", str(args.port)]
    if args.local_views:
        cmd[cmd.index("--headless")] = "--no-window"
        cmd[cmd.index("--shot-frames") + 1] = "640,1190,1500,1800,1920,2040,2160,2189,2280,2400,2459"
        cmd += ["--xbox-display-audit", "--addon", "deathrow_online_view", "--addon", "deathrow_desktop"]
        if client:
            cmd += ["--kbm-inject", "MOUSEMOVE=42:-4@2180+10"]
    with (out / "stdout.log").open("wb") as log:
        env = dict(os.environ, DP_DEATHROW_TRACE="1") if args.local_views else None
        return subprocess.Popen(cmd, cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT,
                                creationflags=subprocess.CREATE_NO_WINDOW)


def check(out, local_views=False):
    logs = [(out / side / "run.log").read_text(errors="replace") for side in ("host", "client")]
    hashes = []
    for seat, log in enumerate(logs):
        result = re.search(rf"online: seat={seat} ticks=2460 hash=([0-9a-f]{{16}}) "
                           r"checks=([0-9]+) resyncs=([0-9]+) jitter=2 barrier=1", log)
        if not result or not int(result[2]) or not int(result[1], 16):
            raise SystemExit(f"missing final barrier for seat {seat}")
        # The arena is already visible behind Choose Starting Lineup. The
        # gameplay HUD uses indexed UP draws only after both players confirm.
        if "library: first D3DDevice_DrawIndexedVerticesUP" not in log:
            raise SystemExit(f"did not reach the playable match on seat {seat}")
        if int(result[3]) != 1 or "EXIT: Xbox network run complete" not in log:
            raise SystemExit(f"unexpected resync count or incomplete run on seat {seat}")
        print(result[0])
        hashes.append(result[1])
        if local_views and f"deathrow: fullscreen local view seat={seat}" not in log:
            raise SystemExit(f"missing local camera on seat {seat}")
    if hashes[0] != hashes[1] or "resync tick 2100 " not in logs[0]:
        raise SystemExit("repair not requested at the planted divergence or final hash mismatch")
    if ("injected guest MMIO bit error at tick 2100" not in logs[1] or
            not re.search(r"applied checkpoint at frame 21\d\d\b", logs[1])):
        raise SystemExit("missing client repair")
    if local_views:
        aim = [re.findall(r"deathrow: look seat=1 delta=42\.0,-4\.0 [^\n]+", log) for log in logs]
        if len(aim[0]) != 10 or aim[0] != aim[1]:
            raise SystemExit("client mouse aim did not replicate after repair")
        for frame in (1500, 2040, 2280, 2400):
            left, right = [(out / side / "shots" / f"frame_{frame}.png").read_bytes()
                           for side in ("host", "client")]
            if (left == right) != (frame == 1500):
                raise SystemExit(f"unexpected camera sharing at {frame}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "iso", "out"):
        parser.add_argument("--" + name, type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--port", type=int, default=27845)
    parser.add_argument("--local-views", action="store_true", help="check shared lineup and separate peer views")
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    peers = []
    try:
        peers.append(launch(args, False))
        time.sleep(0.6)
        peers.append(launch(args, True))
        deadline = time.monotonic() + 600
        while any(peer.poll() is None for peer in peers):
            if any(peer.returncode for peer in peers) or time.monotonic() >= deadline:
                raise SystemExit(f"room stopped or timed out, inspect {args.out}")
            time.sleep(0.5)
        if any(peer.returncode for peer in peers):
            raise SystemExit(f"room failed, inspect {args.out}")
    finally:
        for peer in peers:
            if peer.poll() is None:
                peer.kill()
                peer.wait(timeout=10)
    check(args.out, args.local_views)


if __name__ == "__main__":
    main()
