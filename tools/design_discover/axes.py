"""Pair a movement field with the neighbouring field the same writer stores for the other axis.
Nearest existing: ram_scanner.py - finds fields by their own response; a Z that is not mirror-symmetric ranks below the
first X and is lost, so the sibling is looked for beside the field that passed instead.
"""
import numpy as np
from . import ram_scanner, validator

PAIRS = dict(X=("move_L", "move_R"), Y=("move_U", "move_D"))
SIBLINGS = (-2, -1, 1, 2)
NEAR = 0x200  # bytes of code between the two stores


def read(run, console, order, address, kind):
    """The field's value at every sampled vblank of one run: (ticks, values)."""
    base, mb = ram_scanner.BANKS[console]
    idx = np.arange(int(kind[1]))+address-base
    ticks, _, _, raw = ram_scanner.sample(run["trace"], base, mb << 20, idx)
    dtype = (">" if order == "big" else "<")+kind.replace("s", "i")
    return ticks, np.ascontiguousarray(raw).view(dtype)[:, 0].astype(float)


def response(runs, console, order, address, kind, axis):
    """(magnitude, series on the pair's second branch) of an axis's pair, or None when idle is not repeatable."""
    got = {b: read(runs[b], console, order, address, kind) for b in ("idle", "idle_repeat", *PAIRS[axis])}
    idle = got["idle"][1]
    if not (np.isfinite(idle).all() and (idle == got["idle_repeat"][1]).all()):
        return None
    a, b = PAIRS[axis]
    l, r = got[a][1]-idle, got[b][1]-idle
    k = int(np.nan_to_num(abs(l-r), nan=-1).argmax())
    if l[k]*r[k] >= 0:
        return None
    return max(abs(l[k]), abs(r[k])), got[b][1], got[b][0], r, k


def pair_movement_axes(h, runs, primary, spec):
    """The primary candidate bundled with its passing sibling for the other axis under one slider, or the primary alone."""
    axis, kind = primary["label"].split("_")[1], primary["type"]
    other = "Y" if axis == "X" else "X"
    width, console, order = int(kind[1]), h.console, spec["endian"]
    base = int(primary["address"], 16)
    mine = response(runs, console, order, base, kind, axis)
    if mine is None:
        return primary
    position = primary["label"].startswith("position")
    sibs = []
    for k in SIBLINGS:
        address = base+k*width
        r = response(runs, console, order, address, kind, other)
        if r is None or not .10*mine[0] <= r[0] < 10*mine[0]:
            continue
        magnitude, series, ticks, rel, peak = r
        steps = np.diff(rel)[:peak]
        if (np.count_nonzero(steps*np.sign(rel[peak]) > 0) < 2) if position else (abs(rel).max() >= 4096):
            continue
        binding = dict(primary["binding"])
        binding.update(offset=binding["offset"]+k*width) if binding["kind"] == "pointer" else binding.update(address=hex(address))
        sibs.append(dict(address=hex(address), type=kind, label=primary["label"].split("_")[0]+"_"+other,
                         rank=primary["rank"]-1, branch=PAIRS[other][1], series=series.tolist(), ticks=ticks, binding=binding))
    ram_scanner.writers(h, sibs)
    keep = []
    for s in sibs:
        # The same routine, often another store of it: a post hook at its own writer sees that axis already updated.
        pc = (s.get("writer") or {}).get("guest_pc")
        if not pc or abs(int(pc, 16)-int(primary["writer"]["guest_pc"], 16)) > NEAR or keep:
            continue
        s["tier1"] = validator.tier1(h, runs[s["branch"]], s, spec["endian"])
        if s["tier1"]["passed"]:
            keep.append(s)
    if not keep:
        return primary
    return dict(primary, slider_key="movement_speed", slider_label="Movement Speed (%)", axes=[primary, *keep])
