"""Run from a private build directory with the corpus root as argument."""
import hashlib
from build import replay
from pathlib import Path
import sys

root = Path(sys.argv[1])
for name, region in [('USA', 'USA'), ('Europe', 'Europe'), ('Japan, Korea', 'Japan')]:
    stem = 'Sonic The Hedgehog 3 (' + name + ')' + (' (En)' if region == 'Japan' else '')
    rom = next(root.rglob(stem + '.md'))
    runs = [(region, 3600, {})]
    if region == "USA":
        runs.extend([("idle", 3600, {"GENESIS_NEUTRAL": "1"}),
                     ("nostart", 600, {"GENESIS_NO_START": "1"})])
    replay(rom, region, {"USA": 128, "Europe": 192, "Japan": 0}[region], runs)
    for label, frames, _ in runs:
        for n in range(60, frames+1, 60):
            a, b = [Path(f"{label}.{tag}.{n}").read_bytes() for tag in ("pcs", "native")]
            if len(a) != 65536+128+32+286720 or a != b:
                raise AssertionError((label, n))
            diff = label == "USA" and b[-286720:] != Path(f"idle.native.{n}").read_bytes()[-286720:]
            print(label, n, a == b, hashlib.sha256(b).hexdigest()[:16], "input_delta", diff)
