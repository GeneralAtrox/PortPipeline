"""Audit the local Phangrade library. Run in join4 with Python 3.12.

--register writes only the local Games/integrations.json overlay. --check never writes.
--stamp-current is an explicit assertion of build provenance, never an upgrade.
--sync builds stale and unstamped entries in staging, then replaces the installed files.
It also repairs missing or changed game-addons even when the executable is current.
The installed library and large generated translation workspaces are machine-local.

Nearest existing: port/tools/build.py - builds one Dreamcast game without auditing installed versions.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tempfile
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from core import toolcfg
from port.tools.build_steps import work_root

WORK = ROOT.parent
HOME = next((p for p in ROOT.parents if (p / "Integrations").is_dir() and (p / "Base").is_dir()),
            Path(os.getenv("PHANGRADE_HOME", ROOT.parent)))
GAMES, DIST = HOME / "Integrations", HOME / "Base/dist"
REGISTRY = DIST / "Games/integrations.json"
TARGETS = {"dreamcast": ("DreamCast", "dreamcast_sh4", "Dreamcast"), "saturn": ("SegaSaturn", "saturn_sh2", "Saturn"),
           "gamecube": ("GameCube", "gamecube_ppc", "GameCube"), "gba": ("GBA", "gba_arm7", "GBA"),
           "xbox": ("Xbox", "xbox_x86", "Xbox"), "xbox360": ("Xbox360", "xbox360_ppc", "Xbox 360"),
           "genesis": ("Megadrive", "genesis_m68k", "Mega Drive"), "arcade": ("Arcade", "", "Arcade")}
PINBALL = "Pokemon Pinball - Ruby _ Sapphire (Europe) (En,Fr,De,Es,It)"
SDL = GAMES / "GBA" / PINBALL / "port/vcpkg_installed/x64-windows"
REGIONS = ("Europe", "USA", "Japan")
JOBS = min(20, max(6, (os.cpu_count() or 8) - 4))
LIB = {}

def add(key, console, folder, exe, source="", title="", **options):
    directory, target, platform = TARGETS[console]
    root = GAMES / directory / folder
    name = title or folder
    LIB[key] = dict(key=key, root=root, exe=root / exe, source=root / source if source else "", target=target,
                    console=console, platform=platform, title=name, short="".join(c for c in name if c.isupper())[:4]
                    or name[:2], color=0x284158 + len(LIB) * 0x010202, **options)

for key, folder, title, disc in [
    ("toycommander", "ToyCommander", "", "Toy Commander/Toy Commander (Europe) (En,Fr,De,Es)"),
    ("soulcalibur", "SoulCalibur", "", "Soulcalibur (USA)/Soulcalibur (USA)"),
    ("powerstone2", "PowerStone2", "", "Power Stone 2 (Europe)/Power Stone 2 (Europe)/Power Stone 2 (Europe)"),
    ("spawn", "Spawn In the Demon's Hand", "", "Spawn - In the Demon's Hand (Europe)/Spawn - In the Demon's Hand (Europe)"),
    ("vigilante8", "Vigilante8", "Vigilante 8: 2nd Offense", "extracted/Vigilante 8 - 2nd Offense (Europe)/Vigilante 8 - 2nd Offense (Europe)"),
    ("dynamitecop", "DynamiteCop", "Dynamite Cop", "Dynamite Cop (Europe)"),
    ("sonicshuffle", "SoncShuffle", "Sonic Shuffle", "Sonic Shuffle (Europe) (En,Fr,De,Es)/Sonic Shuffle (Europe) (En,Fr,De,Es)"),
    ("hydrothunder", "HydroThunder", "Hydro Thunder", "Hydro Thunder (Europe)"),
    ("crazytaxi", "CrazyTaxi", "Crazy Taxi", "Crazy Taxi (USA) (En Ja)/Crazy Taxi (USA) (En,Ja)/Crazy Taxi (USA) (En,Ja)"),
    ("gigawing", "GigaWing", "Giga Wing", "GigaWing (Europe)"),
    ("mvc2", "MarvelVsCapcom2", "Marvel vs. Capcom 2", "Marvel vs. Capcom 2 - New Age of Heroes (Europe)/Marvel vs. Capcom 2 - New Age of Heroes (Europe)"),
    ("techromancer", "TechRomancer", "Tech Romancer", "extracted/Tech Romancer (Europe)/Tech Romancer (Europe)"),
    ("speeddevils", "Speed Devils", "", "Speed Devils (Europe) (En,Fr,De,Es,It)/Speed Devils (Europe) (En,Fr,De,Es,It)"),
    ("penpen", "PenPen", "Pen Pen TriIcelon", "PenPen (Europe) (En,Fr,De,Es,It,Nl)")]:
    dest = "join4" if key in ("powerstone2", "spawn", "vigilante8") else "onboard"
    exe = "../play/ToyCommander/port.exe" if key == "toycommander" else f"port/build/{dest}/port.exe"
    add(key, "dreamcast", folder, exe, (disc if "/" in disc else "/".join([disc]*3)) + ".cue", title)
    LIB[key]["exe"] = Path(os.path.abspath(LIB[key]["exe"]))

auto = ".work/auto/port/build"
add("saturnbomberman", "saturn", "SaturnBomberman", f"{auto}/interlaced/game.exe",
    "GameFiles/Saturn Bomberman (Europe)/Saturn Bomberman (Europe)/Saturn Bomberman (Europe).cue",
    image=f"{auto}/onboard/image.bin")
add("dragonforce", "saturn", "Dragon Force", f"{auto}/onboard_np/game.exe",
    ".work/auto/Dragon Force (USA).cue", image=f"{auto}/onboard_np/image.bin")
add("dragonforceeu", "saturn", "Dragon Force", "port/build/europe/game.exe",
    "GameFiles/Dragon Force (Europe)/Dragon Force (Europe)/Dragon Force (Europe).cue",
    "Dragon Force (Europe)", image="port/build/europe/image.bin")
rev = "Dragon Force II - Kami Sarishi Daichi ni (Japan) (Rev A)"
add("dragonforce2", "saturn", "Dragon Force 2", "port/build/overlays/game.exe", f"{rev}/{rev}/{rev}.cue", "Dragon Force II")
add("dragonforce2en", "saturn", "Dragon Force 2", "port/build/english/game.exe", "GameFiles/English/English.cue", "Dragon Force II (English)")
add("robopit", "saturn", "Robopit", "port/build/static/game.exe", "Robo Pit (Europe)/Robo Pit (Europe)/Robo Pit (Europe).cue",
    "Robo Pit", image="port/build/static/image.bin")
rev = "Blast Chamber (Europe) (En,Fr,De,Es,It)"
add("blastchamber", "saturn", "Blast Chamber", "port/build/static/game.exe", f"Game Files/Blast Chamber (Europe) Saturn/{rev}/{rev}.cue")

for key, folder, title, disc in [
    ("arcadia", "SkiesOfArcadia", "", "ISOs/Skies of Arcadia Legends.iso"),
    ("windwaker", "Legend of Zelda The - The Wind Waker", "The Wind Waker", "Legend of Zelda, The - The Wind Waker (Korea).ciso"),
    ("sa2b", "Sonic Adventure 2 - Battle", "Sonic Adventure 2 Battle", "Sonic Adventure 2 - Battle (Japan) (En,Ja,Fr,De,Es).ciso"),
    ("pso", "Phantasy Star Online Episode I II Plus", "Phantasy Star Online I & II Plus", ".work/disc/Phantasy Star Online Episode I & II Plus (Japan) (En,Ja,Fr,De,Es) (Rev 5).ciso"),
    ("tales", "Tales of Symphonia", "", "Tales of Symphonia (Japan) (Disc 1).ciso")]:
    add(key, "gamecube", folder, "port/build/gc_run.exe", disc, title)

for key, folder, disc in [("deathrow", "Deathrow", "Deathrow"), ("mechassault", "MechAssault", "MechAssault"),
                          ("phantom", "PhantomCrash", "Phantom Crash (Europe)"), ("nhlhitz", "NHL Hitz 2003", "NHL Hitz 2003 (Europe)")]:
    build = ".work/join4-xbp" if key == "mechassault" else "port/recomp"
    add(key, "xbox", folder, f"{build}/build/xbp_run.exe", disc+".xiso.iso")

for key, folder, title, entry in [("toohuman", "TooHuman", "Too Human", "82a46b18"), ("vivapinata", "VivaPinata", "Viva Piñata", "826b8b48"),
                                  ("fullauto", "FullAuto", "Full Auto", "82338758"), ("kameo", "Kameo", "Kameo", "8251f320"),
                                  ("soulcaliburiv", "SoulcaliburIV", "Soulcalibur IV", "823c2108")]:
    data = ".work/bringup/game-data" if key == "kameo" else "game/data"
    image = {"kameo": ".work/bringup/ws", "soulcaliburiv": "decomp"}.get(key, "game") + "/image.bin"
    add(key, "xbox360", folder, "xbox_run.exe", image, title, entry=entry, image=image, gameDir=data)
LIB["kameo"]["shaderDir"] = ".work/bringup/shader_capture"
add("sonic3", "genesis", "Sonic3", "Sonic3.exe", "roms/Europe.md")
for key, folder, title in [("firered", "Pokemon - FireRed Version (USA, Europe) (Rev 1)", "Pokémon FireRed"),
                           ("pinball", PINBALL, "Pokémon Pinball: Ruby & Sapphire"),
                           ("yugioh", "Yu-Gi-Oh! GX - Duel Academy (Europe)", "Yu-Gi-Oh! GX Duel Academy")]:
    add(key, "gba", folder, "port/gba_port.exe", folder.replace(" _ ", " & ")+".gba", title)
add("bonanza", "arcade", "BonanzaBros", "native/build/bbros_app.exe", "mpr-13189.3")
add("gainground", "arcade", "GainGround", "native/play/gain_ground_runtime.exe", "gground/epr-12187.ic2")
add("renegadeops", "xbox360", "RenegadeOps", "xbox_run.exe", ".work/ro/ws/image.bin", "Renegade Ops",
    entry="82160a00", image=".work/ro/ws/image.bin", gameDir=".work/ro/data", shaderDir=".work/ro/ws/shaders")
add("puzzlequest2", "xbox360", "PuzzleQuest2", "xbox_run.exe", ".work/pq2/ws/image.bin", "Puzzle Quest 2",
    entry="821c6d40", image=".work/pq2/ws/image.bin", gameDir=".work/pq2/data", shaderDir=".work/pq2/ws/shaders")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig")) if path.is_file() else {}


# Both builds failed bounded boot, also in ff5. Keep their recipes for repair.
HELD = {"crazytaxi", "mvc2"}
# The published NHL Hitz build is pinned. Keep its launcher registration intact.
PINNED = {"nhlhitz", "lodoss"}
# Lodoss is independently built and signed. The release installer owns its files.
lodoss = read(DIST / "Data/library.json").get("lodoss", {}).get("installedExecutable")
if lodoss:
    LIB["lodoss"] = dict(console="dreamcast", target="", exe=DIST/lodoss)


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf8", dir=path.parent, delete=False) as f:
        json.dump(data, f, indent=2, default=str)
        f.write("\n")
    os.replace(f.name, path)


def register(selected):
    saved = read(DIST / "Data/library.json")
    entries = read(REGISTRY)
    failed = False
    for key, game in selected.items():
        if key in PINNED or not game.get("root"):
            continue
        if key in HELD:
            entries.pop(key, None)
            continue
        row = game.copy()
        row.pop("key")
        for field in ("image", "gameDir", "shaderDir"):
            if field in row:
                row[field] = row["root"] / row[field]
        missing = [row[f] for f in ("exe", "source", "image", "gameDir") if row.get(f) and not row[f].exists()]
        if missing:
            failed = True
            print(key, "missing", *missing)
            continue
        previous = saved.get(key, {}).get("installedExecutable")
        if previous and (DIST / previous) != row["exe"]:
            row["replace"] = DIST / previous
        entries[key] = row
    write(REGISTRY, entries)
    print("Registered", len(entries), "local builds in", REGISTRY)
    return int(failed)


def git(*args):
    return sp.check_output(["git", *args], cwd=ROOT, text=True, timeout=10).strip()


INPUTS = read(ROOT / "tools/sync_inputs.json")


def target_paths(g):
    return INPUTS["targets"][g["target"]] + INPUTS["games"].get(g.get("key"), [])


def revisions(games, *, by_game=False):
    """The committed-sync wrapper looks up a single game by target. A batch needs per-game keys."""
    head = git("rev-parse", "HEAD")
    base = tuple(INPUTS["base"])
    groups = {g["key"] if by_game else g["target"]: tuple(target_paths(g)) for g in games if g["target"]}
    paths = {base, *groups.values()}
    with ThreadPoolExecutor(8) as pool:
        commits = dict(zip(paths, pool.map(lambda group: git("log", "-1", "--format=%H", head, "--", *group), paths)))
    for group, commit in commits.items():
        if not commit:
            raise ValueError("No commit for " + ", ".join(group))
    return {key: dict(join4_head=head, port_base_commit=commits[base], target_commit=commits[group])
            for key, group in groups.items()}


def files(g):
    yield g["exe"]
    if g["console"] == "genesis":
        for region in REGIONS:
            yield g["root"] / "runtime" / (region+"play.exe")


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def metadata(path):
    stat = path.stat()
    return [stat.st_size, stat.st_mtime_ns]


def stamp(g, rev):
    paths = list(files(g))
    if g["console"] == "genesis":
        manifest = read(g["root"] / "runtime/manifest.json")
        for region, path in zip(REGIONS, paths[1:]):
            if sha(path) != manifest["regions"][region]["exe_sha256"]:
                raise ValueError("Regional runtime does not match manifest")
    for parent in {p.parent for p in paths}:
        group = [p for p in paths if p.parent == parent]
        hashes = {p.name: sha(p) for p in group}
        utc = datetime.fromtimestamp(max(p.stat().st_mtime for p in group), timezone.utc)
        write(parent / "build_stamp.json", dict(**rev, exe_sha256=hashes[group[0].name], built_utc=utc.isoformat(),
              hashes=hashes, stats={p.name: metadata(p) for p in group}))


def status(g, rev, verify=False):
    for p in files(g):
        try:
            data = read(p.parent / "build_stamp.json")
            if not all(data.get(k) for k in (*rev, "exe_sha256", "built_utc")):
                return "UNSTAMPED"
            if any(data[k] != rev[k] for k in ("port_base_commit", "target_commit")):
                return "STALE"
            hashes = data.get("hashes", {})
            if hashes and data["exe_sha256"] not in hashes.values():
                return "STALE"
            if verify or data.get("stats", {}).get(p.name) != metadata(p):
                if sha(p) != data.get("hashes", {}).get(p.name, data["exe_sha256"]):
                    return "STALE"
        except (ValueError, AttributeError, TypeError):
            return "UNSTAMPED"
        except OSError:
            return "STALE"
    return "UP TO DATE"


def run(args, cwd, **env):
    sp.run(args, cwd=cwd, check=True, timeout=3600, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1", **env))


def msvc(out, lines, **env):
    cfg = toolcfg.load(ROOT)
    setup = sp.list2cmdline([str(Path(toolcfg.need(cfg, "vcvars"))), *toolcfg.vcvars_args(cfg)])
    script = out / "make.cmd"
    script.write_text(f'@echo off\ncall {setup} || exit /b 1\n' +
                      "".join(line+" || exit /b 1\n" for line in lines))
    run(["cmd", "/d", "/c", script.resolve()], out, **env)


def xbox360(key, out):
    if key == "renegadeops":
        return run([sys.executable, ROOT / "targets/xbox360_ppc/port/games/renegade_ops/rebuild.py", LIB[key]["root"]], out)
    if key == "puzzlequest2":
        return run([sys.executable, ROOT / "targets/xbox360_ppc/port/games/puzzle_quest_2/rebuild.py", LIB[key]["root"]], out)
    # Reuse the verified guest objects. Recompile the shared host and runtime from this checkout.
    tag = dict(toohuman="th", vivapinata="vp", kameo="k", fullauto="fa", soulcaliburiv="sc")[key]
    shared = work_root(ROOT / "port")
    src = shared / "ff5" / tag
    lines = (src / "link.rsp").read_text().splitlines()
    units = set()
    batches = ["strict"] if tag == "th" else ["O1", "O2"]
    # Local response files predate some shared runtime units. Preserve per-title
    # flags and optimisation groups, but compile and link the complete current host.
    base = ROOT / "port/base"
    runtime = ROOT / "targets/xbox360_ppc/port/runtime"
    sources = [*base.glob("*.c"), *base.glob("*.cpp"), *runtime.glob("*.c")]
    def options_for(path):
        # The saved commands name the live checkout. Compile committed sources in the mirror.
        text = path.read_text()
        for folder in ("port", "targets"):
            text = text.replace(str(shared.parent / folder) + "\\", str(ROOT / folder) + "\\")
        return text.splitlines()

    options = {b: options_for(src / (b+".rsp")) + [f"/I{out}"] for b in batches}
    sys.path.insert(0, str(ROOT / "targets/xbox360_ppc/tools"))
    import xex   # setup's retail key (x360_setup.c) beside the objects: build output, never committed
    if not xex.write_key_header(out / "xb_retail_key.h"):
        raise ValueError("No Xbox 360 retail key (config.local.json xex_retail_key): the build's setup could not read a disc")
    known = {Path(x) for opts in options.values() for x in opts if x.endswith((".c", ".cpp"))}
    for batch, opts in options.items():
        if batch == "O1":
            opts += [x for x in options_for(src.parent / "th/strict.rsp")
                     if x.endswith(("imgui_build.cpp", "tc_ppc.c"))]
        if batch == batches[0]:
            opts.extend(str(p) for p in sorted(sources) if p not in known)
        opts = [f"/MP{JOBS}" if re.fullmatch(r"/MP\d*", x) else x for x in opts]
        units.update(Path(x).stem+".obj" for x in opts if x.endswith((".c", ".cpp")))
        (out / (batch+".rsp")).write_text("\n".join(sp.list2cmdline([x]) if '"' not in x else x for x in opts))
    lines.extend(sorted(units - {Path(x).name for x in lines}))
    (out / "link.rsp").write_text("\n".join(Path(x).name if Path(x).name in units else x for x in lines))
    msvc(out, ["cl @"+b+".rsp" for b in batches] + ["link @link.rsp"])


def dragon_force_us_gen(base, out):
    # The expanded manifest keeps the ordinary chunks but replaces the DF.BIN overlay and dispatch table.
    expanded = WORK / "saturn-mednafen-oracle/expanded/df/gen"
    chunks = (expanded / "sat_chunks.txt").read_text().split()
    if not chunks:
        raise ValueError("Empty Dragon Force US overlay manifest")
    entries = ROOT / "targets/saturn_sh2/games/dragon_force_us/battle_entries.txt"
    table = (expanded / chunks[-1]).read_text()
    if set(entries.read_text().split()) - set(re.findall(r",sat_b_([0-9a-f]{8})_", table)):
        raise ValueError("Dragon Force US overlay is missing battle entries")
    out.mkdir(exist_ok=True)
    for name in ("sat_game.h", "sat_part_data.h", "scene_map.c", "sat_table.c", "txextra.c"):
        shutil.copy2(base / name, out / name)
    for name in ("sat_blocks_gen.h", "sat_chunks.txt"):
        shutil.copy2(expanded / name, out / name)
    # overlay_blocks.py appends a contiguous suffix. Never fill a gap in it with an obsolete chunk.
    source = base
    for name in chunks:
        if (expanded / name).is_file():
            source = expanded
        shutil.copy2(source / name, out / name)
    return out


def build_dragon_force(gen, exe, game_src):
    # build_saturn writes cl directly into a batch file. These builds exceed cmd.exe's 8191-character limit.
    def command(args):
        if args[0] != "cl":
            return sp.list2cmdline(args)
        rsp = exe.parent / "build_saturn.rsp"
        rsp.write_text(sp.list2cmdline(args[1:]), encoding="ascii")
        return sp.list2cmdline(["cl", "@" + str(rsp)])

    search_path = sys.path.copy()
    try:
        # Give this invocation its own module so other builds keep their normal subprocess behaviour.
        spec = importlib.util.spec_from_file_location("build_saturn", ROOT / "port/tools/build_saturn.py")
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        builder.subprocess = SimpleNamespace(run=sp.run, list2cmdline=command)
        code = builder.run(gen, exe, check=False, jobs=JOBS, game_src=game_src)
        if code:
            raise sp.CalledProcessError(code, "build_saturn.py")
    except SystemExit as e:
        raise ValueError(str(e)) from e
    finally:
        sys.path[:] = search_path


def build(key, g):
    console, root, exe = g["console"], g["root"], g["exe"]
    kit = ROOT / "targets" / g["target"]
    out = work_root(ROOT / "port") / "installed" / key
    out.mkdir(parents=True, exist_ok=True)
    py = [sys.executable, "-B"]
    if console == "xbox360":
        xbox360(key, out)
    elif console in ("xbox", "gamecube"):
        xbox = console == "xbox"
        game = exe.parents[1] if xbox else root / "port"
        src = exe.parent if xbox else WORK / "audio-stems" / dict(arcadia="sk", sa2b="sa", windwaker="ww", tales="tos", pso="pso")[key]
        for name in ("gen", "tx", "vcpkg_installed"):
            if not (out / name).exists():
                shutil.copytree(src / name, out / name)
        for name in ("port.json", "gc_variant.txt"):
            if (src / name).exists():
                shutil.copy2(src / name, out / name)
        tool = "gen_xbox_x86.py" if xbox else "gen_gc.py"
        run([*py, kit / "port/tools" / tool, "build", "--ws", src/"ws", "--out", out,
             "--game-dir", game, "--jobs", str(JOBS)], ROOT)
    elif console == "dreamcast":
        game = root / "port"
        if not (game / "game.json").is_file():
            raise ValueError(f"restore the game build workspace first: {game}")
        variant = dict(toycommander="tcstage", spawn="recovery1212", powerstone2="combined1212",
                       soulcalibur="recoveryclean").get(key, "onboard")
        gen = game / "build" / (variant+"_gen")
        if key != "vigilante8" and gen.is_dir():  # V8 regenerates its local game_tx bindings and SQ includes.
            staged = game / "build/sync_gen"
            if not staged.is_dir():
                shutil.copytree(gen, staged)
        # build.py regenerates stale sync_gen/tx wrappers whenever the translated C changes.
        run([*py, ROOT/"port/tools/build.py", "--game", game, "--build-dir", "sync",
             "--no-build-gc", "--jobs", str(JOBS), "--tx-objects", "--tx-slow-first"], ROOT)
        out = game / "build/sync"
    elif key == "robopit":
        run([*py, root/"port/build.py", "--out", out, "--exe", exe.name], ROOT, DP_ROOT=str(ROOT))
        return install_pairs(out, exe, "SDL3.dll", "image.bin")
    elif console == "saturn":
        gen = dict(saturnbomberman="saturn-100pct-all5/bm/off", dragonforce="saturn-audio-sweep/monarchs/off",
                   dragonforceeu="saturn-100pct-all5/eu-auto/off", dragonforce2="saturn-audio-sweep/kingdoms/off",
                   dragonforce2en="saturn-df2-english/release-off",
                   blastchamber="saturn-audio-sweep/chambers/off")[key]
        if key.startswith("dragonforce"):
            src = root / "port" / ("europe" if key == "dragonforceeu" else "game")
            generated = dragon_force_us_gen(WORK/gen, out/"gen") if key == "dragonforce" else WORK/gen
            build_dragon_force(generated, out/exe.name, src)
        else:
            extra = ["--game-src", root/".work/auto/game_src"] if key == "saturnbomberman" else []
            run([*py, ROOT/"port/tools/build_saturn.py", "--gen", WORK/gen, "--exe", out/exe.name,
                 "--jobs", str(JOBS), *extra], ROOT)
    elif console == "gba":
        run([*py, kit/"translator/gba_translate.py", g["source"], "--out", out/"arm.c", "--parts", "16",
             "--nativise", "off"], ROOT)
        run([*py, kit/"port/tools/gba_port_build.py", "--exe", out/exe.name, "--sdl", SDL,
             "--jobs", str(JOBS), *sorted(out.glob("arm_*.c"))], ROOT)
    elif console == "genesis":
        for region in REGIONS:
            shutil.copy2(WORK/"md-sonic3-wide-right-fix/combined.pcs", out/(region+".pcs"))
        cmd = [*py, kit/"build_host.py", "--sdl", SDL, "--title", "Sonic the Hedgehog 3", "--roms", root/"roms", *REGIONS]
        chips = kit/"audio/.local"
        msvc(out, [sp.list2cmdline(cmd)], CHIPS=str(chips), YM=str(chips/"ymfm/src"))
        # block_emit builds this lookup-table generator alongside the regional hosts.
        # It is a build tool, outside the manifest the runtime verifier enforces.
        (out / "clock_table.exe").unlink(missing_ok=True)
        run([*py, kit/"verify_installed.py", out, "--roms", root/"roms"], ROOT)
        return [(out/p.name, p) for p in [*list(files(g))[1:], root/"runtime/SDL3.dll", root/"runtime/manifest.json"]]
    return install_pairs(out, exe)


def install_pairs(out, exe, *extras):
    pairs = [(out/name, exe.parent/name) for name in (exe.name, *extras)]
    active, gc = out/"mod_obj/active.txt", out/"obj/gc_mod_config.h"
    if active.is_file() and active.read_text().strip() == "disabled":
        return pairs
    if gc.is_file() and "GC_LUA_MODS" not in gc.read_text():
        return pairs
    if (out/"mods/design_map.json").is_file():
        for name in ("design_map.json", "mod.lua", "reference/design_vanilla.lua"):
            pairs.append((out/"mods"/name, exe.parent/"mods"/name))
    return pairs


def install(pairs):
    backups = []
    try:
        for src, dest in pairs:
            dest.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as f:
                temp = Path(f.name)
            backup = dest.with_suffix(dest.suffix+".previous")
            try:
                shutil.copy2(src, temp)
                if sha(temp) != sha(src):
                    raise ValueError("Copy mismatch: "+str(src))
                existed = dest.exists()
                if existed:
                    # Never follow a stale backup link or overwrite the last copy in place.
                    backup.unlink(missing_ok=True)
                    shutil.copy2(dest, backup)
                os.replace(temp, dest)
                backups.append((backup if existed else None, dest))
            finally:
                temp.unlink(missing_ok=True)
    except Exception:
        for backup, dest in reversed(backups):
            if backup:
                os.replace(backup, dest)
            else:
                dest.unlink()
        raise
    # Every replacement succeeded. Only remove backups of these exact destinations.
    for _, dest in backups:
        dest.with_suffix(dest.suffix+".previous").unlink(missing_ok=True)


def sync_addons(key, game, *, deploy):
    """Merge shipped pack files only. Leave user packs, saves and settings alone."""
    source = game["root"] / "game-addons"
    if not source.is_dir():
        return True
    target = (DIST / "Games" / key / "userdata").resolve() / "game-addons"
    for path in source.rglob("*"):
        if not path.is_file():
            continue
        dest = target / path.relative_to(source)
        if not dest.resolve().is_relative_to(target):
            raise ValueError(f"add-on path leaves deployment directory: {dest}")
        digest = sha(path)
        if dest.is_file() and sha(dest) == digest:
            continue
        if not deploy:
            return False
        dest.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as f:
            temp = Path(f.name)
        try:
            shutil.copyfile(path, temp)
            if sha(temp) != digest:
                raise ValueError(f"Copy mismatch: {path}")
            os.replace(temp, dest)
        finally:
            temp.unlink(missing_ok=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    for mode in ("check", "stamp-current", "sync", "register"):
        action.add_argument("--"+mode, action="store_true")
    parser.add_argument("--verify", action="store_true", help="rehash even when size and mtime are unchanged")
    parser.add_argument("--game", action="append", choices=sorted(LIB))
    parser.add_argument("--console", choices=sorted(set(TARGETS) | {t[1] for t in TARGETS.values() if t[1]}))
    args = parser.parse_args()
    selected = {k: g for k, g in LIB.items() if (not args.game or k in args.game)
                and (not args.console or args.console in (g["console"], g["target"]))}
    if not selected:
        parser.error("No games match both filters")
    if args.register:
        return register(selected)
    if args.stamp_current and not (args.game or args.console):
        parser.error("Select the verified builds with --game or --console")
    revs = revisions(selected.values(), by_game=True)
    print(f"{'GAME':20} {'CONSOLE':12} STATUS")
    failed = False
    for key, g in selected.items():
        if not g["target"]:
            print(f"{key:20} {g['console']:12} independent (no pipeline target)")
            continue
        rev = revs[key]
        state = status(g, rev, args.verify)
        if key in HELD or key in PINNED:
            note = "boot failed, held" if key in HELD else "release held"
            print(f"{key:20} {g['console']:12} {state} ({note})")
            continue
        try:
            if args.stamp_current or (args.sync and state in ("STALE", "UNSTAMPED")):
                paths = [*INPUTS["base"], *target_paths(g), "tools/sync_inputs.json"]
                if git("status", "--porcelain", "--", *paths):
                    raise ValueError("uncommitted build inputs")
                if args.sync:
                    before = {p: metadata(p) for p in files(g) if p.exists()}
                    pairs = build(key, g)
                    if before != {p: metadata(p) for p in files(g) if p.exists()}:
                        raise ValueError("another installer changed this game during sync")
                    if git("rev-parse", "HEAD") != rev["join4_head"] or git("status", "--porcelain", "--", *paths):
                        raise ValueError("build inputs changed during sync")
                    install(pairs)
                stamp(g, rev)
                state = status(g, rev, True)
                failed |= state != "UP TO DATE"
            if state == "UP TO DATE" and not sync_addons(key, g, deploy=args.sync or args.stamp_current):
                state = "STALE (game-addons)"
            print(f"{key:20} {g['console']:12} {state}")
        except (OSError, ValueError, KeyError, RuntimeError, sp.SubprocessError) as e:
            print(f"{key:20} {g['console']:12} ERROR {e}")
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
