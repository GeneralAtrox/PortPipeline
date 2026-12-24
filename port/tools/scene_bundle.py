"""One scene dump bundle (port/base/scene_bundle.h: the .zip Copy agent prompt makes): what it says, or its files ready to replay here.

    py -3.12 port/tools/scene_bundle.py inspect <bundle.zip> [--json]
    py -3.12 port/tools/scene_bundle.py unpack <bundle.zip> --out <folder> [--exe <port.exe>] [--disc <game media>]

inspect prints the manifest (what was captured, what is missing and why), the flags, the worst ticks and draws with their causes, the sound
gaps and the log's warnings. unpack puts the files in a folder and prints the commands that reach the frame, with this PC's exe and game
media in place of the ones the dump was made with; they are kept in replay_commands.txt there too.
A bundle can come from anywhere: names that would leave the folder are refused, and nothing in it is ever run.

Nearest existing: frame_capture_view.py - reads the bundle's frame/ only, draw by draw.
"""
import argparse
import json
import pathlib
import re
import sys
import zipfile

ENTRY_MAX = 256 << 20   # one entry unpacked; the port writes none near it
TOTAL_MAX = 1 << 30
MEDIA = ("--disc", "--rom", "--iso", "--root", "--image")   # the game media: the first of these a command has (a Saturn's --image is its code)
ARG = re.compile(r'"[^"]*"|\S+')


class BundleError(Exception):
    pass


def open_bundle(path):
    """The open archive, its names and sizes checked"""
    try:
        z = zipfile.ZipFile(path)
    except (OSError, zipfile.BadZipFile) as e:
        raise BundleError(f"{path}: not a readable bundle ({e})") from None
    total = 0
    for i in z.infolist():
        parts = i.filename.replace("\\", "/").split("/")
        if i.filename.startswith(("/", "\\")) or ".." in parts or ":" in i.filename:
            raise BundleError(f"{path}: refused, an entry leaves the folder: {i.filename!r}")
        total += i.file_size
        if i.file_size > ENTRY_MAX or total > TOTAL_MAX:
            raise BundleError(f"{path}: refused, too large unpacked: {i.filename!r}")
    return z


def text(z, name):
    try:
        return z.read(name).decode("utf-8", errors="replace")
    except KeyError:
        return ""


def doc(z, name):
    try:
        return json.loads(text(z, name) or "{}")
    except ValueError:
        return {"unreadable": name}


def find(node, key):
    """The first value under key, at any depth"""
    if isinstance(node, dict):
        if key in node:
            return node[key]
        node = list(node.values())
    if isinstance(node, list):
        for n in node:
            got = find(n, key)
            if got is not None:
                return got
    return None


def summary(z):
    cap, man = doc(z, "capture.json"), doc(z, "manifest.json")
    return {"manifest": {k: v for k, v in man.items() if k != "files"}, "files": man.get("files", []), "anomalies": find(cap, "anomalies") or [],
            "hitches": doc(z, "perf/hitches.json"), "sound": doc(z, "audio/audio_diag.json"), "build": doc(z, "config/build.json"),
            "log_warnings": find(cap, "log_warnings") or [], "crash": find(cap, "last_crash"), "scene": cap.get("scene", {})}


def hitch_line(h):
    parts = sorted(h.get("parts_ms", {}).items(), key=lambda p: -p[1])
    line = f"  {h.get('kind', '?'):4} vblank {h.get('vblank')}, {h.get('wall_s', 0):.1f} s in: {h.get('total_ms', 0):.1f} ms, "
    line += "; ".join(f"{k} {v:.1f}" for k, v in parts[:5])
    line += f"; waited {h.get('wait_ms', 0):.1f}" + (", LOADING" if h.get("loading_window") else "")
    return line + "".join(f", {h[k]} {name}" for k, name in (("disc_bytes", "bytes read"), ("shaders", "shaders"), ("tex_uploads", "textures"))
                          if h.get(k))


def print_hitches(h):
    if not h.get("measured"):
        print("\nlong ticks: not measured (a check run keeps no play times; --play-summary on forces them)")
        return
    print(f"\nlong ticks and draws, {h.get('threshold_ms')} ms and over: {h.get('hitches_seen')} in the run")
    print("  how late (ms: count): " + ", ".join(f"{k}: {v}" for k, v in h.get("late_histogram", {}).items() if v))
    print("  run's time by cause (ms): " + ", ".join(f"{k} {v:.0f}" for k, v in h.get("bucket_totals_ms", {}).items() if v))
    for name in ("worst_ticks", "worst_draws"):
        rows = h.get(name, [])
        if rows:
            print(f" {name.replace('_', ' ')}:")
            print("\n".join(hitch_line(r) for r in rows[:5]))


def print_sound(s):
    print(f"\nsound: {s.get('capture_source', 'none')}, {s.get('capture_seconds', 0)} s kept, rms {s.get('rms', 0):.4f}, peak "
          f"{s.get('peak', 0):.4f}, {s.get('total_underrun_gaps', 0)} gaps" + (", MUTED by the player" if s.get("user_muted") else ""))
    for g in s.get("underruns", [])[-8:]:
        print(f"  gap of {g.get('gap_ms')} ms at vblank {g.get('vblank')}, {g.get('wall_ms', 0) / 1000:.1f} s in (stream {g.get('stream')})")


def inspect(path, as_json=False):
    with open_bundle(path) as z:
        s = summary(z)
        bad = z.testzip()
    if as_json:
        print(json.dumps(s, indent=1))
        return 1 if bad else 0
    m, b = s["manifest"], s["build"]
    print(f"{m.get('game_title')} ({m.get('console')}), {m.get('bundle_kind')}, build {m.get('version')}, {m.get('created_utc')}")
    print(f"vblank {m.get('vblank')}, frame {m.get('frame')}; {b.get('os')}, {b.get('cpu')}, {b.get('gpu')}, output {b.get('output')}")
    print("archive: " + (f"DAMAGED at {bad}" if bad else "whole"))
    print("held: " + ", ".join(f"{k} {v}" for k, v in m.get("capabilities", {}).items() if v != "not_applicable"))
    for key, word in (("omissions", "missing"), ("truncations", "cut")):
        for o in m.get(key, []):
            print(f"  {word}: {o.get('path')}: {o.get('why') or o.get('rule')}")
    print("flags: " + (", ".join(map(str, s["anomalies"])) or "none"))
    if s["crash"]:
        print("last crash: " + json.dumps(s["crash"])[:600])
    print_hitches(s["hitches"])
    print_sound(s["sound"])
    warn = s["log_warnings"]
    print(f"\nlog warnings: {len(warn)}")
    print("\n".join("  " + str(w)[:220] for w in warn[-12:]))
    print("\nfiles:")
    for f in s["files"]:
        print(f"  {f.get('bytes', 0):>10} {f.get('path')}")
    return 1 if bad else 0


def command(line, old, folder, exe, disc):
    """One of the dump's commands with this PC's paths in, and what in it is still the reporter's"""
    args, notes = ARG.findall(line.replace("<BUNDLE>", str(folder))), []
    if exe:
        args[0] = f'"{exe}"'
    elif args[0].strip('"') == old:
        notes.append("the exe is the reporter's: give --exe")
    media = next((m for m in MEDIA if m in args), "")
    for i in range(1, len(args)):
        opt, value = args[i - 1], args[i].strip('"')
        if opt == media and disc:
            args[i] = f'"{disc}"'
        elif opt == media:
            notes.append("the game media is the reporter's: give --disc")
        elif opt == "--image" and not pathlib.Path(value).exists():
            notes.append("--image is the reporter's: the image.bin beside this PC's exe")
        elif opt == "--state-load":
            args[i] = f'"1:{folder / "state" / "capture.state"}"'
        elif opt == "--replay":
            args[i] = f'"{folder / "input" / "session.ptrec"}"'
        elif opt in ("--scene-dir", "--dump-dir"):
            args[i] = f'"{folder / "replay"}"'
        elif opt == "--log":
            args[i] = f'"{folder / "replay" / pathlib.PureWindowsPath(value).name}"'
    return " ".join(args), "; ".join(notes)


def unpack(path, out, exe=None, disc=None, only=None):
    """Extract (only: just these entries) into out; [(command, what is still the reporter's)] for what the bundle holds"""
    out = pathlib.Path(out).resolve()
    with open_bundle(path) as z:
        cap = doc(z, "capture.json")
        for i in z.infolist():
            if i.is_dir() or (only and i.filename not in only):
                continue
            to = out / i.filename
            to.parent.mkdir(parents=True, exist_ok=True)
            to.write_bytes(z.read(i))
    (out / "replay").mkdir(parents=True, exist_ok=True)
    exe, disc = (str(pathlib.Path(p).resolve()) if p else None for p in (exe, disc))
    old, cmds = (cap.get("build") or {}).get("exe", ""), []
    for opt, entry in (("--state-load", "state/capture.state"), ("--replay", "input/session.ptrec")):
        if (out / entry).exists():
            cmds += [command(c, old, out, exe, disc) for c in cap.get("how_to_reach", []) if f" {opt} " in c]
    (out / "replay_commands.txt").write_text("\n".join(c for c, _ in cmds) + "\n", encoding="utf-8")
    return cmds


def print_commands(cmds):
    if not cmds:
        print("no state and no recording in this bundle: reach the scene by playing")
    for line, note in cmds:
        print(("load the state:" if " --state-load " in line else "replay from boot:") + (f"   ({note})" if note else ""))
        print("  " + line)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="do", required=True)
    p = sub.add_parser("inspect", help="what the bundle says")
    p.add_argument("bundle")
    p.add_argument("--json", action="store_true")
    p = sub.add_parser("unpack", help="its files in a folder, and the commands that reach the frame here")
    p.add_argument("bundle")
    p.add_argument("--out", required=True)
    p.add_argument("--exe", help="this PC's port.exe")
    p.add_argument("--disc", help="this PC's game media")
    a = ap.parse_args(argv)
    try:
        if a.do == "inspect":
            return inspect(a.bundle, a.json)
        print_commands(unpack(a.bundle, a.out, a.exe, a.disc))
        print(f"unpacked to {pathlib.Path(a.out).resolve()}")
        return 0
    except BundleError as e:
        print(e)
        return 2


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="replace")
    sys.exit(main())
