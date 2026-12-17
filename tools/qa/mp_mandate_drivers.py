"""Local multiplayer adapters. Each run gets fresh logs, saves, working dirs and UDP port.

Nearest existing: tools/qa_sweep.py - varies peer display settings and does not
drive all pads through game-specific multiplayer menus.
"""
from dataclasses import dataclass, replace
import json
import os
from pathlib import Path
import runpy
import shutil
import socket
import subprocess
import time

from PIL import Image

if __package__:
    from .mp_mandate_inputs import inputs, solo_input, championship_inputs
else:
    from mp_mandate_inputs import inputs, solo_input, championship_inputs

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
    max_seats: int = 2
    # Allow time for the final hash to reach the host before disconnecting.
    grace: int = 0
    scene: bool = True
    boot: int = 0  # Blanks before the initial Saturn network checkpoint.
    campaign: bool = False  # Toy Commander starts its campaign through the native lobby.


# Reuse clean play inputs, never the test scripts' intentional desync injections.
ROUTES = {
    "toohuman": Route("Xbox360", "TooHuman", ".work/qa", 7000, 5050, script="scripts/check_th_online.py"),
    "gigawing": Route("Dreamcast", "GigaWing", "gw_mandate", 4020, 3590, ("online_ui",), grace=30, scene=False),
    "soulcalibur": Route("Dreamcast", "SoulCalibur", "mandate", 2760, 1859, ("online_ui",), grace=30, scene=False),
    "hydrothunder": Route("Dreamcast", "HydroThunder", "mandate", 2460, 800, ("online_ui",),
                          script="scripts/route_inputs.py", max_seats=4, grace=30, scene=False),
    "penpen": Route("Dreamcast", "PenPen", "online", 4320, 3120,
                    script="scripts/race_loopback.py", max_seats=4, grace=30, scene=False),
    "speeddevils": Route("Dreamcast", "Speed Devils", "mandate", 6420, 5690, ("online_ui",),
                         script="scripts/inputs.py", grace=30),
    "blastchamber": Route("Saturn", "Blast Chamber", "static", 3350, 3350, ("bc_online",), max_seats=4),
    "saturnbomberman": Route("Saturn", "SaturnBomberman", "online_test", 9900, 9900,
                             ("bm_online", "bm_four"), max_seats=4, boot=200),
    "nhlhitz": Route("Xbox", "NHL Hitz 2003", "build", 7440, 7300, ("xbox_render",), script="tests/smoke.py"),
    "vigilante8": Route("Dreamcast", "Vigilante8", "v8lobby", 4200, 4200, script="port/tests/inputs.py"),
    "dynamitecop": Route("Dreamcast", "DynamiteCop", "v015", 4500, 4440, script="scripts/mission.py"),
    "powerstone2": Route("Dreamcast", "PowerStone2", "v010", 4800, 4650, ("online_ui",), scene=False),
    "toycommander": Route("Dreamcast", "ToyCommander", "sync", 6900, 6300, ("online_ui",),
                          seed=".work/audit69/netRSplantFinalHost/cards/vmu_save_A1.bin", grace=30),
    "spawn": Route("Dreamcast", "Spawn In the Demon's Hand", "stubfix", 5460, 2900,
                   ("online_ui", "boot", "grid"), grace=30),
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
        if self.route.console == "Xbox360":
            return 1280, 720
        if self.route.console == "Saturn":
            return {"robopit": (320, 256), "saturnbomberman": (640, 224), "blastchamber": (320, 240)}[self.game]
        return 640, 480

    def frame(self, seat):
        n = self.route.shot
        if self.route.console == "Dreamcast" and self.route.scene:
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
    platform = {"Saturn": "SegaSaturn", "Dreamcast": "DreamCast"}.get(r.console, r.console)
    root = integrations() / platform / r.folder
    if r.console == "Xbox360":
        disc, exe = root / "game/image.bin", root / r.build / "xbox_run.exe"
        if not (root / "game/data").is_dir() or not (root / "save/TH1_SaveGame0").exists():
            raise FileNotFoundError("Too Human game data or campaign save")
    elif r.console == "Dreamcast":
        port = root / "port"
        disc = port / json.loads((port / "game.json").read_text(encoding="utf-8"))["disc"]
        exe = port / "build" / r.build / "port.exe"
    elif r.console == "Saturn":
        directory = {"robopit": "Robo Pit (Europe)",
                     "blastchamber": "Game Files/Blast Chamber (Europe) Saturn",
                     "saturnbomberman": "GameFiles/Saturn Bomberman (USA) (1S)"}[game]
        disc = next((root / directory).rglob("*.cue"), None)
        if not disc:
            raise FileNotFoundError(f"{directory} cue missing")
        exe = root / "port/build" / r.build / "game.exe"
    else:
        disc = root / ("ISOs/Phantom Crash (Europe).xiso.iso" if game == "phantom" else r.folder + ".xiso.iso")
        if game == "nhlhitz":
            disc = root / "NHL Hitz 2003 (Europe).xiso.iso"
        exe = xbox_builds() / r.folder / "xbp_run.exe"
        if not exe.is_file():
            exe = root / r.build / "xbp_run.exe"
    override = os.getenv(f"PHANGRADE_MP_{game.upper()}_EXE")
    if override:
        exe = Path(override).resolve()
    required = [exe, disc]
    if game == "saturnbomberman":
        required.append(root / ".work/join4/verified/image.bin")
        required.append(root / ".work/join4/battle-input.txt")
    if game == "blastchamber":
        required.append(root / "port/chamber101.json")
    if game == "robopit":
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


ROOM_SCENES = {"soulcalibur": 1911, "hydrothunder": 1721, "toycommander": 6300, "spawn": 2900}


def timed_route(driver):
    # A scene is addressed by vblank. The normal frame captures for
    # Soulcalibur and Hydro Thunder use presentation indices instead.
    if driver.game in ROOM_SCENES:
        return replace(driver, route=replace(driver.route, shot=ROOM_SCENES[driver.game], scene=True))
    return driver


def command(driver, seat, guest, port, buttons, count=2, perf=False, offline_saves=None):
    r = driver.route
    offline = offline_saves is not None
    saves = offline_saves if offline else seat / "saves"
    if not offline:
        saves.mkdir()
    if r.seed and not offline:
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
    args += ["--save-dir", saves, "--record", "off"]
    if perf:
        args += ["--audio", "on", "--fps", "60", "--play-summary", "on", "--mute-unfocused", "off"]
        # The trace buffers allocate before guest_mem_init and can occupy
        # the fixed 0x08000000 mirror. The summary also records peak frame_ms.
        if r.console != "Dreamcast" or not json.loads(
                (driver.root / "port/game.json").read_text(encoding="utf-8")).get("extra_ram"):
            args += ["--play-frames", seat / "frames.csv"]
    if r.console == "Xbox":
        args += ["--iso", driver.disc, "--no-window", "--xbox-display-audit",
                 "--xbox-deterministic", int(not perf), "--shot-frames", r.shot]
        if offline:
            args += ["--stop-at", r.stop]
        else:
            args += ["--xbox-net-frames", r.stop, "--xbox-net-jitter", "2"]
            args += ["--xbox-net-join", "127.0.0.1:" + port] if guest else ["--xbox-net-host", port]
    else:
        args += ["--disc", driver.disc, "--headless", "--stop-at", r.stop + r.grace]
        if perf and (driver.game in ROOM_SCENES or driver.game == "speeddevils"):
            # The native presenter holds frames during synchronous dumps.
            # This route already captures the exact vblank via the scene API.
            thread = "on" if driver.game == "speeddevils" else "room"
            args += ["--present", "interp", "--interp-scene", "only", "--present-thread", thread, "--vsync", "off"]
            if driver.game == "spawn":
                # The hidden card check holds the display for 94 network ticks.
                args += ["--loading-splash", "off", "--card-screens", "show"]
        else:
            args += ["--present", "tick", "--dump-dir", seat, "--dump-frames", r.shot]
        # With 3-4 Saturn peers an unpaced host can outrun a joining
        # client's replay indefinitely. Pace the deterministic net timeline.
        paced = perf or (r.console == "Saturn" and count > 2) or (r.campaign and not offline)
        if not perf:
            args += ["--audio", "off"]
        if not paced:
            args += ["--fixed-clock", "1"]
        if r.console == "Saturn":
            if driver.game == "robopit":
                args += ["--image", driver.exe.parent / "image.bin"]
            if driver.game == "saturnbomberman":
                args += ["--image", driver.root / ".work/join4/verified/image.bin"]
            if driver.game == "blastchamber":
                args += ["--entry-sr", "0", "--cd-fast-loads", "off"]
            args += ["--save", seat / "save.bin", "--game-log", "on", "--fallback", "on", "--dump-ram", "on"]
            if not offline:
                args += ["--net-players", count, "--net-pace", "on" if paced else "off",
                         "--net-delay", "5" if count > 2 else "3", "--net-hash-every", "1"]
                args += ["--net-join", "127.0.0.1:" + port] if guest else ["--net-host", port, "--net-wait", "on"]
        else:
            args += ["--vmu-screen", "off"]
            if r.campaign:
                args += ["--vsync", "off", "--rewind", "on", "--game-log", "on",
                         "--coop-probe", "1", "--start-scene", "1,7"]
                if offline:
                    args += ["--addon", "tc_coop"]
                else:
                    args += ["--net-port", port, "--net-wait", 1, "--tc-fast-lobby", 1]
                return list(map(str, args))
            if driver.game == "soulcalibur":
                args += ["--vmu", "off"]
            if not offline:
                args += ["--net-port", port]
                args += ["--net", "127.0.0.1"] if guest else ["--net", "host", "--net-wait", count - 1]
            if r.scene and not offline:
                args += ["--scene-state", "off", "--scene-dir", seat / "scene", "--scene-dump-at", r.shot]
    return list(map(str, args))


def free_port():
    for _ in range(20):
        with socket.socket(type=socket.SOCK_DGRAM) as sock, socket.socket(type=socket.SOCK_DGRAM) as other:
            sock.bind(("", 0))
            port = sock.getsockname()[1]
            if port < 65535:
                try:
                    other.bind(("", port + 1))
                    return str(port)
                except OSError:
                    continue
    raise OSError("no free UDP port pair")


def championship(driver):
    # Speed Devils VS supplies the own-screen proof. Only Championship
    # writes the shared garage checkpoint, so it needs its own room.
    return replace(driver, route=replace(driver.route, stop=2700, shot=1100, grace=40, scene=False))


def toy_campaign(driver):
    return replace(driver, route=replace(driver.route, stop=10800, grace=0, shot=2600, scene=False,
                                         seed="", addons=("online_ui", "tc_bonus_levels"), campaign=True))


def play(driver, seats, perf=False, pads=None, start_at=None):
    if driver.game == "toohuman":
        replay = runpy.run_path(str(driver.root / driver.route.script))["replay"]
        return replay(driver.exe, seats, "host-start" if start_at else "loss", start_at)
    port = free_port()
    pads = pads or inputs(driver, len(seats))
    commands = [command(driver, seat, i, port, pad, len(seats), perf)
                for i, (seat, pad) in enumerate(zip(seats, pads, strict=True))]
    return launch(driver, seats, commands)


def offline_load(driver, guest, folder):
    folder.mkdir()
    args = command(driver, folder, 0, None, solo_input(driver), offline_saves=guest / "saves")
    return launch(driver, [folder], [args])[0]


def launch(driver, seats, commands):
    processes = []
    try:
        for seat, args in zip(seats, commands):
            (seat / "command.json").write_text(json.dumps(args, indent=2), encoding="utf-8")
            env = dict(os.environ, PHANGRADE_LOBBY_URL="off", SDL_AUDIO_DRIVER="dummy",
                       TEMP=str(seat), TMP=str(seat))
            if driver.game == "hydrothunder":
                env["HYDRO_CLOCK"] = "1"
            if driver.game == "soulcalibur" and "--play-summary" in args:
                env["SC_QA_TIMING"] = "1"
            with (seat / "stdout.log").open("wb") as log:
                processes.append(subprocess.Popen(args, cwd=seat, env=env, stdout=log, stderr=subprocess.STDOUT,
                                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)))
            if len(processes) == 1 and len(seats) > 1:
                if driver.route.console == "Dreamcast":
                    until = time.monotonic() + 30
                    log = seat / "run.log"
                    ready = b"Online: hosting room, mode 2" if driver.route.campaign else b"hosting, UDP port"
                    while not log.exists() or ready not in log.read_bytes():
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
    elif driver.game in ("vigilante8", "hydrothunder", "speeddevils"):
        name = {"vigilante8": "v8-garage", "hydrothunder": "hydro-coop",
                "speeddevils": "speeddevils-coop"}[driver.game]
        paths = [seat / "saves" / (name + ".netplay") for seat in seats]
        original = None
    elif driver.route.console == "Dreamcast":
        paths = [seat / "saves/vmu_save_A1.bin" for seat in seats]
        original = driver.root / driver.route.seed if driver.route.seed else None
    else:
        # Robo Pit VS only reads a host seed. Deathrow Single Match has no
        # Conquest export and Phantom VS has no campaign save mandate.
        return None
    written = [p if p.is_file() and (original is None or p.read_bytes() != original.read_bytes())
               else None for p in paths]
    return written if any(written) or driver.game == "mechassault" else None
