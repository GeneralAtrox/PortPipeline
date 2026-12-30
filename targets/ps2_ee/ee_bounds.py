"""Where a function ends. A project's entries file (tools/project.py) or its catalogue says; else the program's symbols."""
from pathlib import Path


def read_entries(path):
    """[(start, end, compiler, library name or "")] of an entries file: "start end compiler [name]" per line."""
    rows = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        parts = line.split("#")[0].split()
        if parts:
            rows.append((int(parts[0], 16), int(parts[1], 16), parts[2], parts[3] if len(parts) > 3 else ""))
    return rows


def end_of(cfg, root, image, start):
    if cfg.get("seed_entries"):
        for a, end, _, _ in read_entries(Path(root)/cfg["seed_entries"]):
            if a == start:
                return end
    for a, size, _ in image.symbols:
        if a == start:
            return a + size
    raise ValueError(f"no known end for the function at {start:08x}")
