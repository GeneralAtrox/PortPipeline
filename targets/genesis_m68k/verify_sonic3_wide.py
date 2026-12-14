"""Check raw Sonic 3 route captures and make lossless, native-scale proof sheets.

Nearest existing: verify_installed.py checks the runtime identity, not scanout.
Pass the capture directory and the 36-line sonic-acts selected.txt. Each route
contains a whitespace-separated 'frames' table and <tick>.raw BGRX fields.
The final routes also record <tick>.center from a second, retail-width draw
of each scanline at the same guest instant. The independent retail run must
also agree for all 36 stages, including the original object timing.
"""
import argparse
import json
from pathlib import Path
import sys

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "port/tools"))
from dpimg import Image, ImageDraw, ImageFont

ZONES = dict(AIZ="Angel Island", HCZ="Hydrocity", MGZ="Marble Garden",
             CNZ="Carnival Night", ICZ="IceCap", LBZ="Launch Base")
EDGES = [
    ("AIZ1 start", "edges/start", 520, 424),
    ("AIZ1 end limit (fixture)", "scenes/endprobe", 340, 424),
    ("LBZ2 end limit", "scenes/lb-top", 260, 424),
    ("AIZ1 fire lock", "scenes/burnleft", 1000, 424),
    ("Fire wave (forced open)", "scenes/flame-probe", 1000, 424),
    ("After fire", "scenes/burnleft", 1160, 424),
    ("HCZ2 waterline", "final/HCZ2-L", 300, 424),
    ("AIZ2 lock", "edges/aib", 360, 424),
    ("HCZ1 lock", "events/hydro2", 600, 424),
    ("MGZ1 lock", "edges/mg3", 400, 424),
    ("LBZ2 lock", "scenes/lb-top", 340, 424),
    ("Title", "edges/ui", 400, 320),
    ("Data Select", "edges/ui", 1000, 320),
    ("Blue Spheres", "edges/extra0", 550, 320),
    ("Gumball", "edges/extra23", 450, 320),
    ("Competition", "edges/extra318", 950, 320),
]


def require(test, why):
    if not test:
        raise ValueError(why)


def capture(folder, tick, width):
    row = (folder / "frames").read_text().splitlines()[tick-1].split()
    frame, w, h = map(int, row[:3])
    require(frame == tick and w == width and h == 224, (folder, row[:3]))
    pixels = np.fromfile(folder / f"{tick}.raw", "<u4").reshape(h, w)
    return pixels, [int(s, 16) for s in row[9:]]


def png(pixels):
    return Image.fromarray(pixels.view(np.uint8).reshape(*pixels.shape, 4)[:, :, 2::-1])


def sheet(out, name, pictures, cols):
    rows = (len(pictures)+cols-1)//cols
    pic = Image.new("RGB", (cols*440, rows*258), (18, 23, 35))
    draw = ImageDraw.Draw(pic)
    font = ImageFont.truetype("arial.ttf", 16)
    for i, (caption, image) in enumerate(pictures):
        x, y = (i % cols)*440, (i // cols)*258
        draw.text((x+8, y+4), caption, font=font, fill=(230, 237, 245))
        pic.paste(image, (x+(440-image.width)//2, y+26))
    pic.save(str(out / (name+".png")))


def check_hud(refs, frames):
    # Derive a template only from invariant retail glyph pixels, ignoring
    # transparent areas, counters, flashing text and changes in palette.
    for y, h in [(8, 38), (200, 16)]:
        part = refs[:, y:y+h, 16:55]
        mask = (part == part[0]).all(0)
        require(mask.sum() >= 60, ("weak HUD reference", y))
        for name, pixels in frames.items():
            for x in (16, 68):
                match = pixels[y:y+h, x:x+39][mask] == part[0][mask]
                require(match.all() if x == 16 else match.mean() < .5, (name, "HUD", x, y))


def world_diff(wide, retail, dx):
    # The retail HUD at x=16 and the relocated HUD in the crop both lie in
    # these rectangles. Compare both sets of HUD sprites separately above.
    diff = wide[:, dx:dx+320] != retail
    diff[:56, :122] = False
    diff[194:, :85] = False
    return int(diff.sum())


def zones(root, out, selected, report):
    names = [line.split()[0] for line in selected.read_text().splitlines()]
    require(len(set(names)) == len(names) == 36, "expected 36 unique routes")
    frames, refs, pictures = {}, [], []
    for name in names:
        d = root / "final" / name
        wide, regs = capture(d, 360, 424)
        frames[name] = wide
        ref, _ = capture(root / "retail-reference" / name, 360, 320)
        refs.append(ref)
        dx, bg = regs[18:20]
        require(0 <= dx <= 104 and (wide & 0xffffff).any(0).all(), (name, "void"))
        for x in (0, 372):
            strip = wide[:, x:x+52]
            require(np.unique(strip).size >= 4, (name, "flat", x))
            require(any((capture(d, tick, 424)[0][:, x:x+52] != strip).any()
                        for tick in (240, 300)), (name, "stale", x))
        same = np.fromfile(d / "360.center", "<u4").reshape(224, 320)
        delta = world_diff(wide, same, dx)
        if dx == bg:
            require(delta == 0, (name, "same-field world", delta))
        require(world_diff(wide, ref, dx) == 0, (name, "independent retail world"))
        report[name] = dict(shift=[dx, bg], same_field_world_diff=delta,
                            independent_world_diff=world_diff(wide, ref, dx))
        image = png(wide)
        image.save(str(out / (name+".png")))
        pictures.append((name, image))
    check_hud(np.stack(refs), frames)
    for short, title in ZONES.items():
        group = [(title+"  /  "+k, im) for k, im in pictures if k.startswith(short)]
        require(len(group) == 6, title)
        sheet(out, short, group, 3)
    sheet(out, "contact", pictures, 6)
    # AIZ has map data left of the starting camera. CNZ starts at map X=0.
    for name in ("AIZ1-E", "CNZ1-E"):
        wide, regs = capture(root / "final" / name, 240, 424)
        ref, _ = capture(root / "retail-reference" / name, 240, 320)
        require(world_diff(wide, ref, regs[18]) == 0, (name, "retail crop"))
        if name == "CNZ1-E":
            require(regs[18] == 0 and np.array_equal(wide[:, :320], ref), (name, "full retail crop"))


def edges(root, out, report):
    pictures = []
    for title, path, tick, width in EDGES:
        pixels, regs = capture(root / path, tick, width)
        lo, hi, cam = regs[2:5]
        if width == 424:
            columns = (pixels & 0xffffff).any(0)
            if title.endswith("lock") or title.startswith("Fire wave"):
                require(columns[52:-52].all() and columns.sum() == 320, (title, "pillarbox"))
                same = np.fromfile(root / path / f"{tick}.center", "<u4").reshape(224, 320)
                require(np.array_equal(pixels[:, 52:-52], same), (title, "arena retail crop"))
            elif title == "After fire":
                require(320 < columns.sum() <= 424 and columns[52:-52].all(), (title, "opening"))
            else:
                require(columns.all(), (title, "void"))
        if title.endswith("lock"):
            require(lo == hi, title)
        if "end limit" in title:
            require(cam == hi and regs[18] == 52, title)
        if title == "AIZ1 start":
            require(cam == lo == regs[18] == 0, title)
        if "Fire wave" in title:
            require(regs[21] and regs[22] & 4, title)
        if title == "HCZ2 waterline":
            require(regs[10] and 0 < regs[11]-regs[6] < 224 and regs[20], title)
        if width == 320 and not title.endswith("lock"):
            ref, _ = capture(root / "retail-reference" / Path(path).name, tick, 320)
            require(np.array_equal(pixels, ref), (title, "retail mismatch"))
        active = int(columns.sum()) if width == 424 else width
        report[title] = dict(route=path, frame=tick, width=width, active_width=active,
                             bounds=[lo, hi], camera=cam)
        image = png(pixels)
        image.save(str(out / (title.lower().replace(" ", "-")+".png")))
        pictures.append((f"{title}  /  {active} x 224", image))
    sheet(out, "edges", pictures, 4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("selected", type=Path)
    args = parser.parse_args()
    out = args.root / "png"
    out.mkdir(exist_ok=True)
    report = {}
    zones(args.root, out, args.selected, report)
    edges(args.root, out, report)
    (out / "checks.json").write_text(json.dumps(report, indent=2)+"\n")
    print(f"PASS 36 checkpoints, {len(EDGES)} edge captures, 36 independent retail worlds and one full crop", out)


if __name__ == "__main__":
    main()
