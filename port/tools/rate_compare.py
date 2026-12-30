"""Compare the same script at the package default and a chosen simulation rate.

Each run starts on the fixed clock and changes to real time at --from.
Logs go in build/rate/default and build/rate/<hz>. The title must support
the requested rate through its native C package.

"""
import argparse
import re
import shutil
import sys

import regress
from build import run
import game_config

FAST_VBLANKS_PER_S = 400   # a cautious rate for the fixed-clock part, for the watchdog


def summary(log_text, start):
    """Presentation readouts after the requested vertical blank."""
    rates = [float(m[1]) for m in re.finditer(r"^gfx: ([\d.]+) frames a second presented .* vblank (\d+)\)$",
                                              log_text, re.M) if int(m[2]) > start]
    lines = []
    if rates:
        lines.append(f"presented: {min(rates):.1f} to {max(rates):.1f} frames a second "
                     f"(mean {sum(rates) / len(rates):.1f} over {len(rates)} readouts)")
    m = re.findall(r"^EXIT: (.*)$", log_text, re.M)
    lines.append("exit: " + (m[-1] if m else "no EXIT line"))
    return lines


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", default=None, help="the folder with game.json (default: the current folder)")
    ap.add_argument("--script", required=True, help="a tests/NAME.script for the input and arguments")
    ap.add_argument("--from", dest="start", type=int, required=True, help="the vertical blank real time starts at")
    ap.add_argument("--watch", type=int, default=40, help="seconds of real time per run")
    ap.add_argument("--sim-hz", required=True, type=int, choices=(30, 50, 60, 120, 144))
    ap.add_argument("--fps", type=int, default=0, help="presentation cap, 0 for uncapped")
    ap.add_argument("--window", help="a window of this size (WxH) instead of full screen")
    ap.add_argument("--headless", action="store_true")
    a = ap.parse_args(argv)
    cfg = game_config.load(game_config.find_game(a.game))
    if not cfg["disc"]:
        raise SystemExit("rate_compare needs game.json disc")
    s = regress.parse_script(cfg["dir"] / "tests" / f"{a.script}.script")
    seconds = a.start // FAST_VBLANKS_PER_S + 20 + a.watch
    for mode in ("default", str(a.sim_hz)):
        out = cfg["dir"] / "build" / "rate" / mode
        shutil.rmtree(out, ignore_errors=True)
        out.mkdir(parents=True)
        cmd = [str(cfg["dir"] / "build" / "x86" / "port.exe"), "--disc", str(cfg["disc"]), "--seconds", str(seconds),
               "--log", str(out / "port.log"), "--fast-until", str(a.start), "--present", "tick", "--fps", str(a.fps)]
        if cfg["fsca_table"]:
            cmd += ["--check-fsca", str(cfg["fsca_table"])]
        if s["input"]:
            cmd += ["--input", ",".join(s["input"])]
        if mode != "default":
            cmd += ["--sim-hz", mode]
        if a.headless:
            cmd += ["--headless"]
        elif a.window:
            cmd += ["--window", a.window]
        cmd += s["args"]
        print(f"{mode}: fast to vertical blank {a.start}, then {a.watch} s of real time (watchdog {seconds} s)",
              flush=True)
        rc, _ = run(cmd, seconds + 60, cwd=out)
        log = (out / "port.log").read_text(encoding="utf-8", errors="replace") if (out / "port.log").exists() else ""
        if "host: real time from vertical blank" not in log:
            print(f"    real time never started (exit {rc}): raise the watchdog or lower --from")
        for line in summary(log, a.start):
            print("    " + line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
