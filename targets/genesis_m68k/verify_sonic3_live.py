"""Replay the PAL playtest routes against a native retail control.

Nearest existing: verify_sonic3_wide.py consumes checkpoint captures, without
launching the player or exercising the save path and live aspect changes.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess

import numpy as np

from verify_sonic3_wide import require, Image, sheet

# Original inputs remain in the owner's scene dump archive. Fail closed
# on a replaced recording, wrong region or missing scene.
TAPES = {
    194114: (1514, "5e43197cd88343fa550b04f6b38ae3d0ab5eab62cd05a9902265d3a399d491e9"),
    194221: (4069, "38392efac403cb6d0e501ab5408a247983e3d4ab2adf33f175476be245cf4e6b"),
    194302: (6099, "2fdea577ce11a586f6bf07413413d6cf9773512889f4188133072de24cf88d9f"),
    194324: (7180, "65cb880d952f31cdb7cb8a6033f222c064b7e32a9e6122d170e80489356481c0"),
    194432: (10534, "9257559ffb86361f843a73af5e21bc50dd5dac4e405cfe848fde3a61df88b383"),
    204419: (17060, "b3652911e68022fffdcc779ae69504ee35308d8a85eb9cce777d595e49ee590b"),
    205058: (38091, "35d1771c071f7cd996d79c2b066e4f910732be6b7a2bd01fc1bd96b367b1e1b9"),
    205128: (39563, "54921b7e3f752063dff60c9247d79baef89d1e0c16aa241a51b1be9f038bf39c"),
    233650: (4402, "c29749440ee966a2207a4e3e01fe15ad517136155eb4b382521e3fb9695e92f5"),
}
SIZES = {320: "2560x1600", 384: "2560x1600", 424: "1920x1080", 560: "2520x1080"}
# Reviewed native RGB strips. Intro sides also match the original 384/424
# band-scroll fix. Pin the 560 outer edges beyond both narrower views.
EDGES = {
    384: ("58c55fd5c06c9cfd5e9b7c57db3cd71b49622157a38825643c9204d52ade4178",
          "ba1d89f8a05dee985221ee3a344fa4b1d6969669080056eab64c0d63ac348a9b"),
    424: ("c5e3c7a1696d0127952e3b017dfa90292fe82be3cc2e688b93df9d8f3eef4843",
          "d5e6c95b4ab99840a215385e34925dd8cae562da92dcf7ee119c85c1b9d2f976"),
    560: ("a8ee0130758b65c3108ef63e03f330fa0b0fbab1bd1af868e4f5c09c86427f5b",
          "13dbc467e109bb41988bd4815fd53f8642254d9104d21ba7e6f42f6ca7b8f79f"),
}
# Field-start camera limits in the saved PAL route coincide from 10158
# through 10955. Include both debounces, every wipe step and both endpoints.
LOCK, RELEASE = 10158, 10956
WIPE = [t for start in (LOCK, RELEASE) for t in range(start-1, start+28)]
SHOTS = {
    "flicky": range(2814, 2876),
    "233650": range(4350, 4431),
    "204419": [*range(16808, 16947), 17060],
    "205058": range(37600, 38092),
    "205128": range(39400, 39564),
    "194114": [1480, 1500, 1513, 1514, 1515, 1530, 1560],
    "194221": [2700, 3850, 3900, 3950, 4069],
    "fresh": [2700, 3850, 3900, 3910, 3920, 3930, 3940, 3950, 4069],
    "194302": [6098, 6099, 6100],
    "194324": [6802, 6875, 6896, 6927, 7179, 7180],
    "194432": sorted(WIPE + [2700, 4069, 6099, 7180, 9950, 9975, 10000, 10050,
                             10150, 10250, 10500, 10533, 10534, 10535, 10650, 10675,
                             10700, 10800, 10925, 10950, 11000, 11100]),
}


def cartridge():
    # Synthetic save with rings 1 and 3 visited, stage 2, five empty slots.
    slot = bytes.fromhex("000000000200000a") + bytes.fromhex("8000000000000000")*5 + b"BD"
    crc = 0
    for word in np.frombuffer(slot, ">u2"):
        crc ^= int(word)
        crc = (crc >> 1) ^ (0x8810 if crc & 1 else 0)
    save = bytearray([255])*512
    save[0xb4:0xe8] = save[0xfa:0x12e] = slot + crc.to_bytes(2, "big")
    return save


def play(exe, rom, tapes, out, key, width):
    folder = out / key / str(width)
    folder.mkdir(parents=True)
    save = folder / "genesis-cb054a19-c0.sav"
    save.write_bytes(cartridge())
    tape = tapes["flicky"] if key == "flicky" else tapes[194221 if key == "fresh" else int(key)]
    shots = SHOTS[key]
    cmd = [exe, "--no-dialog", "--headless", "--fixed-clock", "1", "--present", "tick",
           "--rom", rom, "--data-directory", folder, "--save-dir", folder,
           "--log", folder/"port.log", "--record", "off", "--seconds", "400",
           "--replay", tape, "--size", SIZES[width], "--aspect", "fit",
           "--stop-at", str(shots[-1]), "--check-fields", ",".join(map(str, shots)),
           "--temporary-save", str(int(key in ("fresh", "233650")))]
    cmd += ["--addons", "off"] if width == 320 else ["--addon", "sonic3_widescreen=on"]
    env = dict(os.environ)
    env.pop("GENESIS_SAVE_DIR", None)
    with (folder/"stdout.log").open("wb") as log:
        subprocess.run(cmd, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=300)
    if key in ("fresh", "233650"):
        require(save.read_bytes() == cartridge(), "temporary run changed cartridge save")
    for tick in shots:
        image = Image.open(str(folder/f"{tick}.bmp")).convert("RGB")
        image.save(str(folder/f"{tick}.png"))
    print(f"Captured {key} at {width}", flush=True)


def capture(exe, rom, dumps, out):
    require(sha256(rom.read_bytes()).hexdigest() ==
            "9a2a9a93cdb906628a9dafe6e0e16b2f5505498be12de46b43e69a60d291fc69", "PAL ROM")
    tapes = {}
    for key, (tick, digest) in TAPES.items():
        scene = dumps / f"20261212-{key}"
        tape = scene.with_suffix(".ptrec")
        require(sha256(tape.read_bytes()).hexdigest() == digest, tape)
        require(json.loads(scene.with_suffix(".json").read_text())["scene"]["vblank"] == tick, scene)
        require(scene.with_suffix(".bmp").is_file(), scene)
        tapes[key] = tape
    # Brake after the rescue, letting the Flicky leave the guest's active list.
    out.mkdir(parents=True, exist_ok=True)
    data = bytearray(tapes[194432].read_bytes())
    events = [r for r in struct.iter_unpack("<4I", data[85:2965]) if r[0] < 2653]
    events += [(t, t, b, 0) for t, b in [(2653, 0), (2692, 4), (2730, 68), (2747, 0)]]
    payload = b"".join(struct.pack("<4I", *r) for r in events)
    data[81:2965] = struct.pack("<I", len(payload)) + payload
    tapes["flicky"] = out/"flicky.ptrec"
    tapes["flicky"].write_bytes(data)
    with ThreadPoolExecutor(4) as pool:
        runs = [pool.submit(play, exe, rom, tapes, out, key, w) for key in SHOTS for w in SIZES]
        for run in runs:
            run.result()


def fields(folder, key, width):
    rows = np.loadtxt(folder/"fields.tsv", dtype=int)
    require(rows.shape == (SHOTS[key][-1], 7), (folder, "incomplete field log"))
    require(np.array_equal(rows[:, 0], np.arange(1, len(rows)+1)), (folder, "missed tick"))
    check_widths(rows[:, 1], key, width)
    cover = rows[:, 5]
    if key == "194432" and width > 320:
        check_wipe(cover)
    else:
        start = SHOTS[key][0]-1 if key.startswith("2") else 0
        require(not cover[start:].any(), (folder, "unexpected cover"))
    return rows


def check_wipe(cover):
    # First step on the fourth locked/unlocked field. Pin the complete
    # trace so a second wipe at the tree or the fire reload also fails.
    expected = np.zeros_like(cover)
    expected[LOCK+2:RELEASE+2] = 24
    expected[LOCK+2:LOCK+26] = np.arange(1, 25)
    expected[RELEASE+2:RELEASE+26] = np.arange(23, -1, -1)
    bad = np.flatnonzero(cover != expected)
    if len(bad):
        i = bad[0]
        raise ValueError(("arena wipe", i+1, cover[i], expected[i]))


def check_widths(widths, key, width):
    if key.startswith("2"):
        require((widths[SHOTS[key][0]-1:] == width).all(), (key, width, "width bounce"))
        return
    start = 903 if key == "194114" else 772
    end = 3967 if key == "fresh" else len(widths)
    require((widths[start-1:end] == width).all(), (key, width, "gameplay width bounce"))
    if key == "fresh":
        require((widths[end:4057] == 320).all() and (widths[4057:] == width).all(),
                (key, "special stage load and first active field"))


def sample(folder, tick, row):
    _, w, h, x, _, cover, still = map(int, row)
    pixels = np.asarray(Image.open(str(folder/f"{tick}.png")).convert("RGB"))
    require(pixels.shape == (224, w, 3) and h == 224, (folder, tick, "shape"))
    mem = (folder/f"{tick}.bin").read_bytes()
    require(len(mem) == 131072, "missing RAM/VRAM")
    if w == 320:
        return pixels, mem, 0, 0, 0
    pad = (w-320)*cover//48
    dx = x + pad - min(x*cover//24, 2*pad)
    require(pad <= dx <= w-320-pad, (folder, tick, "crop"))
    if pad:
        require(not pixels[:, :pad].any() and not pixels[:, -pad:].any(), "wipe leak")
    if tick in WIPE or tick == 10534:
        require(pixels[:, pad:w-pad].any(axis=(0, 2)).all(), (folder, tick, "active width"))
    require(still in (0, 212), (folder, tick, "unexpected waterline"))
    return pixels, mem, dx, pad, still


def compare(a, b, why):
    # Compare the complete shared playfield, also between the three widths.
    # An extra sprite may never bleed into the original viewport. The raw
    # object, sprite and pattern tables must match even under the moving HUD.
    image, mem, x, pad, still = a
    ref, other, shift, ref_pad, ref_still = b
    require(mem == other, (why, "guest RAM or VRAM changed"))
    right = image.shape[1]-pad
    offset = shift-x
    if ref.shape[1] == 320:
        actual, expected = image[:, x:x+320], ref
    else:
        # At a clamped map edge, the two integer curtain positions can
        # round one column apart. Only compare shared, uncovered pixels.
        excess = max(0, right + offset - (ref.shape[1]-ref_pad))
        require(pad+offset >= ref_pad and excess <= int(pad > 0), (why, "margin alignment"))
        right -= excess
        actual = image[:, pad:right]
        expected = ref[:, pad+offset:right+offset]
    require(actual.shape == expected.shape, (why, "unaligned margins"))
    diff = (actual != expected).any(2)
    if image.shape[1] - 2*pad != 320:
        diff[:56, :122] = False
        diff[194:, :85] = False
        if still != ref_still:
            require(still == 212 and ref.shape[1] == 320, (why, "scroll disagreement"))
            diff[212:] = False
    require(not diff.any(), (why, "world pixels", int(diff.sum())))


def art(image, tick):
    # Independent GX and BlastEm RGB levels, reduced to the VDP's 3 bits.
    # The lower blue-grey cycles by one red step between the two routes.
    rgb = image // 36
    if tick == 2700:
        box = rgb[76:124, 237:295]
        digest = "46db41423fe00c953e7d285eda4d36d5a8e61800e0be71153909b58560a7e44b"
    else:
        box = rgb[91:137, 240:300]
        box[(box == [1, 2, 3]).all(2)] = [2, 2, 3]
        digest = "20b705ae4987089f90973504be1f1b08a55d54e18117b6ed72aa294ede0553cc"
    require(sha256(box.tobytes()).hexdigest() == digest, (tick, "reference sprite mismatch"))


def steady(strip, other):
    require(np.array_equal(strip, other), "bottom wave in stationary cave")
    require(all(np.unique(s.reshape(-1, 3), axis=0).shape[0] >= 4
                for s in (strip[:, :32], strip[:, -32:])), "empty bottom border")


def controls(rows, samples):
    def reject(fn, *args):
        try:
            fn(*args)
        except ValueError:
            return
        raise ValueError(f"accepted planted error in {fn.__name__}")

    widths = rows[:, 1].copy()
    widths[10533] = 320
    reject(check_widths, widths, "194432", 384)
    for tick, value in [(LOCK, 1), (LOCK+5, 24), (10534, 23), (RELEASE+4, 0)]:
        cover = rows[:, 5].copy()
        cover[tick-1] = value
        reject(check_wipe, cover)
    for tick in (2700, 10534):
        ref = samples[tick, 320][0].copy()
        ref[91:121, 240:295] = 0
        reject(art, ref, tick)
    for tick, y, x in [(10534, 100, 300), (10150, 90, 380)]:
        a = samples[tick, 384]
        bad = a[0].copy()
        bad[y, x] ^= 255
        reject(compare, (bad, *a[1:]), samples[tick, 560], "mutant")
    strip = samples[6099, 384][0][212:]
    reject(steady, strip, np.roll(strip, 1, axis=1))
    flat = strip.copy()
    flat[:, -32:] = 0
    reject(steady, flat, flat)


def check_scene(out, key, shots):
    folders = {w: out/key/str(w) for w in SIZES}
    rows = {w: fields(f, key, w) for w, f in folders.items()}
    # Native regressions for both margins and the exact difference from
    # retail where a centre-culled sprite straddles either seam.
    globe = {"204419": "514881aa467d8961e99a4b822439cb87a48c696eb860f57a1201ed08c609fc85",
             "233650": "311a9dfa52b586b0e28573092aa411008faa13da91749c18ac77cd4e3d523c64"}
    digest = sha256()
    flicky = {w: sha256() for w in SIZES if w > 320}
    for t in shots:
        frames = {w: sample(f, t, rows[w][t-1]) for w, f in folders.items()}
        ref, mem = frames[320][:2]
        digest.update(mem[0xfe04:0xfe06]+mem[0xb010:0xb016])
        for w in flicky:
            a = frames[w]
            image, _, x, _, _ = a
            if key in globe:
                centre = image[:, x:x+320]
                sides = np.hstack((image[:, :x], image[:, -x:]))
                require(mem[0xf600] == 52 and sides.any(axis=(0, 2)).all(), (t, w, "globe"))
                require(mem == a[1] and x == (w-320)//2 and
                        np.array_equal(centre[:, 16:304], ref[:, 16:304]) and
                        np.array_equal(image, frames[560][0][:, 120-x:440+x]), (key, t, w, "field"))
                if w == 560:
                    digest.update(np.hstack((sides, centre ^ ref)).tobytes())
                if key == "233650" and 4401 <= t <= 4410:
                    # ROM $9A77E, row 1 column 2, successive eighth-cell phases.
                    phase = (t-4401)//2
                    cx, cy, radius = [(314, 104, 13), (318, 110, 13), (323, 116, 14),
                                      (328, 124, 14), (333, 131, 14)][phase]
                    line = image[cy, x+cx-radius-1:x+cx+radius+1]
                    red = (line[:, 1:] == 0).all(1)
                    require(red[1:-1].all() and not (red[0] or red[-1]), (t, w, "orb crossing"))
                    # Opposite seam, row 3 column -3. Check the blue core.
                    cx, cy, radius = [(8, 58, 8), (5, 60, 6), (2, 63, 6),
                                      (-2, 65, 6), (-5, 68, 7)][phase]
                    blue = image[cy, x+cx-radius:x+cx+radius]
                    require((blue[:, 2] >= 72).all() and (blue[:, 0] <= 36).all(), (t, w, "blue"))
                continue
            compare(a, frames[320], (key, t, w))
            compare(a, frames[560], (key, t, w, "shared"))
            if key == "205058" and 37768 <= t <= 37878:
                require(x == (w-320)//2 and np.array_equal(image[:, x:x+320], ref),
                        (key, t, w, "centre or HUD"))
            if key == "flicky":
                flicky[w].update(image[:, :x].tobytes())
    if key in globe:
        require(digest.hexdigest() == globe[key],
                "sky, checkerboard or sphere projection changed during movement or turns")
    if key in ("205058", "205128"):
        expected = {"205058": "04a1f2dc93e3b04b20c45425dc43c9f6ecf3a986d3496569ada077aa0e386739",
                    "205128": "b585365dd11c2bf007ee8b9af967854057d49b9902af5236c5aa39436ef84722"}
        require(digest.hexdigest() == expected[key], (key, "guest cadence"))
    if key == "flicky":
        require([h.hexdigest() for h in flicky.values()] == [
            "89fb91b5a29b2d9c2ecf4b9ed1d6760679079c690796c540059de66e9d2a7b35",
            "8901cb21060230b80553622cd76c2da015bc64bcc7888512dd851344bf50a6f6",
            "9c3e29dea711c6e65a104d3196920510ae5b7dae657ce3b8f13ded4dc54a05ad"],
            "Flicky pose or departure changed")


def check(out):
    total = 0
    for key, shots in SHOTS.items():
        if key.startswith("2") or key == "flicky":
            check_scene(out, key, shots)
            total += len(shots)*3
            continue
        samples = {}
        for width in SIZES:
            folder = out/key/str(width)
            rows = fields(folder, key, width)
            for tick in shots:
                a = sample(folder, tick, rows[tick-1])
                samples[tick, width] = a
                image, mem, dx, pad, _ = a
                if tick in (2700, 10534):
                    art(image[:, dx:dx+320], tick)
                if key in ("fresh", "194221"):
                    if tick == 3900:
                        require(mem[0xff95] == (0 if key == "fresh" else 10), "slot flags")
                    if tick == 4069:
                        require(mem[0xf600] == (52 if key == "fresh" else 12), "ring entry")
                if width > 320:
                    compare(a, samples[tick, 320], (key, tick, width))
                    total += 1
        for tick in shots:
            for w in (384, 424):
                compare(samples[tick, w], samples[tick, 560], (key, tick, w, "ultrawide"))
        if key == "194432":
            controls(fields(out/key/"384", key, 384), samples)
            pictures = []
            for t in (LOCK, LOCK+10, LOCK+18, LOCK+26, 10250, 10534, 10700, 10950,
                      RELEASE, RELEASE+10, RELEASE+18, RELEASE+26):
                image, _, _, pad, _ = samples[t, 424]
                pictures.append((f"Fire Breath   /   {t}   /   {424-2*pad} x 224",
                                 Image.fromarray(image)))
            sheet(out, "fire-breath", pictures, 4)
        if key == "194114":
            for w in (384, 424, 560):
                frame = samples[1514, w][0]
                sides = np.hstack([frame[:, :32], frame[:, -32:]])
                require(sha256(sides.tobytes()).hexdigest() == EDGES[w][0], (w, "intro edges"))
                for edge in (slice(0, 32), slice(-32, None)):
                    a = samples[1480, w][0][:, edge]
                    b = samples[1560, w][0][:, edge]
                    require((a != b).any(), (w, edge, "stale intro"))
    for width in (384, 424, 560):
        def bottom(key, tick):
            path = out/key/str(width)/f"{tick}.png"
            return np.asarray(Image.open(str(path)).convert("RGB"))[212:]
        strip = bottom("194302", 6099)
        require(sha256(strip.tobytes()).hexdigest() == EDGES[width][1], (width, "cave floor"))
        for route in ("194302", "194324"):
            for tick in SHOTS[route]:
                steady(strip, bottom(route, tick))
    print(f"PASS {len(TAPES)} tapes, {len(SHOTS)*4} replays, {total} retail crops, "
          "Flicky carry-off, arena wipe, Blue Spheres, Hydrocity card and water, 11 planted errors rejected")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Sonic3 integration containing runtime and roms")
    parser.add_argument("dumps", type=Path, help="original scene_dumps archive")
    parser.add_argument("out", type=Path, help="new directory for field captures")
    args = parser.parse_args()
    game, out = args.game.resolve(), args.out.resolve()
    capture(game/"runtime/Europeplay.exe", game/"roms/Europe.md", args.dumps.resolve(), out)
    check(out)


if __name__ == "__main__":
    main()
