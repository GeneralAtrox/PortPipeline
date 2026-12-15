"""Gate 5C: run a scene's route against missing, filled, truncated, corrupted and valid save files.

Every case must exit cleanly, keep drawing, leave the save files whole and write nothing outside
--save-dir. Contents are seeded from the scene's name (DP_QA_FUZZ_SEED shifts them all), so a
failure repeats exactly. An AddressSanitizer build, where there is one, runs the cases.

Nearest existing: tools/qa_gates.py - replays each scene over the player's own clean state; it
never hands the port a bad save.
"""
import hashlib
import os
import random
import re
import shutil

from tools.sync_installed_games import GAMES

PRODUCED = {"command.json", "stdout.log", "run.log", "run.log.touched", "resources.json", "mix.wav", "mix.pcm"}


def declared(r):
    """{file name: size} for the scene's save files, where they are known before any run."""
    saves = r.scene.get("saves", r.game.get("saves"))
    if saves or r.console != "n64":
        return dict(saves or {})
    header = r.paths["exe"].parent / "cart.h"
    if not header.is_file():
        return {}
    cart = dict(re.findall(r"#define (CART_\w+) (\d+)u?\b", header.read_text(encoding="utf-8")))
    files = {}
    storage = int(cart.get("CART_STORAGE", 0))
    if storage:
        files["n64.sra" if storage == 32768 else "n64.fla"] = storage
    if int(cart.get("CART_EEPROM", 0)):
        files["n64.eep"] = int(cart["CART_EEPROM"])
    if int(cart.get("CART_PAK", 0)):
        files["n64.mpk"] = 4*32768
    return files


def seeded(r, case, name):
    text = f"{os.getenv('DP_QA_FUZZ_SEED', '0')}/{r.game['game']}/{r.scene['id']}/{case}/{name}"
    return int.from_bytes(hashlib.sha256(text.encode()).digest()[:4], "big")


def contents(r, case, name, size, valid):
    rng = random.Random(seeded(r, case, name))
    if case == "zeros":
        return bytes(size)
    if case == "ones":
        return b"\xff"*size
    if case == "empty":
        return b""
    if case == "truncated":
        return (valid or rng.randbytes(size))[:size//2]
    if case == "random":
        return rng.randbytes(size)
    data = bytearray(valid or bytes(size))
    if case == "bitflip":
        # A few dozen flips: enough to break checksums while most of the structure still parses.
        for _ in range(64):
            data[rng.randrange(len(data))] ^= 1 << rng.randrange(8)
    return bytes(data)


def files(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def one(r, case, given, asan):
    """Run one case over the given {name: bytes}. Returns (metrics, issues, save files after)."""
    name = f"fuzz/{case}"
    saves = r.out / name / "saves"
    if case != "missing":
        saves.mkdir(parents=True)
        for file, data in given.items():
            (saves/file).parent.mkdir(parents=True, exist_ok=True)
            (saves/file).write_bytes(data)
    issues, metrics = [], {}
    try:
        r.run(name, save_dir=saves, asan=asan)
    except Exception as exc:
        issues.append(str(exc).split(", see ")[0])
    folder = r.out / name
    output = (folder/"stdout.log").read_text(errors="replace") if (folder/"stdout.log").is_file() else ""
    log = r.log(name) if (folder/"run.log").is_file() else ""
    if "AddressSanitizer" in output:
        found = re.search(r"AddressSanitizer: ([\w-]+)", output)
        issues.append("AddressSanitizer " + (found[1] if found else "report"))
    final = re.findall(r"\bVI=(\d+) gfx=(\d+).*?fallback=(\d+)", log)
    if final:
        metrics["gfx"], metrics["fallback"] = int(final[-1][1]), int(final[-1][2])
    metrics["loaded"] = len(re.findall(r"^Loaded \d+", output, re.M))
    stray = [p for p in files(folder) if p not in PRODUCED
             and p.split("/")[0] not in ("saves", "shots", "logs", "states", "temp")]
    if stray:
        issues.append(f"wrote outside --save-dir: {', '.join(stray[:4])}")
    return metrics, issues, files(saves) if saves.is_dir() else {}


def gate(r, verdict):
    asan = "asan" in r.paths
    timeout, r.timeout = r.timeout, r.timeout*(4 if asan else 1)
    try:
        return cases(r, verdict, asan)
    finally:
        r.timeout = timeout


def cases(r, verdict, asan):
    sizes = declared(r)
    metrics = dict(asan=asan, cases={})
    issues, missing = [], []

    def run(case, given):
        m, found, after = one(r, case, given, asan)
        metrics["cases"][case] = m
        issues.extend(f"{case}: {text}" for text in found)
        if case != "missing":
            baseline = metrics["cases"]["missing"].get("gfx")
            if baseline and m.get("gfx", baseline) < baseline//2:
                issues.append(f"{case}: rendering stalled ({m['gfx']} of {baseline} lists)")
        for file, data in after.items():
            if file.endswith(".tmp"):
                issues.append(f"{case}: left {file} behind")
            elif file in sizes and len(data) not in (sizes[file], len(given.get(file, b""))):
                issues.append(f"{case}: {file} is now {len(data)} bytes, not {sizes[file]}")
        return m, after

    _, made = run("missing", {})
    for file, data in made.items():
        if not file.endswith(".tmp"):
            sizes.setdefault(file, len(data))
    if not sizes:
        return verdict(metrics, issues, ["the route writes no save file; declare the scene's saves"])
    fixture = r.scene.get("save_fixture")
    valid = {file: data for file, data in made.items() if len(data) == sizes.get(file) and any(data)}
    if not valid and fixture:
        folder = GAMES / fixture  # relative to the games folder
        valid = {f: (folder/f).read_bytes() for f in sizes
                 if (folder/f).is_file() and (folder/f).stat().st_size == sizes[f]}
    metrics["sizes"] = sizes
    metrics["seed"] = os.getenv("DP_QA_FUZZ_SEED", "0")
    for case in ("zeros", "ones", "empty", "truncated", "random", "bitflip"):
        given = {f: contents(r, case, f, n, valid.get(f)) for f, n in sizes.items()}
        run(case, given)
    if not valid:
        missing.append("no valid save to reload: the route writes none and the scene names no save_fixture")
    else:
        m, after = run("reload", valid)
        # The N64 port logs a line for a loaded cartridge save or EEPROM, none for a Controller Pak.
        if r.console == "n64" and m["loaded"] < sum(not f.endswith(".mpk") for f in valid):
            issues.append("reload: a valid save was not read")
        for file, data in valid.items():
            if file not in after or (any(data) and not any(after[file])):
                issues.append(f"reload: {file} was lost")
    return verdict(metrics, issues, missing)
