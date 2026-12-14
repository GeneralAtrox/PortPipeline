"""Run a test-instrumented Xbox 360 title twice with isolated data and saves.

Nearest existing: gen_xbox.py run boots one build without a room or an
existing offline save. See ../NETPLAY.md for the test link recipe.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import time


def fixture(directory):
    package = directory / "save" / "offline-fixture"
    package.mkdir(parents=True)
    record = bytearray(0x134)
    record[3] = record[7] = 1
    record[0x108:0x118] = b"offline-fixture\0"
    (package / "_xcontent").write_bytes(record)
    (package / "slot.bin").write_bytes(bytes(range(256)) * 16)
    return package


def hashes(package):
    return {f.name: hashlib.sha256(f.read_bytes()).digest() for f in package.iterdir() if f.is_file()}


def start(args, directory, role, frames):
    package = fixture(directory)
    original = hashes(package)
    (directory / "data").mkdir()
    env = dict(os.environ, XB_NETPLAY="1", XB_NET_TEST_ROLE=role,
               XB_SAVE_DIR=str(package.parent), XB_GAME_DIR=str(args.game_dir.resolve()),
               XB_WAV=str(directory / "sound.wav"), SDL_AUDIO_DRIVER="dummy",
               TEMP=str(directory), TMP=str(directory))
    log = directory / "run.log"
    cmd = [args.exe.resolve(), "--headless", "--no-dialog", "--live-input", "off",
           "--record", "off", "--present", "tick", "--size", "640x480",
           "--data-directory", directory / "data", "--log", log,
           "--stop-at", str(frames), "--seconds", "100",
           "--image", args.image.resolve(), "--entry", args.entry]
    with (directory / "output.txt").open("wb") as output:
        proc = subprocess.Popen(cmd, cwd=directory, env=env, stdout=output,
                                stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
    return proc, log, package, original


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "image", "game-dir"):
        ap.add_argument("--" + name, type=Path, required=True)
    ap.add_argument("--entry", required=True)
    ap.add_argument("--scratch", type=Path, required=True)
    args = ap.parse_args()
    root = Path(tempfile.mkdtemp(dir=args.scratch.resolve(), prefix="xb-net-"))
    print(root, flush=True)
    runs = {}
    try:
        runs["host"] = start(args, root / "host", "host", 390)
        time.sleep(1.3)
        runs["guest"] = start(args, root / "guest", "guest", 205)
        for role in ("guest", "host"):
            proc, log, package, original = runs[role]
            result = proc.wait(timeout=110)
            lines = log.read_text(errors="replace")
            for line in lines.splitlines():
                if line.startswith(("NETTEST", "XNet:", "XSession:", "EXIT:", "STOP ")):
                    print(role, line)
            required = ["XNet: startup", "NETTEST PASS dual", "NETTEST PASS VDP",
                        "NETTEST PASS opened existing", "NETTEST PASS v2 routed",
                        "--stop-at reached"]
            if role == "host":
                required.extend(["NETTEST PASS host creation", "advertising LAN room"])
            else:
                required.extend(["NETTEST PASS LAN search", "NETTEST PASS v2 invite"])
            missing = [s for s in required if s not in lines]
            if result or missing or "NETTEST FAIL" in lines or original != hashes(package):
                raise SystemExit(f"{role} failed ({result}), missing {missing}, see {log}")
            print(role, "offline package hashes unchanged")
    finally:
        for proc, *_ in runs.values():
            if proc.poll() is None:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    main()
