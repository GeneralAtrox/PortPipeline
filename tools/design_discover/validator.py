"""Causal screening and replicated, directed checks with retail as a negative control.
Nearest existing: causal_probe.py - does not require a live Lua callback or repeated dose responses.
"""
import math
from pathlib import Path
import struct
from . import ram_scanner, synth_lua


def fmt(c, order):
    return (">" if order == "big" else "<")+dict(f4="f", s2="h", u2="H", u1="B", u4="I", s4="i")[c["type"]]


def series(run, c, order):
    addr = int(c["address"], 16)
    word = bytearray(32)
    values = []
    for vb, rows in ram_scanner.frames(run["trace"]):
        for row in rows[rows["addr"] == addr & ~31]:
            word[:] = bytes(a^int(b) for a, b in zip(word, row["xor"]))
        values.append((vb, struct.unpack_from(fmt(c, order), word, addr % 32)[0]))
    if [t for t, _ in values] != c["ticks"]:
        raise ValueError("incomplete or shifted replay")
    return [v for _, v in values]


def metric(c, values):
    if c["label"].startswith(synth_lua.DELTA):
        return values[-1]-values[0]
    return sum(values[1:])/max(1, len(values)-1)


def combat(c):
    return c["label"].startswith(synth_lua.COMBAT_DELTA)


def unit(c, x):
    """A whole-number combat field whose first change is one step (a life, a single heart): 0% and 200% are its doses."""
    i = next((j for j in range(1, len(x)) if x[j] != x[j-1]), 1)
    return c["type"] != "f4" and combat(c) and abs(x[i]-x[i-1]) == 1


def signature(run):
    return run["ram"], run["rgb"]


def good(run, vm=False):
    return bool(run["exit"] == 0 and run["ram"] and run["radar_frames"] and not run["disabled"]
                and (not vm or run["vm_started"]))


def lag_source(run, c, order, console):
    """Reject a delayed copy if a different field leads at least two transitions."""
    import numpy as np
    base, mb = ram_scanner.BANKS[console]
    width = int(c["type"][1])
    dtype = np.dtype((">" if order == "big" else "<")+c["type"].replace("s", "i"))
    raw = np.dtype("u"+str(width))
    values = np.asarray(c["series"], dtype=dtype).view(raw)
    ram = np.zeros(mb << 20, np.uint8)
    cells = ram.view(raw)
    target = (int(c["address"], 16)-base)//width
    pending = {lag: None for lag in (1, 2, 3, 4)
               if np.count_nonzero(np.diff(values[lag:])) >= 2}
    for i, (_, rows) in enumerate(ram_scanner.frames(run["trace"])):
        blocks = (rows["addr"]-base)//32
        ram.reshape(-1, 32)[blocks] ^= rows["xor"]
        for lag, ids in list(pending.items()):
            if i+lag >= len(values):
                continue
            if ids is None:
                # Search only changed words on the first transition, even
                # when the series starts with a long run of zeroes.
                if i == 0 or values[i+lag] == values[i+lag-1]:
                    continue
                delta = rows["xor"].copy().view(raw).reshape(-1)
                changed = np.flatnonzero(delta != 0)
                stride = 32//width
                ids = blocks[changed//stride].astype(np.int64)*stride + changed%stride
                before = cells[ids] ^ delta[changed]
                ids = ids[(ids != target) & (before == values[i+lag-1])]
            pending[lag] = ids[cells[ids] == values[i+lag]]
    for lag, ids in pending.items():
        if ids is not None and ids.size:
            return dict(address=hex(base+int(ids[0])*width), lag=lag)


def tier1(h, run, c, order):
    # Inject once, after the first observed transition. A mirror overwritten on
    # the next tick, or a changed byte with no visible response, cannot pass.
    x = c["series"]
    i = next((j for j in range(1, len(x)-3) if x[j] != x[j-1]), 1)
    tick = c["ticks"][i]
    checks = {}
    for p in (100, 0, 200) if unit(c, x) else (100, 50, 200):
        before = x[i-1] if c["label"].startswith(synth_lua.DELTA) else 0
        y = before+(x[i]-before)*p/100
        if c["type"] != "f4":  # a loss or gain is cut toward zero, as the callback's scale_i does
            y = before+int((x[i]-before)*p/100) if combat(c) else math.floor(y)
        try:
            raw = struct.pack(fmt(c, order), y)
        except (OverflowError, struct.error):
            checks[str(p)] = dict(passed=False, reason="dose exceeds field range")
            return dict(checks, passed=False, reason="dose exceeds field range")
        if p != 100 and raw == struct.pack(fmt(c, order), x[i] if c["type"] == "f4" else int(x[i])):
            return dict(checks, passed=False, reason="no representable change")
        r = h.run(c["branch"], ["--qa-ram", f"{c['address']}=hex:{raw.hex()}@{tick}"], "probe")
        row = checks[str(p)] = dict(exit=r["exit"], healthy=good(r))
        if not good(r):
            return dict(checks, passed=False, reason="probe failed")
        vals = series(r, c, order)
        row["poke_logged"] = "qa: --qa-ram " in Path(r["log"]).read_text(errors="replace")
        row["rgb_changed"] = bool(run["rgb"] and r["rgb"] and r["rgb"] != run["rgb"])
        row["retail_match"] = signature(run) == signature(r)
        row["persistent"] = any(a != b for a, b in zip(vals[i+2:], x[i+2:]))
        row["passed"] = row["poke_logged"] and (row["retail_match"] if p == 100 else
                                                row["rgb_changed"] and row["persistent"] and vals[i] != x[i])
        if p == 100 and not row["passed"]:
            return dict(checks, passed=False, reason="placebo mismatch or no persistent visible effect")
    passed = all(r["passed"] for r in checks.values())
    if passed:
        copy = lag_source(run, c, order, h.console)
        if copy:
            return dict(checks, passed=False, reason="lagged copy", leader=copy)
    return dict(checks, passed=passed)


STEPS = 8


def steps(reference, dosed):
    """A displacement's dose response: its per-tick step against the 100% trial over the first STEPS
    moving ticks, before closed-loop play (camera-relative heading, collisions) bends the paths apart.
    A field the game re-derives from its own last value snaps back after one tick and fails here."""
    import numpy as np
    a, b = np.diff(reference), np.diff(dosed)
    moving = np.flatnonzero(a)[:STEPS]
    return float(np.median(b[moving]/a[moving])) if len(moving) == STEPS else math.nan


def directed(reference, low, high):
    if not all(map(math.isfinite, (reference, low, high))) or abs(reference) < 1e-6:
        return False
    return .35 <= low/reference <= .65 and 1.7 <= high/reference <= 2.3


def first_event_delta(reference, dosed):
    """The dosed run's change over the reference's first burst of change (one tick for a hit, many for a drain), as a
    ratio of the reference's: a later hit, or a floor at zero, cannot bend it."""
    i0 = next((j for j in range(1, len(reference)) if reference[j] != reference[j-1]), None)
    if i0 is None:
        return math.nan
    i1 = i0
    while i1+1 < len(reference) and reference[i1+1] != reference[i1]:
        i1 += 1
    i1 = min(i1+2, len(reference)-1)  # two ticks to settle
    ref = reference[i1]-reference[i0-1]
    return (dosed[i1]-dosed[i0-1])/ref if ref else math.nan


def directed_discrete(low, high):
    return math.isfinite(low) and math.isfinite(high) and abs(low) <= .15 and 1.7 <= high <= 2.3


def trial(h, run, branch, keys, path, p, script, probe):
    """Two replicates of one branch with the setting(s) `keys` at p%; probe(trial) gives each field's series, if healthy."""
    path.write_text("local Balance = {"+", ".join(f"{k}={p}" for k in keys)+"}\n"+script, encoding="utf-8")
    trials = [h.run(branch, ["--mod", str(path)], "mod") for _ in range(2)]
    row = dict(exits=[r["exit"] for r in trials], vm_started=all(r["vm_started"] for r in trials),
               disabled=any(r["disabled"] for r in trials), healthy=all(good(r, True) for r in trials))
    row["deterministic"] = row["healthy"] and signature(trials[0]) == signature(trials[1])
    row["retail_match"] = bool(run["rgb"] and signature(trials[0]) == signature(run))
    if row["healthy"]:
        row["visible"] = bool(trials[0]["rgb"] and run["rgb"] != trials[0]["rgb"])
    return row, trials


def written(trials, c):
    return all(("."+synth_lua.fkey(c)+" ") in Path(r["log"]).read_text(errors="replace") for r in trials)


def tier2(h, run, c, order, script):
    checks, effects, traces = {}, {}, {}
    x = c["series"]
    doses = (100, 0, 200) if unit(c, x) else (100, 50, 200)
    for p in doses:
        row, trials = trial(h, run, c["branch"], [synth_lua.key(c)], h.work/f"{synth_lua.key(c)}_{p}.lua", p, script, None)
        checks[str(p)] = row
        if not row["healthy"]:
            continue
        values = traces[p] = series(trials[0], c, order)
        row["effect"] = effects[p] = metric(c, values)
        row["callback_write"] = written(trials, c)
    if len(traces) == 3 and combat(c):
        ratios = {str(p): first_event_delta(traces[100], traces[p]) for p in doses}
    elif len(traces) == 3 and c["label"].startswith(synth_lua.DELTA):
        # Net displacement is not proportional on a curved path; the step it scales is.
        ratios = {str(p): steps(traces[100], traces[p]) for p in doses}
    else:
        ratios = {str(p): effects[p]/effects[100] for p in effects if effects.get(100)}
    low = str(doses[1])
    ok = len(ratios) == 3 and (directed_discrete(ratios[low], ratios["200"]) if doses[1] == 0 else directed(1.0, ratios["50"], ratios["200"]))
    verified = ok and checks["100"]["retail_match"] and all(row["deterministic"] for row in checks.values())
    verified = verified and all(checks[p].get("visible", False) and checks[p].get("callback_write", False) for p in (low, "200"))
    return dict(checks, directed=ok, ratios=ratios, passed=verified)


def tier2_group(h, runs, group, order, script):
    """One slider over several axes: every axis is checked on the branch that moves it. A sibling that fails is dropped
    and the rest re-checked; the group fails only when its first axis does."""
    key, checks, traces = group["slider_key"], {}, {}
    for branch in dict.fromkeys(a["branch"] for a in group["axes"]):
        for p in (100, 50, 200):
            row, trials = trial(h, runs[branch], branch, [key], h.work/f"{key}_{branch}_{p}.lua", p, script, None)
            checks[f"{branch}:{p}"] = row
            if row["healthy"]:
                traces[branch, p] = trials
    keep, ratios = [], {}
    for ax in group["axes"]:
        b = ax["branch"]
        if not all((b, p) in traces for p in (100, 50, 200)):
            continue
        s = {p: series(traces[b, p][0], ax, order) for p in (100, 50, 200)}
        r = ratios[synth_lua.fkey(ax)] = {str(p): steps(s[100], s[p]) for p in (50, 200)}
        rows = [checks[f"{b}:{p}"] for p in (100, 50, 200)]
        if (directed(1.0, r["50"], r["200"]) and rows[0]["retail_match"] and all(w["deterministic"] for w in rows)
                and all(rows[i].get("visible") and written(traces[b, p], ax) for i, p in ((1, 50), (2, 200)))):
            keep.append(ax)
    if keep and keep[0] is group["axes"][0]:
        group["axes"] = keep
    return dict(checks, ratios=ratios, passed=bool(keep) and keep[0] is group["axes"][0])


def evaluate(h, runs, c, spec, script):
    result = dict(key=synth_lua.key(c), tier1=None, tier2=None, verified=False)
    try:
        run = runs[c["branch"]]
        if not good(run):
            raise ValueError("baseline failed")
        result["tier1"] = tier1(h, run, c, spec["endian"])
        if result["tier1"]["passed"]:
            if not c.get("writer"):
                raise ValueError("missing guest writer")
            if script is None:
                return result
            result["tier2"] = tier2(h, run, c, spec["endian"], script)
            result["verified"] = result["tier2"]["passed"]
    except (OSError, ValueError, OverflowError, struct.error) as e:
        result["error"] = str(e)
    return result
