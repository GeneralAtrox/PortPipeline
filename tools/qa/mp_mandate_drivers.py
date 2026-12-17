"""Local two-seat adapters. Each run gets fresh logs, saves, working dirs and UDP port.

Nearest existing: tools/qa_sweep.py - varies peer display settings and does not
drive both pads through game-specific multiplayer menus.
"""
from dataclasses import dataclass
import json
import os
from pathlib import Path
import runpy
import shutil
import socket
import subprocess
import time

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
XBOX_TESTS = ROOT / "targets/xbox_x86/tests"


def integrations():
    if "PHANGRADE_INTEGRATIONS" in os.environ:
        return Path(os.environ["PHANGRADE_INTEGRATIONS"]).resolve()
    return next((p / "Integrations" for p in ROOT.parents if (p / "Integrations").is_dir()),
                ROOT / "Integrations")


def xbox_builds():
    if "PHANGRADE_WORK" in os.environ:
        return Path(os.environ["PHANGRADE_WORK"]).resolve() / "xbox-own-screen-fixes"
    if os.name == "nt":
        import ctypes
        for drive in os.listdrives():
            if ctypes.windll.kernel32.GetDriveTypeW(drive) == 3:  # fixed disks only
                path = Path(drive) / "PhangradeWork/xbox-own-screen-fixes"
                if path.is_dir():
                    return path
    return ROOT / ".work/xbox-own-screen-fixes"


@dataclass(frozen=True)
class Route:
    console: str
    folder: str
    build: str
    stop: int
    shot: int
    addons: tuple = ()
    seed: str = ""
    script: str = ""


# Reuse clean play inputs, never the test scripts' intentional desync injections.
ROUTES = {
    "vigilante8": Route("Dreamcast", "Vigilante8", "v8lobby", 4200, 4200, script="port/tests/inputs.py"),
    "dynamitecop": Route("Dreamcast", "DynamiteCop", "v015", 4500, 4440, script="scripts/mission.py"),
    "powerstone2": Route("Dreamcast", "PowerStone2", "v010", 4800, 4650, ("online_ui",)),
    "toycommander": Route("Dreamcast", "ToyCommander", "sync", 6900, 6300,
                          seed=".work/audit69/netRSplantFinalHost/cards/vmu_save_A1.bin"),
    "spawn": Route("Dreamcast", "Spawn In the Demon's Hand", "stubfix", 5460, 5400, ("online_ui",)),
    "robopit": Route("Saturn", "Robopit", "static", 5700, 5700,
                     seed=".work/recordings/core-2026-11-18/mk4save.bin", script="port/tests/test_native.py"),
    "deathrow": Route("Xbox", "Deathrow", ".work/join4-xbp/build", 1740, 1620,
                      ("deathrow_online_view", "deathrow_desktop", "deathrow_online_ui")),
    "mechassault": Route("Xbox", "MechAssault", ".work/join4-xbp/build", 5040, 4930,
                         ("mechassault_coop_campaign", "mechassault_online"),
                         ".work/join4-xbp/proof-vram/reuse/hdd", str(XBOX_TESTS / "check_mechassault_coop.py")),
    "phantom": Route("Xbox", "PhantomCrash", ".work/vsfix/build_fix", 2400, 2330, ("phantomcrash_online_ui",)),
}


@dataclass(frozen=True)
class Driver:
    game: str
    route: Route
    root: Path
    exe: Path
    disc: Path

    @property
    def size(self):
        return (320, 256) if self.route.console == "Saturn" else (640, 480)

    def frame(self, seat):
        n = self.route.shot
        if self.route.console == "Dreamcast" and self.game != "powerstone2":
            # The Dreamcast presentation index can lag the vblank counter.
            # Capture the exact vblank, preserving the full native scene.
            images = list((seat / "scene").glob("*.bmp"))
            if len(images) != 1:
                raise ValueError(f"expected one scene at blank {n} in {seat}")
            scene = json.loads(images[0].with_suffix(".json").read_text(encoding="utf-8"))
            if scene["scene"]["vblank"] != n:
                raise ValueError(f"wrong scene tick in {seat}")
            with Image.open(images[0]) as frame:
                frame.save(seat / "scene.png")
            return seat / "scene.png"
        return seat / (f"shots/frame_{n}.png" if self.route.console == "Xbox" else f"frame_{n:06}.png")


def cache_files(root, route):
    # Going Down Hard's route assumes the game has already cached its intro.
    cache = root / route.build / "hdd/partition5"
    return [cache / name for name in ("Control.cache", "0ac56ec1.cache", "fbd13caa.cache")]


def resolve(game):
    r = ROUTES[game]
    platform = {"Saturn": "SegaSaturn", "Dreamcast": "DreamCast", "Xbox": "Xbox"}[r.console]
    root = integrations() / platform / r.folder
    if r.console == "Dreamcast":
        port = root / "port"
        disc = port / json.loads((port / "game.json").read_text(encoding="utf-8"))["disc"]
        exe = port / "build" / r.build / "port.exe"
    elif r.console == "Saturn":
        disc = next((root / "Robo Pit (Europe)").rglob("*.cue"), None)
        if not disc:
            raise FileNotFoundError("Robo Pit EU cue missing")
        exe = root / "port/build" / r.build / "game.exe"
    else:
        disc = root / ("ISOs/Phantom Crash (Europe).xiso.iso" if game == "phantom" else r.folder + ".xiso.iso")
        exe = xbox_builds() / r.folder / "xbp_run.exe"
        if not exe.is_file():
            exe = root / r.build / "xbp_run.exe"
    override = os.getenv(f"PHANGRADE_MP_{game.upper()}_EXE")
    if override:
        exe = Path(override).resolve()
    required = [exe, disc]
    if r.console == "Saturn":
        required.append(exe.parent / "image.bin")
    if r.script:
        required.append(root / r.script)
    if game == "mechassault":
        if not any((root / r.seed).rglob("MASave.sav")):
            raise FileNotFoundError("MechWarrior test profile")
        required.extend(cache_files(root, r))
    elif r.seed:
        required.append(root / r.seed)
    for path in required:
        if not path.is_file():
            raise FileNotFoundError(str(path))
    return Driver(game, r, root, exe, disc.resolve())


def inputs(driver):
    game, r = driver.game, driver.route
    script = runpy.run_path(str(driver.root / r.script)) if r.script else {}
    if game in ("vigilante8", "dynamitecop"):
        buttons = script["versus" if game == "vigilante8" else "buttons"]
        return buttons(1), buttons(2)
    if game == "robopit":
        return tuple(",".join(p.removeprefix("P2.") for p in script["VS"] if p.startswith("P2.") == guest)
                     for guest in (False, True))
    if game == "mechassault":
        return script["HOST"], script["CLIENT"]
    if game == "phantom":
        # VS mode, pc10. The add-on drives the host to VS until the first press.
        return (",".join(f"A@{t}+2" for t in range(850, 2400, 60)),) * 2
    if game == "deathrow":
        # dr10, online auto-profile route through Single Match.
        host = [f"A@{t}+2" for t in range(150, 901, 50)]
        host.insert(8, "LEFT@535+4")
        return (",".join(host) + ",LEFT@920,START@960+2,A@1020+2,START@1100+2,A@1200+2,"
                "LSRIGHT@1330+40,LSUP@1410+50,A@1500+2,A@1600+2,A@1700+2",
                "RIGHT@535+4,A@550+2,RIGHT@620+4,A@650+2,A@890+2,A@940+2,A@1020+2,A@1110+2,"
                "A@1170+2,A@1230+2,A@1280+2,LSLEFT@1320+70,LSUP@1460+50,B@1540+3,LSRIGHT@1650+80")
    if game == "toycommander":  # audit69, two-seat battle with the arena card
        return ("START@900,START@1200,A@1500,A@1800,A@2100,A@2400,A@2700,A@3000,DOWN@3400+6,"
                "A@3550+6,A@3900+6,A@4650+6,UP@5900+180", "A@3700+6,A@3950+6,LEFT@5950+100")
    if game == "powerstone2":  # online overhaul, direct net2 adventure
        return ("DOWN@850,DOWN@885,DOWN@920,A@1080,RIGHT@1310,A@1410,A@1490,START@1640,A@1800,A@2020,"
                "START@2230,A@2400,A@3100,A@3500,RIGHT@3950+80,B@3980,A@4100,RIGHT@4280+62,A@4350,"
                "X@4450,LEFT@4550+90,B@4590,A@4700",
                "UP@812,A@866,START@940,START@1250,DOWN@1360,A@1440,A@1510,LEFT@3920+62,B@3970,"
                "LEFT@4100+60,A@4170,DOWN@4280+50,B@4310,X@4350,A@4530,B@4580,LEFT@4690+72,B@4720,A@4880")
    if game == "spawn":  # online_ui routes connected pads directly to Battle Royal
        select = ",".join(f"A@{t}+4" for t in range(900, 4250, 90))
        return "START@800,START@1200,START@1700,START@2200," + select + ",LEFT@4700+120,X@5020+24", select + ",RIGHT@4650+180,A@5000+10"
    raise ValueError(f"No inputs for {game}")


def command(driver, seat, guest, port, buttons):
    r = driver.route
    saves = seat / "saves"
    saves.mkdir()
    if r.seed:
        src = driver.root / r.seed
        if driver.game == "mechassault":
            shutil.copytree(src, saves / "hdd")
            cache = saves / "hdd/partition5"
            cache.mkdir(exist_ok=True)
            for path in cache_files(driver.root, r):
                shutil.copy2(path, cache)
        elif driver.game == "toycommander":
            shutil.copy2(src, saves / src.name)
        elif not guest:
            shutil.copy2(src, seat / "save.bin")
    args = [driver.exe, "--no-dialog", "--settings", "none", "--live-input", "off",
            "--data-directory", seat, "--log", seat / "run.log", "--seconds", "540",
            "--size", "%dx%d" % driver.size, "--input", buttons]
    for addon in r.addons:
        args.extend(["--addon", addon])
    if r.console == "Xbox":
        args += ["--iso", driver.disc, "--no-window", "--xbox-display-audit", "--xbox-deterministic", "1",
                 "--xbox-net-frames", r.stop, "--xbox-net-jitter", "2", "--shot-frames", r.shot]
        args += ["--xbox-net-join", "127.0.0.1:" + port] if guest else ["--xbox-net-host", port]
    else:
        args += ["--disc", driver.disc, "--headless", "--fixed-clock", "1", "--audio", "off",
                 "--record", "off", "--present", "tick", "--save-dir", saves, "--stop-at", r.stop,
                 "--dump-dir", seat, "--dump-frames", r.shot]
        if r.console == "Saturn":
            args += ["--image", driver.exe.parent / "image.bin", "--save", seat / "save.bin",
                     "--game-log", "on", "--fallback", "on", "--net-pace", "off", "--net-delay", "3",
                     "--net-hash-every", "1", "--dump-ram", "on"]
            args += ["--net-join", "127.0.0.1:" + port] if guest else ["--net-host", port, "--net-wait", "on"]
        else:
            args += ["--net-port", port, "--vmu-screen", "off"]
            args += ["--net", "127.0.0.1"] if guest else ["--net", "host", "--net-wait", "1"]
            if driver.game != "powerstone2":
                args += ["--scene-state", "off", "--scene-dir", seat / "scene", "--scene-dump-at", r.shot]
    return list(map(str, args))


def free_port():
    for _ in range(20):
        with socket.socket(type=socket.SOCK_DGRAM) as sock, socket.socket(type=socket.SOCK_DGRAM) as other:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
            if port < 65535:
                try:
                    other.bind(("127.0.0.1", port + 1))
                    return str(port)
                except OSError:
                    continue
    raise OSError("no free UDP port pair")


def play(driver, seats):
    port = free_port()
    commands = [command(driver, seat, i, port, pad)
                for i, (seat, pad) in enumerate(zip(seats, inputs(driver), strict=True))]
    processes = []
    try:
        for seat, args in zip(seats, commands):
            (seat / "command.json").write_text(json.dumps(args, indent=2), encoding="utf-8")
            env = dict(os.environ, PHANGRADE_LOBBY_URL="off", SDL_AUDIO_DRIVER="dummy",
                       TEMP=str(seat), TMP=str(seat))
            with (seat / "stdout.log").open("wb") as log:
                processes.append(subprocess.Popen(args, cwd=seat, env=env, stdout=log, stderr=subprocess.STDOUT,
                                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)))
            if len(processes) == 1:
                if driver.route.console == "Dreamcast":
                    until = time.monotonic() + 30
                    log = seat / "run.log"
                    while not log.exists() or b"hosting, UDP port" not in log.read_bytes():
                        if time.monotonic() >= until or processes[0].poll() is not None:
                            raise RuntimeError("host did not start, inspect seat0/stdout.log")
                        time.sleep(.05)
                else:
                    time.sleep(.8)
        until = time.monotonic() + 570
        while any(p.poll() is None for p in processes):
            if any(p.poll() for p in processes):
                break
            if time.monotonic() >= until:
                raise TimeoutError("loopback timed out")
            time.sleep(.15)
    finally:
        for p in processes:
            if p.poll() is None:
                p.kill()
            p.wait()
        for p, seat in zip(processes, seats):
            (seat / "exit.json").write_text(json.dumps({"pid": p.pid, "code": p.returncode}), encoding="utf-8")
    return [p.returncode for p in processes]


def save_exports(driver, seats):
    """The VS routes may end before a save event. Never credit an unchanged input card."""
    if driver.game == "mechassault":
        seed = driver.root / driver.route.seed
        rel = next(seed.rglob("MASave.sav")).relative_to(seed)
        paths = [seat / "saves/hdd" / rel for seat in seats]
        original = seed / rel
    elif driver.game == "vigilante8":
        paths = [seat / "saves/v8-garage.netplay" for seat in seats]
        original = None
    elif driver.route.console == "Dreamcast":
        paths = [seat / "saves/vmu_save_A1.bin" for seat in seats]
        original = driver.root / driver.route.seed if driver.route.seed else None
    else:
        # Robo Pit VS only reads a host seed. Deathrow Single Match has no
        # Conquest export and Phantom VS has no campaign save mandate.
        return None
    written = [p if p.is_file() and (original is None or p.stat().st_mtime_ns != original.stat().st_mtime_ns
                                     or p.read_bytes() != original.read_bytes()) else None for p in paths]
    return written if any(written) or driver.game == "mechassault" else None
