"""Vector inputs and sample selection for independent raw replay.
Nearest existing: slice_ref.py reads translated jobs, including decoded instructions.
"""
import collections
import json
import random


def vectors(lines):
    direct, sites, pokes, xmm, fp = {}, {}, [], [], []
    entry = None
    for line in lines:
        kind, *args = line.split()
        if kind == "F":
            entry = int(args[0], 16)
        elif kind in ("T", "S"):
            table = direct if kind == "T" else sites
            table[int(args[0], 16)] = int(args[1], 16), int(args[2]) if len(args) > 2 else 0
        elif kind == "P":
            pokes.append((int(args[0], 16), bytes.fromhex(args[1])))
        elif kind == "Y":
            fp = [int(a, 16) for a in args]
        elif kind == "X":
            xmm = [int(a, 16) for a in args]
        elif kind == "V":
            idx, *v = [int(a, 16) for a in args]
            if entry is None or len(v) != 32 or len(xmm) not in (0, 32) or fp and (len(fp) > 17 or len(fp) % 2 != 1):
                raise ValueError("bad vector shape")
            yield idx, (entry, direct, sites, v, pokes, xmm, fp)
            pokes, xmm, fp = [], [], []
        elif kind != "I":
            raise ValueError("unknown vector line " + kind)


def sample(root, count):
    """Equal quotas by byte length among recorded PASS functions, spread across the image."""
    rows = (root / "state/wave_game_translate.tsv").read_text().splitlines()
    passed = {r[0] for line in rows if len(r := line.split()) > 1 and r[1] == "PASS"}
    strata = collections.defaultdict(list)
    for f in json.loads((root / "catalog_inputs.json").read_text())["functions"]:
        a = f["addr"]
        if a in passed:
            size = int(f["end"], 16) - int(a, 16)
            strata[sum(size > k for k in (16, 64, 256))].append(a)
    rng = random.Random(87)
    for group in strata.values():
        rng.shuffle(group)
    result = []
    while len(result) < count and any(strata.values()):
        result.extend(group.pop() for group in strata.values() if group)
    return result[:count]
