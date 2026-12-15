"""Matched branch contrasts and writer attribution. Every label is a hypothesis until Stage C.
Nearest existing: tools/causal_probe.py - measures supplied addresses but does not discover them.
"""
from bisect import bisect_right
from pathlib import Path
import re
import shutil
import struct
import subprocess
import numpy as np

BLOCK = np.dtype([("addr", "<u4"), ("xor", "u1", 32)])


def frames(path):
    with Path(path).open("rb") as f:
        if f.read(8) != b"RAMF\1\0\0\0":
            raise ValueError("missing RAMF v1 header")
        previous = -1
        while header := f.read(8):
            vb, n = struct.unpack("<II", header)
            if n > 1 << 24 or vb <= previous:
                raise ValueError("invalid RAMF frame")
            rows = np.fromfile(f, BLOCK, n)
            if len(rows) != n or (rows["addr"] & 31).any():
                raise ValueError("truncated or unaligned RAMF records")
            yield vb, rows
            previous = vb


def sample(path, base, size, addresses=None):
    # Keep at most one full image and compact sparse time series per branch.
    ram = np.zeros(size, np.uint8)
    changed = np.zeros(size//32, bool)
    ticks, values = [], []
    for vb, rows in frames(path):
        indices = (rows["addr"]-base)//32
        if len(indices) and indices.max() >= size//32:
            raise ValueError("address outside console RAM")
        ram.reshape(-1, 32)[indices] ^= rows["xor"]
        if ticks:
            changed[indices] = True
        ticks.append(vb)
        if addresses is not None:
            values.append(ram[addresses])
    if len(ticks) < 3:
        raise ValueError("insufficient samples")
    return ticks, ram, changed, np.asarray(values)


BANKS = {"dreamcast": (0x8c000000, 16), "n64": (0x80000000, 8), "gamecube": (0x80000000, 24),
         "saturn": (0x200000, 95), "xbox": (0, 64), "xbox360": (0x80000000, 512)}


def binding(ram, base, addr, order):
    words = ram.view(">u4" if order == "big" else "<u4")
    # Only lift a unique aligned reference to a nearby actor. Ambiguous
    # roots stay absolute. Recheck the root in the intervention runs.
    hits = np.flatnonzero((words <= addr) & (words > addr-512) & ((words & 3) == 0))
    if base == 0x8c000000 and not hits.size:
        # SH4 actor tables usually retain the physical P0 address.
        physical = addr - 0x80000000
        hits = np.flatnonzero((words <= physical) & (words > physical-512) & ((words & 3) == 0))
        if hits.size:
            addr = physical
    if hits.size:
        nearest = hits[words[hits] == words[hits].max()]
        if nearest.size == 1:
            root = base + 4*int(nearest[0])
            if root != addr and root:
                return dict(kind="pointer", address=hex(root), offset=addr-int(words[nearest[0]]))
    return dict(kind="base", address=hex(addr), offset=0)


def drain(s, clean):
    """A field that loses value in a few steps (one hit, or a smooth drain over many frames) and does not count down every
    frame: (loss, mask)."""
    d = np.diff(s, axis=0)
    falls, rises = (d < 0).sum(0), (d > 0).sum(0)
    loss = s[0]-s[-1]
    return loss, clean & (loss > 0) & (s[-1] >= 0) & (s[0] <= 65535) & (falls >= 1) & (falls <= max(4, len(s)//4)) & (rises <= 1), falls


def combat(v, idle, clean):
    """Damage, lives, score and damage dealt from the scripted combat branches present in v."""
    hits = [b for b in ("combat_passive", "combat_approach") if b in v]
    if hits:  # each field is reported on the branch where it lost most
        got = [drain(v[b], clean) for b in hits]
        score = np.where(np.stack([m for _, m, _ in got]), np.stack([l for l, _, _ in got]), -np.inf).argmax(0)
        for i, (b, (loss, ok, falls)) in enumerate(zip(hits, got)):
            ok = ok & (score == i)
            yield "damage_taken", ok & ((v[b][0] > 5) | (loss > 1)), b, 5
            yield "lives", ok & (loss == 1) & (v[b][0] >= 1) & (v[b][0] <= 9) & (falls == 1), b, 4
    gain = idle[-1]-idle[0]
    for b in (b for b in ("combat_attack_A", "combat_attack_B", "combat_attack_XY") if b in v):
        s = v[b]
        d = np.diff(s, axis=0)
        rises = (d > 0).sum(0)
        # a score gains a few times; a held-button timer every frame, an ambient frame counter even when idle
        yield "score_xp_currency", (clean & (idle[0] >= 0) & (gain == 0) & (s[-1]-s[0] > 0) & (d >= 0).all(0) & (rises >= 1)
                                    & (rises <= max(12, len(s)//2))), b, 3
        passive = v["combat_passive"]
        loss, ok, _ = drain(s, clean)
        yield "damage_dealt", ok & (passive[-1] == passive[0]) & (passive[0] > 9), b, 3


def classify(v, integer=False):
    """v contains one column per aligned field, one row per sampled vblank."""
    idle = v["idle"]
    clean = np.isfinite(idle).all(0) & (idle == v["idle_repeat"]).all(0)
    clean &= (np.abs(idle) < (1e12 if integer else 1e8)).all(0)
    stable = clean & (idle == idle[0]).all(0)
    for axis, a, b in (("X", "move_L", "move_R"), ("Y", "move_U", "move_D")):
        l, r = v[a]-idle, v[b]-idle
        # Judge each field where the two directions are furthest apart. Over a long window
        # camera-relative control bends paths back, so the last sample can hide the split.
        k = np.nan_to_num(abs(l-r), nan=-1).argmax(0)
        cols = np.arange(l.shape[1])
        lk, rk = l[k, cols], r[k, cols]
        magnitude = np.maximum(abs(lk), abs(rk))
        # Forward and back are not mirror images in 3D: the turn-around spends frames before the move back.
        symmetric = abs(lk+rk) < .5*magnitude
        opposite = (lk*rk < 0) & (symmetric if axis == "X" else np.minimum(abs(lk), abs(rk)) > .15*magnitude)
        sustained = (l*r < 0).sum(0) >= len(l)//3
        valid = clean & opposite & sustained & (magnitude > 1e-5) & (magnitude < 1e5)
        slope = np.diff(r, axis=0)*(np.arange(len(r)-1)[:, None] < k)
        position = (slope*np.sign(rk) > 0).sum(0) >= np.maximum(2, (k+1)//5)
        half = abs(v["move_half"][k, cols]-idle[k, cols])
        analog = (half > .15*magnitude) & (half < .85*magnitude) if axis == "X" else np.zeros_like(valid)
        # Ties go to the field whose directions stay apart longest: a player field, not a passing copy.
        split = (l*r < 0).mean(0)
        bonus = symmetric.astype(int)  # a symmetric field ranks ahead of a noisy follower
        yield "position_"+axis, valid & position, b, 7+analog.astype(int)+split+bonus
        yield "velocity_"+axis, valid & ~position & (np.abs(r).max(0) < 4096), b, 4+analog.astype(int)+split+bonus
    yield from combat(v, idle, clean)
    for name, series in v.items():
        if not name.startswith("act_"):
            continue
        d = np.diff(series, axis=0)
        consume = stable & (idle[0] > 0) & (idle[0] < 10000) & (series[-1] >= 0) & (series[-1] < idle[0])
        yield "meter_ammo_stamina", consume & ((d < 0).sum(0) <= 3), name, 3
        timer = ((d == -1).sum(0) >= 4) & (series.min(0) >= 0) & (series.max(0) <= 600)
        yield "invulnerability_timer", stable & timer & (d > 0).any(0), name, 4


def scan(runs, console, order, static, limit=24):
    base, mb = BANKS[console]
    size = mb << 20
    ticks, idle, mask, _ = sample(runs["idle"]["trace"], base, size)
    refs = {int(addr, 16) for c in static["candidates"] for addr in c["refs"]}
    for key, run in runs.items():
        if key == "idle":
            continue
        vb, final, changed, _ = sample(run["trace"], base, size)
        if vb != ticks:
            raise ValueError("branch clocks differ")
        mask |= changed
        del final
    blocks = np.flatnonzero(mask)
    out, seen = [], set()
    for chunk in np.array_split(blocks, max(1, (len(blocks)+4095)//4096)):
        if not len(chunk):
            continue
        indices = (chunk[:, None]*32+np.arange(32)).ravel()
        raw = {k: sample(r["trace"], base, size, indices)[3] for k, r in runs.items()}
        for kind in ("f4", "u2", "s2", "u1", "s4", "u4"):
            width = int(kind[1])
            dtype = (">" if order == "big" else "<")+kind.replace("s", "i")
            with np.errstate(all="ignore"):
                views = {k: x.view(dtype).astype(float) for k, x in raw.items()}
                for label, good, branch, rank in classify(views, kind != "f4"):
                    good &= np.isfinite(views[branch]).all(0)
                    if kind == "f4":
                        good &= (abs(views[branch]).max(0) > 1e-5) & (abs(views[branch]).max(0) < 1e6)
                    for j in np.flatnonzero(good)[:128]:
                        address = int(indices[j*width])+base
                        if (address, label) in seen:
                            continue
                        seen.add((address, label))
                        series = views[branch][:, j].tolist()
                        score = float(rank[j] if isinstance(rank, np.ndarray) else rank)
                        score += 2*(address in refs) + int(kind == "f4")
                        out.append(dict(address=hex(address), type=kind, label=label, rank=score,
                                        branch=branch, series=series, ticks=ticks))
                        if label == "damage_taken":  # a maximum stored beside the health makes it likelier
                            for k in (j+1, j-1):
                                if 0 <= k < views[branch].shape[1] and abs(int(indices[k*width])+base-address) == width:
                                    if (views[branch][:, k] == series[0]).all():
                                        out[-1]["rank"] += 1
    out.sort(key=lambda c: (-c["rank"], c["address"]))
    keep, regions = [], set()
    # Long windows move many followers (camera, effects) with the player; a larger limit widens every label,
    # and one field per label per 256-byte struct region leaves room for the player's own struct.
    cap = max(4, limit//4)
    for item in out:
        region = (item["label"], int(item["address"], 16) >> 8)
        if region in regions or sum(c["label"] == item["label"] for c in keep) >= cap:
            continue
        regions.add(region)
        item["binding"] = binding(idle, base, int(item["address"], 16), order)
        keep.append(item)
        if len(keep) >= limit:
            break
    # Reject transient references and pointers that move between branches.
    lifted = [c for c in keep if c["binding"]["kind"] == "pointer"]
    if lifted:
        offsets = np.array([int(c["binding"]["address"], 16)-base for c in lifted])
        indices = (offsets[:, None]+np.arange(4)).ravel()
        for run in runs.values():
            values = sample(run["trace"], base, size, indices)[3]
            stable = (values == idle[indices]).all(0).reshape(-1, 4).all(1)
            for c, fixed in zip(lifted, stable):
                if not fixed:
                    c["binding"] = dict(kind="base", address=c["address"], offset=0)
    return dict(samples=len(ticks), changed_blocks=len(blocks), hypotheses=len(out), candidates=keep)


def symbols(exe):
    path = exe.with_suffix(".map")
    if not path.exists():
        pdb = exe.with_suffix(".pdb")
        if not pdb.exists() or not shutil.which("llvm-pdbutil"):
            return [], []
        text = subprocess.check_output(["llvm-pdbutil", "dump", "-publics", "-section-headers", pdb],
                                       text=True, errors="replace")
        secs = {int(i): int(a, 16) for i, a in re.findall(r"SECTION HEADER #(\d+).*?([\da-fA-F]+) virtual address", text, re.S)}
        rows = [(secs[int(i)]+int(x), name) for name, i, x in re.findall(
            r"S_PUB32.*?\x60([^\x60]+)\x60.*?addr = (\d+):(\d+)", text, re.S) if int(i) in secs]
    else:
        text = path.read_text(errors="replace")
        base = int(re.search(r"load address is (\w+)", text, re.I)[1], 16)
        rows = [(int(addr, 16)-base, name+" "+obj.strip()) for name, addr, obj in re.findall(
            r"^\s*\w{4}:\w{8}\s+(\S+)\s+([0-9a-fA-F]{8,16})\s+f\b(.*)", text, re.M)]
    rows.sort()
    return [a for a, _ in rows], [n for _, n in rows]


def writers(h, candidates):
    watch(h, candidates, 0)
    if h.console == "dreamcast":
        watch(h, [c for c in candidates if "writer" not in c], 0x80000000)


def watch(h, candidates, alias):
    rvas, names = symbols(h.exe)
    for branch in sorted({c["branch"] for c in candidates}):
        group = [c for c in candidates if c["branch"] == branch]
        for i in range(0, len(group), 4):
            batch = group[i:i+4]
            addresses = ",".join(hex(int(c["address"], 16) ^ alias) for c in batch)
            result = h.run(branch, ["--qa-watch-writes", f"{addresses}@{h.start}:{h.end}"], "watch")
            if result["exit"]:
                for c in batch:
                    c["watch_exit"] = result["exit"]
                continue
            for line in Path(result["log"]).read_text(errors="replace").splitlines():
                if "QAWRITE " not in line:
                    continue
                vb, addr, before, after, rva, pc, sp = line.split("QAWRITE ")[1].split()
                idx = bisect_right(rvas, int(rva, 16)-1)-1
                symbol = names[idx] if idx >= 0 else ""
                m = re.search(r"(?:fn|txj|gx|xg|tx)_([0-9a-fA-F]{8})", symbol)
                guest = int(pc, 16) or (int(m[1], 16) if m else 0)
                for c in batch:
                    address = int(addr, 16)
                    width = 1 if address & 1 else 2 if address & 2 else 4
                    bits = int(c["type"][1])*8
                    shift = 0 if h.console in ("dreamcast", "xbox") else width*8-bits
                    change = (int(before, 16) ^ int(after, 16)) >> max(0, shift)
                    if int(c["address"], 16) == (address ^ alias) and change & ((1 << bits)-1):
                        w = dict(vblank=int(vb), watched=addr, old=before, new=after, rva=rva, symbol=symbol,
                                 guest_pc=hex(guest) if guest else None)
                        if len(c.setdefault("writes", [])) < 16:
                            c["writes"].append(w)
                        if guest and "writer" not in c:
                            c["writer"] = w
