"""Bounded PAL v2 desktop walkthrough and stock comparison. Use fresh data roots."""
import argparse
import hashlib
import os
import subprocess
from pathlib import Path

from check_deathrow_room import single_match

STOCK = (310, 350, 410, 450, 520, 620, 695, 760, 865, 965, 1065, 1165, 1500, 1800, 2040, 2280)
SHOTS = (410, 450, 510, 535, 545, 580, 605, 670, 760, 910, 1130, 1185, 1500, 1900,
         2103, 2155, 2200, 2270, 2330, 2400, 2470, 2550)
PICKS = ("540:Game>Cheats>Unlock all arenas", "570:Game>Cheats>Unlock all teams and players",
         "600:Game>Cheats>Unlock everything", "660:Game>Level select>Single match",
         "720:Game>Level select>Sports>Topdown 4",
         "2160:Game>Cheats>Remove HUD (on or off)", "2240:Game>Cheats>Remove HUD (on or off)")
MOUSE = (r"TEXT=Blitzx\b@425,TEXT=\n@470,MOUSEPOS=240:155@1150,MOUSELEFT@1150+2,"
         "MOUSEPOS=504:424@1200,MOUSELEFT@1200+2,MOUSEMOVE=6:-3@2100+4,MOUSELEFT@2100+4,"
         "MOUSERIGHT@2153+3,MOUSEPOS=320:242@2350,MOUSELEFT@2350+2,"
         "MOUSEPOS=320:194@2500,MOUSELEFT@2500+2")


def run(args, name, exe, keys, frames, extra):
    out = args.out / name
    out.mkdir(parents=True)
    cmd = [exe, "--iso", args.iso, "--no-window", "--live-input", "off", "--settings", "none",
           "--record", "off", "--data-directory", out, "--log", out / "run.log", "--size", "640x480",
           "--xbox-deterministic", "1", "--xbox-display-audit", "--seconds", "300",
           "--input", keys, "--shot-frames", ",".join(map(str, frames)), "--stop-at", str(max(frames)+10)]
    with (out / "stdout.log").open("wb") as log:
        subprocess.run(cmd + extra, cwd=out, env=dict(os.environ, DP_DEATHROW_TRACE="1"),
                       stdout=log, stderr=subprocess.STDOUT, timeout=320, check=True,
                       creationflags=subprocess.CREATE_NO_WINDOW)
    return out


def hashes(out, frames):
    return {n: hashlib.sha256((out / "shots" / f"frame_{n:04d}.png").read_bytes()).hexdigest() for n in frames}


def desktop(args):
    keys = single_match().replace("START@470+2,", "").replace("A@1150+2,A@1200+2,", "")
    keys = keys.replace("DOWN@660+1,A@700+2,", "")
    keys += ",START@2290+3,B@2430+2"
    extra = ["--kbm-inject", MOUSE, "--pad-style", "xbox@485,playstation@520,dreamcast@620"]
    for addon in ("deathrow_desktop", "deathrow_tools", "deathrow_prompts", "deathrow_sprint", "deathrow_8p"):
        extra.extend(["--addon", addon])
    for pick in PICKS:
        extra.extend(["--menu-pick", pick])
    out = run(args, "desktop", args.exe, keys, SHOTS, extra)
    log = (out / "run.log").read_text(errors="replace")
    for required in ("text: the game's field open", "text: the game's field shut",
                     "deathrow: Single match", "lobby=1 button=40", "lobby=1 button=8",
                     "Single Match archive=topdown4 sports=1",
                     "look seat=0 delta=", "mouse=1 buttons=2", "mouse=2 buttons=4", "HUD hidden", "HUD restored",
                     "pause row 0 -> 1", "pause row 0 -> 0", "f=2540 state=8",
                     "deathrow_sprint = on", "deathrow_8p = on"):
        if required not in log:
            raise SystemExit(f"missing {required!r} in {out}")
    if log.count("deathrow: profile locks") != 3 or "profile locks arena=0 team=0 player=0" not in log:
        raise SystemExit("missing unlock evidence")
    print(f"Desktop walkthrough passed, inspect {len(hashes(out, SHOTS))} captures in {out}")


def shortcuts(args):
    keys = single_match().split(",DOWN@660")[0]
    for name, picks, frames, signatures in (
            ("profile", ("660:Single match", "750:Main menu", "850:User Profile"),
             (710, 835, 870, 890, 980, 1100),
             ("f=720 state=0 mode=3 menu=77eae", "f=820 state=0 mode=3 menu=4236b",
              "f=980 state=0 mode=0 menu=7dd6b")),
            ("tutorial", ("660:Practice match (Tutorial)",), (740, 830), ("mode=5 menu=77eae",)),
            ("title", ("660:Title",), (720, 800, 900), ("f=800 state=0 mode=0", "boot=8")),
            ("intro", ("660:Intro",), (730, 750), ("f=720 state=0 mode=0", "boot=4"))):
        extra = ["--addon", "deathrow_tools", "--addon", "deathrow_desktop"]
        for pick in picks:
            extra.extend(["--menu-pick", pick.replace(":", ":Game>Level select>")])
        out = run(args, name, args.exe, keys, frames, extra)
        log = (out / "run.log").read_text(errors="replace").split("f=640 ", 1)[-1]
        if not all(signature in log for signature in signatures):
            raise SystemExit(f"unexpected shortcut result in {out}")
        print(f"{name} passed, inspect {len(hashes(out, frames))} captures in {out}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "iso", "out"):
        parser.add_argument("--" + name, type=lambda s: Path(s).resolve(), required=True)
    parser.add_argument("--reference", type=lambda s: Path(s).resolve(), help="stock executable to compare")
    parser.add_argument("--shortcuts", action="store_true", help="run four isolated front-end checks")
    args = parser.parse_args()
    if args.shortcuts:
        return shortcuts(args)
    if not args.reference:
        return desktop(args)
    stock = run(args, "stock", args.reference, single_match(), STOCK, ["--addons", "off"])
    off = run(args, "off", args.exe, single_match(), STOCK,
              ["--addons", "off", "--addon", "deathrow_desktop", "--addon", "deathrow_tools"])
    baseline, actual = hashes(stock, STOCK), hashes(off, STOCK)
    if "addons: active 00000000, guest hooks 0" not in (off / "run.log").read_text(errors="replace"):
        raise SystemExit("forced off left active hooks")
    if baseline != actual:
        raise SystemExit(f"changed frames: {[n for n in STOCK if baseline[n] != actual[n]]}")
    print(f"{len(STOCK)}/{len(STOCK)} stock PNGs identical")


if __name__ == "__main__":
    main()
