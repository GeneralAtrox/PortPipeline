"""Draw both prompt sets and pack the matching integration's controller catalogue."""
import hashlib
import io
import json


DEVICES = ("generic", "keyboard", "xbox360", "xboxone", "ps3", "ps4", "ps5",
           "switch_pro", "joycon_left", "joycon_right", "joycon_pair", "gamecube")

XBE = "f2f17914d732b8f19f282a503629fd6464ff77357a41d258895751f86f4163e9"
WHITE, INK = 0xF7FAFF, 0x091325
GREEN, RED, BLUE, GOLD = 0x79F490, 0xFF6C75, 0x61C3FF, 0xFFD05A
CYAN = 0x85ECFF
# Each polyline lives in a 10 by 14 design box.
GLYPHS = {
    "A": [[(0, 14), (5, 0), (10, 14)], [(2, 9), (8, 9)]],
    "B": [[(0, 0), (7, 0), (10, 3), (10, 5), (7, 7), (0, 7), (7, 7), (10, 9),
           (10, 12), (7, 14), (0, 14), (0, 0)]],
    "X": [[(0, 0), (10, 14)], [(10, 0), (0, 14)]],
    "Y": [[(0, 0), (5, 7), (10, 0)], [(5, 7), (5, 14)]],
    "L": [[(0, 0), (0, 14), (10, 14)]],
    "R": [[(0, 14), (0, 0), (7, 0), (10, 3), (10, 5), (7, 8), (0, 8)], [(5, 8), (10, 14)]],
    "T": [[(0, 0), (10, 0)], [(5, 0), (5, 14)]],
    "1": [[(1, 4), (6, 0), (6, 14)], [(2, 14), (10, 14)]],
    "2": [[(0, 3), (3, 0), (7, 0), (10, 3), (10, 5), (0, 14), (10, 14)]],
    "3": [[(0, 0), (10, 0), (5, 6), (10, 8), (10, 12), (7, 14), (0, 14)]],
    "4": [[(6, 0), (0, 9), (10, 9)], [(8, 4), (8, 14)]],
    "+": [[(0, 7), (10, 7)], [(5, 2), (5, 12)]],
    "square": [[(0, 2), (10, 2), (10, 12), (0, 12), (0, 2)]],
    "triangle": [[(-1, 12), (5, 1), (11, 12), (-1, 12)]],
}


def tile(key, ps):
    import numpy as np

    # 2x supersampling. Coordinates below are in 128-pixel design units.
    y, x = np.mgrid[0:256, 0:256].astype(np.float32) * 0.5 + 0.25
    rgba = np.zeros((256, 256, 4), dtype=np.uint8)

    def fill(mask, color):
        rgba[mask] = (color >> 16, color >> 8 & 255, color & 255, 255)

    def stroke(a, b, radius, color):
        dx, dy = b[0] - a[0], b[1] - a[1]
        u, v = x - a[0], y - a[1]
        t = np.clip((u * dx + v * dy) / max(dx * dx + dy * dy, 1), 0, 1)
        fill((u - dx * t)**2 + (v - dy * t)**2 <= radius**2, color)

    def disc(cx, cy, radius, color):
        stroke((cx, cy), (cx, cy), radius, color)

    def glyph(name, cx, cy, size, weight, color):
        for line in GLYPHS[name]:
            pts = [(cx + (u - 5) * size, cy + (v - 7) * size) for u, v in line]
            for a, b in zip(pts, pts[1:]):
                stroke(a, b, weight, color)

    if isinstance(key, int):
        accent = (CYAN, RED, GREEN, GOLD)[key - 1]
        for extra, color in [(4, INK), (2, accent), (0, 0x253852 if not ps else 0xECEFF8)]:
            stroke((33, 51), (95, 51), 20 + extra, color)
            stroke((35, 55), (93, 55), 21 + extra, color)
            for side in (-1, 1):
                stroke((64 + side*34, 49), (64 + side*42, 88), 16 + extra, color)
        stroke((32, 68), (96, 68), 12, INK)
        for cx in (46 if ps else 31, 82):
            disc(cx, 60 if ps or cx == 82 else 48, 10, INK)
            disc(cx, 60 if ps or cx == 82 else 48, 6, 0x63748E)
        glyph("+", 29 if ps else 47, 48 if ps else 60, 1.4, 3, WHITE if not ps else INK)
        for dx, dy, color in [(0, 7, GREEN), (7, 0, RED), (0, -7, GOLD), (-7, 0, BLUE)]:
            disc(98+dx, 48+dy, 4.6, INK)
            disc(98+dx, 48+dy, 3.2, color if not ps else CYAN)
        disc(64, 44, 14, INK)
        glyph(str(key), 64, 44, 1.2, 2.3, accent)
    elif key in ("A", "B", "X", "Y"):
        color = dict(A=GREEN, B=RED, X=BLUE, Y=GOLD)[key]
        if ps:
            color = dict(A=BLUE, B=RED, X=0xFF9FCB, Y=GREEN)[key]
        disc(64, 65, 62, INK)
        disc(64, 62, 57, WHITE)
        disc(64, 62, 52, INK)
        if ps and key == "B":
            disc(64, 62, 37, color)
            disc(64, 62, 25, INK)
        else:
            shape = dict(A="X", X="square", Y="triangle")[key] if ps else key
            glyph(shape, 64, 62, 6 if ps and key != "A" else 4.6, 6.8, color)
    elif key == "pair":
        for name, cx in (("L", 32), ("R", 96)):
            stroke((cx, 36), (cx, 92), 31, INK)
            stroke((cx, 36), (cx, 92), 25, WHITE)
            glyph(name, cx, 64, 3.1, 5.6, INK)
    else:
        text = {"RB": "R1", "LT": "L2", "RT": "R2"}[key] if ps else key
        for radius, color in ((43, INK), (36, WHITE)):
            stroke((45, 64), (83, 64), radius, color)
        for i, name in enumerate(text):
            glyph(name, 42 + 44*i, 64, 3, 5, INK)
    # Straight alpha, including partially covered edge texels.
    total = rgba.reshape(128, 2, 128, 2, 4).sum(axis=(1, 3), dtype=np.uint32)
    count = total[:, :, 3:4] // 255
    total[:, :, :3] //= np.maximum(1, count)
    total[:, :, 3] = (total[:, :, 3] + 2) // 4
    return total.astype(np.uint8).tobytes()


def catalogue(game):
    # Read only the integration's own art. Standalone workspaces retain
    # geometric substitutes if the optional legacy data tree is absent.
    data = game.parent.parent / "data" if game else None
    setup = data / "ui/setup.json" if data else None
    if not setup or not setup.is_file():
        return b""

    from PIL import Image
    import resvg_py

    icons = json.loads(setup.read_text(encoding="utf-8"))["controller_icons"]
    tiles = []
    for device in DEVICES:
        path = (data / icons[device]).resolve()
        if not path.is_relative_to(data.resolve()):
            raise ValueError(f"controller outside data folder: {device}")
        source = io.BytesIO(resvg_py.svg_to_bytes(svg_path=str(path))) if path.suffix == ".svg" else path
        with Image.open(source) as image:
            if image.size != (128, 128):
                raise ValueError(f"expected 128x128: {path}")
            tiles.append(image.convert("RGBA").tobytes())
    return b"".join(tiles)


def generate_for_game(out, game):
    order = ("A", "B", "X", "Y", "RB", "LT", "RT", "pair", 1, 2, 3, 4)
    data = b"".join(tile(key, ps) for ps in (False, True) for key in order)
    data += catalogue(game)
    path = out / "hitz_controller_icons.rgba"
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)
    return hashlib.sha256(data).hexdigest()
