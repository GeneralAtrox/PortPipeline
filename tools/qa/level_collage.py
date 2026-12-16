"""A run's keyframes kept in memory and written once as one collage picture: the start, a frame every few game
seconds, the events (screen change, Continue, rejoin, fault) and the end. No video and no frame dump.
Nearest existing: tools/qa/playtest_summary.py - a text summary of a playtest's log; this is its pictures. The
black-box runner's Recorder (tools/blackbox/blackbox_run.py) saves every frame to disk.

  py -3.12 tools/qa/level_collage.py FRAME.png [FRAME.png ...] --out timeline_collage.png [--title TEXT]
"""
import argparse
import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw

TILE = (400, 300)
LABEL = 18
TITLE = 28
LIMIT_BYTES = 5 * 1024 * 1024
EDGE, EVENT, PERIODIC = 3, 2, 1           # priorities: what is kept when there are too many
EVENT_GAP = 120                           # vertical blanks: two events this close are one picture


class Keyframes:
    def __init__(self, limit=20, every=900):
        self.limit, self.every = max(4, limit), every
        self.frames = []                  # dicts: vblank, label, priority, image
        self.next_due = None

    def add(self, image, vblank, label, priority=PERIODIC):
        last = self.frames[-1] if self.frames else None
        if last and priority < EDGE and vblank - last['vblank'] < EVENT_GAP:
            if priority > last['priority']:
                self.frames.pop()
            else:
                return
        self.frames.append(dict(vblank=vblank, label=label, priority=priority, image=image.convert('RGB').resize(TILE)))
        while len(self.frames) > self.limit:
            self._thin()

    def tick(self, image, vblank, label='play'):
        """The periodic picture, when one is due."""
        if self.next_due is None or vblank >= self.next_due:
            self.next_due = vblank + self.every
            self.add(image, vblank, label, PERIODIC)

    def _thin(self):
        """Drop the least important frame whose neighbours are closest in time; never the first or the last."""
        inner = range(1, len(self.frames) - 1)
        least = min(self.frames[i]['priority'] for i in inner)
        drop = min((i for i in inner if self.frames[i]['priority'] == least),
                   key=lambda i: self.frames[i + 1]['vblank'] - self.frames[i - 1]['vblank'])
        del self.frames[drop]

    def write(self, path, title='', columns=4):
        """The collage as a PNG under 5 MB; returns its size in bytes (0: no frames)."""
        if not self.frames:
            return 0
        columns = min(columns, len(self.frames))
        rows = (len(self.frames) + columns - 1) // columns
        w, h = TILE
        sheet = Image.new('RGB', (w * columns, TITLE + (h + LABEL) * rows), (18, 18, 24))
        draw = ImageDraw.Draw(sheet)
        draw.text((8, 8), title, fill=(255, 255, 255))
        for i, frame in enumerate(self.frames):
            x, y = (i % columns) * w, TITLE + (i // columns) * (h + LABEL)
            sheet.paste(frame['image'], (x, y))
            seconds = frame['vblank'] / 60
            draw.text((x + 4, y + h + 3), f"v{frame['vblank']} {int(seconds // 60)}:{seconds % 60:04.1f}  "
                      f"{frame['label']}"[:64], fill=(200, 200, 140))
        path = Path(path)
        sheet.save(path, optimize=True)
        while path.stat().st_size > LIMIT_BYTES:
            sheet = sheet.resize((sheet.width * 3 // 4, sheet.height * 3 // 4))
            sheet.save(path, optimize=True)
        return path.stat().st_size


def sweep_collage(folder, levels, title=""):
    """One thumbnail per level, then complete diagnostic strips in sweep order."""
    folder = Path(folder)
    shown = [r for r in levels if r.get("picture")]
    flags = [r for r in levels if r["status"] in ("FAIL", "WARN")]
    if not shown and not flags:
        return
    w, h = TILE
    columns = 3
    width = columns * w
    rows = (len(shown) + columns - 1) // columns
    start = TITLE + rows * (h + LABEL)
    sheet = Image.new("RGB", (width, start + len(flags) * (h + TITLE)), (18, 18, 24))
    draw = ImageDraw.Draw(sheet)
    draw.text((8, 8), title, fill="white")
    for i, row in enumerate(shown):
        x, y = i % columns * w, TITLE + i // columns * (h + LABEL)
        with Image.open(folder / row["picture"]) as img:
            sheet.paste(img.resize(TILE), (x, y))
        draw.text((x + 4, y + h + 2), f'{row["id"]}  {row["status"]}', fill="white")
    for i, row in enumerate(flags):
        y = start + i * (h + TITLE)
        draw.text((8, y + 5), f'{row["id"]}  {row["status"]}   Reference | Native | 4x Heatmap', fill="white")
        if row.get("diff_sheet"):
            with Image.open(folder / row["diff_sheet"]) as strip:
                sheet.paste(strip.resize((width, h)), (0, y + TITLE))
        else:
            if row.get("picture"):
                with Image.open(folder / row["picture"]) as img:
                    sheet.paste(img.resize(TILE), (w, y + TITLE))
            draw.text((8, y + TITLE + 8), "Reference unavailable", fill="orange")
            draw.text((2*w + 8, y + TITLE + 8), "No comparison", fill="orange")
    sheet.save(folder / "collage.png")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('frames', nargs='*')
    ap.add_argument('--sweep', type=Path, help='level_sweep.json to render as collage.png')
    ap.add_argument('--out', default='timeline_collage.png')
    ap.add_argument('--title', default='')
    args = ap.parse_args(argv)
    if args.sweep:
        doc = json.loads(args.sweep.read_text(encoding="utf-8"))
        return sweep_collage(args.sweep.parent, doc["levels"], args.title or doc["game"])
    if not args.frames:
        ap.error("provide frames or --sweep")
    keys = Keyframes(limit=24, every=0)
    for i, name in enumerate(args.frames):
        with Image.open(name) as image:
            keys.add(image, i * EVENT_GAP, Path(name).stem, EDGE)
    print(keys.write(args.out, args.title), args.out)


if __name__ == '__main__':
    sys.exit(main())
