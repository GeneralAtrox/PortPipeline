"""Reproducible European Hitz captures. Run through jobreg with a fresh output directory."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]
START = ",".join(f"START@{t}+3" for t in range(100, 2000, 100))
MODULES = ("hitz_desktop", "hitz_practice", "hitz_local_pads", "hitz_controller_icons")
EXTRA = [arg for name in MODULES for arg in ("--addon", name)]
MENU = "2010:Game>Practice and scrimmage>"
SETS = (
    "keyboard,ps5,switch_pro,xboxone",
    "gamecube,joycon_left,joycon_right,joycon_pair",
    "ps3,ps4,xbox360,generic",
)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def overlay(iso, folder):
    # Reuse another of the owner's own movies locally, then remove it.
    sys.path.insert(0, str(ROOT / "targets/xbox360_ppc/tools"))
    import xiso

    with xiso.Disc(iso) as disc:
        source = next(e for e in disc.entries() if e[0].lower() == "movies/blackbox.avi")
        path = folder / "mods/hitz/Movies/Midway.avi"
        path.parent.mkdir(parents=True)
        path.write_bytes(disc.read(*source[1:3]))
    return digest(path)


def run(args, name, keys, frames, extra=EXTRA, *, executable=None, devices="", movies=False, pcm=False):
    out = args.out / name
    out.mkdir()
    with tempfile.TemporaryDirectory(dir=out) as temp:
        work = Path(temp)
        replacement = overlay(args.iso, work) if movies else None
        cmd = [executable or args.exe, "--iso", args.iso, "--no-window", "--live-input", "off",
               "--settings", "none", "--record", "off", "--data-directory", work, "--log", work / "run.log",
               "--size", "640x480", "--xbox-deterministic", "1", "--xbox-display-audit",
               "--seconds", "180", "--input", keys, "--shot-frames", ",".join(map(str, frames)),
               "--stop-at", str(max(frames) + 10), *extra]
        if pcm:
            cmd += ["--audio-pcm", work / "mix.pcm"]
        env = dict(os.environ, DP_HITZ_DEVICES=devices)
        with (out / "stdout.log").open("wb") as log:
            subprocess.run(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT,
                           creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=195)
        (work / "run.log").replace(out / "run.log")
        text = (out / "run.log").read_text(errors="replace")
        hashes = []
        for frame in frames:
            file = f"frame_{frame:04d}.png"
            shot = work / "shots" / file
            shot.replace(out / file)
            hashes.append(digest(out / file))
        if pcm:
            hashes.append(digest(work / "mix.pcm"))
        if replacement and "--addons" not in extra:
            require(replacement in text and "hdd: isolated profile" in text, "overlay not isolated")
        require("init refused" not in text and "--stop-at reached" in text, name)
        (out / "hashes.txt").write_text("\n".join(hashes) + "\n", encoding="ascii")
        print(name, len(frames), "captures", flush=True)
        return text, hashes


def controls(args):
    # Only a native open request can satisfy a menu: capture. The active
    # state must not activate a second time on the held confirmation.
    for name, keys, mouse in (("online_pad", ",LEFT@2010+3,A@2040+3", []),
                              ("online_mouse", "", ["--kbm-inject", "MOUSEPOS=173:350@2010,MOUSELEFT@2040+2"])):
        panel = args.out / name / "host.bmp"
        log, _ = run(args, name, START + keys, (2000, 2035, 2050),
                     EXTRA + mouse + ["--netplay-shot", "menu:" + str(panel)])
        require(log.count("Online from main menu") == 1 and panel.is_file(), name)

    mouse = (r"MOUSEPOS=470:69@2010,MOUSELEFT@2011+2,MOUSEPOS=188:442@2150,MOUSELEFT@2151+2,"
             r"MOUSEPOS=435:438@2250,MOUSELEFT@2251+2,TEXT=hiX\bT@2320,TEXT=z@2360,TEXT=\n@2410")
    log, _ = run(args, "typing", START, (1990, 2130, 2200, 2300, 2340, 2480), EXTRA + ["--kbm-inject", mouse])
    require(re.findall(r"hitz: typed (..) at", log) == "48 49 58 08 54 5a 0a".split(), "inline editor order")
    require("field open" in log and "field shut" in log, "field capture")

    keys = START + "".join(f",DOWN@{t}+2" for t in range(2180, 2360, 30)) + ",A@2410,X@2550"
    grid = (r"MOUSEPOS=470:410@2010,MOUSELEFT@2011+1,MOUSEPOS=120:240@2710,MOUSELEFT@2710+1,"
            r"TEXT=ceX\b@2730,TEXT=\n@2910")
    log, _ = run(args, "rename", keys, (2520, 2660, 2800, 3000), EXTRA + ["--kbm-inject", grid])
    require(re.findall(r"hitz: typed (..) at", log) == "49 43 45 58 08 0a".split(), "grid editor order")
    require("v2551] text:" in log and "v2911] text:" in log, "Rename field lifetime")

    hover = ("MOUSEPOS=445:350@2000,MOUSEMOVE=1:1@2000+1,WHEELDOWN@2090,"
             "MOUSEPOS=470:65@2180,MOUSELEFT@2180+2,MOUSERIGHT@2350+2")
    log, _ = run(args, "pointer", START, (2060, 2150, 2310, 2460), EXTRA + ["--kbm-inject", hover])
    require(re.findall(r"selected main row (\d)", log) == ["5", "0"], "resting pointer reselected")
    require("wheel=-1" in log and "click=2" in log, "wheel or right click")

    for idx, devices in enumerate(SETS):
        keys = START + ",P2.START@5000,P3.START@5000,P4.START@5000,A@2010"
        log, _ = run(args, f"devices{idx}", keys, (2180,), devices=devices)
        for seat, label in enumerate(devices.split(","), 1):
            require(re.search(rf"controller_{seat} .* {label}$", log, re.M), f"missing seat {seat} {label}")


def tools(args):
    keys = START + ",A@2250,A@2920,A@3200,A@3450"
    label = "Skating practice (Hockey School)"
    log, _ = run(args, "practice", keys, (2052, 2180, 2850, 3060, 3600),
                 ["--addon", "hitz_practice", "--menu-pick", MENU + label])
    require("hitz: " + label in log and "selected main row 5" in log, label)
    keys = START + ",UP@2180+3" + "".join(f",A@{n}+3" for n in range(2330, 4671, 180))
    label = "Scrimmage (Exhibition)"
    log, _ = run(args, "scrimmage", keys, (2150, 2700, 3300, 4500, 4900),
                 EXTRA + ["--menu-pick", MENU + label])
    require("hitz: " + label in log and "selected main row 0" in log, label)

    _, modified = run(args, "overlay", "START@500", (1750, 1800), ["--addon", "hitz_mods"], movies=True)
    log, retail = run(args, "original", "START@500", (1750, 1800),
                      ["--addons", "off", "--addon", "hitz_mods"], movies=True)
    require("mounted Movies" not in log and modified != retail, "overlay bypass")


def stock(args):
    frames = (100, 800, 1200, 1600, 1800, 1900, 2000, 2100, 2400, 2800)
    keys = START + ",START@2000+3,START@2100+3,START@2200+3"
    opts = ["--addons", "off"]
    panel = args.out / "off" / "host.bmp"
    log, enhanced = run(args, "off", keys, frames, opts + EXTRA + ["--netplay-shot", "menu:" + str(panel)], pcm=True)
    require(not panel.exists() and "Online from main menu" not in log, "stock Online menu")
    require("active 00000000, guest hooks 0" in log, "unexpected add-ons")
    _, reference = run(args, "stock", keys, frames, opts, executable=args.stock, pcm=True)
    require(reference == enhanced, "stock PNG/PCM drift")
    print("Stock parity passed for ten PNGs and the complete PCM stream", flush=True)


def room(args):
    """Keep the same enable mask and deliberately vary the local overlays."""
    out = args.out / "room"
    out.mkdir()
    procs = []
    with tempfile.TemporaryDirectory(dir=out) as temp:
        try:
            for side in ("host", "client"):
                work = Path(temp) / side
                work.mkdir()
                overlay(args.iso, work)
                if side == "host":
                    # Only the client replaces the opening movie. The two
                    # machines must agree even before the repair plant.
                    movie = work / "mods/hitz/Movies/Midway.avi"
                    movie.rename(movie.with_name("FMV.avi"))
                    mode = ["--xbox-net-host", str(args.room_port)]
                else:
                    mode = ["--xbox-net-join", f"127.0.0.1:{args.room_port}", "--xbox-net-plant", "1740"]
                cmd = [args.exe, "--iso", args.iso, "--no-window", "--xbox-display-audit",
                       "--xbox-deterministic", "1", "--settings", "none", "--live-input", "off",
                       "--record", "off", "--data-directory", work, "--log", work / "run.log",
                       "--size", "640x480", "--seconds", "180", "--xbox-net-frames", "2100",
                       "--xbox-net-jitter", "2", "--input", START if side == "host" else "A@2030+2",
                       *EXTRA, "--addon", "hitz_mods", *mode]
                with (out / f"{side}.out").open("wb") as log:
                    procs.append(subprocess.Popen(cmd, cwd=work, stdout=log, stderr=subprocess.STDOUT,
                                                  creationflags=subprocess.CREATE_NO_WINDOW))
                if side == "host":
                    time.sleep(0.4)
            for proc in procs:
                require(proc.wait(timeout=195) == 0, "room process failed")
        finally:
            for proc in procs:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=10)
            for side in ("host", "client"):
                log = Path(temp) / side / "run.log"
                if log.exists():
                    log.replace(out / f"{side}.log")

    hashes = []
    for seat, side in enumerate(("host", "client")):
        log = (out / f"{side}.log").read_text(errors="replace")
        result = re.search(rf"xbox online: seat={seat} ticks=2100 hash=([0-9a-f]+) "
                           r"checks=([0-9]+) resyncs=1 jitter=2 barrier=1", log)
        require(result and int(result[2]) > 0 and "hitz_mods: mounted Movies" in log, side)
        if seat:
            require("injected guest MMIO bit error at tick 1740" in log, "missing repair plant")
        hashes.append(result[1])
        print(result.group(), flush=True)
    require(hashes[0] == hashes[1], "different peer hashes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("exe", "iso", "out", "stock"):
        parser.add_argument("--" + option, type=Path, required=option != "stock")
    parser.add_argument("--room-port", type=int, help="also verify two local peers and checkpoint repair")
    args = parser.parse_args()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    args.exe, args.iso = args.exe.resolve(), args.iso.resolve()
    if args.stock:
        args.stock = args.stock.resolve()
    print("Executable", digest(args.exe), flush=True)
    if args.room_port:
        room(args)
    stock(args)
    controls(args)
    tools(args)
    print("Hitz walkthrough passed. Inspect the named captures in", args.out)
