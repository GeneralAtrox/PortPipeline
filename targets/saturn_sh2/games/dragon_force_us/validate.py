"""Verify Dragon Force US battle setup using the disc overlay and paired native runs.

Nearest existing: gfx_oracle.py checks image fidelity. This checks a one-byte
intervention, the independent SH-2 consumer fields and the corresponding HUD.
Run with the extracted GAME/DF.BIN and the folder containing control, placebo
and one run per key in design_map.json. See the replay recipe in that file.
"""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def word(data, address):
    a = int(address, 16)
    if 0x00200000 <= a < 0x00300000:
        offset = a - 0x00200000
    elif 0x06000000 <= a < 0x06100000:
        offset = a - 0x06000000 + 0x100000
    else:
        raise ValueError(f"outside work RAM {address}")
    require(a % 2 == 0, f"unaligned word {address}")
    return int.from_bytes(data[offset:offset + 2], "big")


def snapshot(folder, vb):
    data = (folder / f"ram_{vb:06}.bin").read_bytes()
    require(len(data) == 0x200000, f"bad dump {folder} at {vb}")
    return data


def screen(folder, vb):
    with Image.open(folder / f"frame_{vb:06}.png") as im:
        require(im.size == (320, 240), f"wrong viewport {folder}")
        return im.convert("RGB")


def verify(folder, overlay, design, combat=False):
    disc = overlay.read_bytes()
    require(digest(disc) == design["sha256"], "unexpected battle overlay")
    control = folder / "control"
    original = snapshot(control, 9030)
    initial = snapshot(control, 9031)
    before = screen(control, 9300)
    require(digest(before.tobytes()) == design["control_rgb_sha256"], "unexpected HUD")
    keys = design["balance"]
    baseline = {row["source"]: row["before"] for row in keys}
    require(len(baseline) == len(keys) == 5, "expected five distinct source words")
    cases = [("control", None), ("placebo", None)] + [(r["key"], r) for r in keys]
    stop = 13001 if combat else 9701
    for key, change in cases:
        case = folder / key
        log = (case / "port.log").read_text(errors="replace")
        require(log.count("scene: --poke-ram") == int(key != "control"), f"{key} wrong write count")
        for token in ("stubs hit: 0 ", f"exit: --stop-at reached (0) after {stop} vertical blanks",
                      "fallbacks: 0 address(es), 0 entries, 0 instructions interpreted, 0 fault(s), 0 return(s)"):
            require(token in log, f"{key} missing {token}")
        require(snapshot(case, 9030) == original, f"{key} diverged before intervention")
        expected = dict(baseline)
        first = bytearray(initial)
        if change:
            require(0x00200000 <= int(change["source"], 16) < 0x00300000, f"{key} expected low RAM")
            address = int(change["source"], 16) + 1
            value = change["after"]
            first[address - 0x00200000] = value
            expected[change["source"]] = value
            require(f"--poke-ram {address:x}={value} from vertical blank 9030" in log, f"{key} missing intervention")
        elif key == "placebo":
            require("--poke-ram 20f249=30 from vertical blank 9030" in log, "missing neutral write")
        else:
            require("--poke-ram" not in log, "control was modified")
        require(snapshot(case, 9031) == first, f"{key} unexpected byte changes")
        for address, value in baseline.items():
            require(word(original, address) == value, f"{key} wrong initial {address}")
            require(word(first, address) == expected[address], f"{key} wrong treatment {address}")
        for vb in (9300, 9500, 9700):
            data = snapshot(case, vb)
            require(data[0x1123D4:0x11253C] == disc[0x23D4:0x253C], f"{key} wrong code at {vb}")
            if key == "placebo":
                require(data == snapshot(control, vb), f"neutral write changed RAM at {vb}")
            require([word(data, addr) for addr in ("060795d0", "060795d2")] == [56, 56],
                    f"{key} opposing thresholds changed")
            for row in keys:
                values = row["observed_after"] if row is change else row["observed_before"]
                actual = [word(data, a) for a in row["consumers"]]
                require(actual == values, f"{key} {vb} {row['key']} expected {values}, found {actual}")
        after = screen(case, 9300)
        diff = ImageChops.difference(before, after).getbbox()
        wanted = change["hud_rgb_sha256"] if change else design["control_rgb_sha256"]
        require(digest(after.tobytes()) == wanted, f"{key} wrong pixels")
        if change:
            require(change["before"] != change["after"], f"{key} has no intervention")
            require(change["observed_before"] != change["observed_after"], f"{key} no downstream effect")
            require(bool(diff) == (key != "wein_lead"), f"{key} unexpected HUD response")
            require((list(diff) if diff else None) == change["diff_xyxy"], f"{key} wrong changed region")
        if combat:
            orders = [f"input: scripted press 00000004 for player 1 at vertical blank {vb}"
                      for vb in range(9750, 12200, 120)]
            require([s for s in log.splitlines() if "scripted press" in s] == orders, f"{key} wrong orders")
            record = design["combat"]
            outcome = record["cases"][key]
            vb = record["vblank"]
            data = snapshot(case, vb)
            require([word(data, a) for a in record["addresses"]] == outcome["values"], f"{key} wrong result")
            require(digest(screen(case, vb).tobytes()) == outcome["rgb_sha256"], f"{key} wrong combat HUD")
            if key == "placebo":
                require(data == snapshot(control, vb), "neutral write changed combat RAM")
        print(key, "OK", diff)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("overlay", type=Path)
    parser.add_argument("runs", type=Path)
    parser.add_argument("--combat", type=Path, help="also verify the follow-up order sequence")
    args = parser.parse_args()
    design = json.loads(Path(__file__).with_name("design_map.json").read_text())
    verify(args.runs, args.overlay, design)
    if args.combat:
        verify(args.combat, args.overlay, design, combat=True)
