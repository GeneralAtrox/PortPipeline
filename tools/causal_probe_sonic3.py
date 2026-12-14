"""Discover motion, charge and pickup candidates from Sonic 3 USA input responses.

Nearest existing: targets/genesis_m68k/build.py - verifies replay parity without causal interventions.
The only game priors here are the input route, motion models, and the HUD observation area.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from causal_probe import Field, Override, Prediction, motion, probe
from causal_probe_genesis import Genesis, build_runner

RIGHT, DOWN, B, START = 8, 2, 16, 128
BOOT = bytes(START if i < 600 and 60 <= i % 120 < 70 else 0 for i in range(2201))
ROUTES = {
    "jump": (BOOT, [B]*4 + [0]*50),
    "run_right": (BOOT, [RIGHT]*45),
    "spin_dash": (BOOT, [DOWN]*6 + [DOWN+B]*2 + [DOWN]*4 + [DOWN+B]*2 + [DOWN]*4 + [0]*26),
    "ring_pickup": (BOOT + bytes([RIGHT])*145, [RIGHT]*68),
}


def stores(trace, tick, field):
    return [w for w in trace.frames[tick].writes if w.address == field.address and w.size == field.size]


def pickup_candidates(adapter, a, b, delta):
    # A pickup counter advances in unit steps, once per exclusive call.
    # Test in execution order. A second counter can have the exact same series.
    exclusive = {int(r["pc"], 16) for r in delta.calls if r["exclusive"]}
    for f in delta.fields:
        if f.size != 2:
            continue
        x, y = f.series(adapter, a), f.series(adapter, b)
        if len(set(x)) != 1 or y[-1]-y[0] < 2 or any(j-i not in (0, 1) for i, j in zip(y, y[1:])):
            continue
        increments = [i for i in range(1, len(y)) if y[i] != y[i-1]]
        events = [stores(b, i, f) for i in increments]
        if any(len(e) != 1 or e[0].caller not in exclusive for e in events):
            continue
        w = events[0][0]
        if all(e[0].pc == w.pc for e in events):
            yield Prediction(Override(increments[0], w, w.value+5), f, 66, 5, (65, 36, 95, 56), 4)


def candidates(name, adapter, a, b, delta):
    if name == "ring_pickup":
        yield from pickup_candidates(adapter, a, b, delta)
        return
    pairs = motion(adapter, b, delta)
    if not pairs:
        return
    hits, pos, vel, _ = pairs[0]
    if name == "jump":
        for w in stores(b, 1, vel):
            v = vel.series(adapter, b, True)[1]
            if v < 0 and w.value == v % (1 << (8*vel.size)):
                yield Prediction(Override(1, w, (v*3//2) % (1 << (8*vel.size))), pos, 25, -5 << 16,
                                 min_pixels=100)
    elif name == "run_right":
        # Prefer the upstream acceleration store over a downstream copy of the velocity.
        tied = {v for h, p, v, _ in pairs if (h, p) == (hits, pos)}
        for w in b.frames[16].writes:
            if Field(w.address, w.size) in tied and w.value:
                yield Prediction(Override(16, w, 4*w.value), pos, 27, 15 << 16, min_pixels=100)
    else:
        # Second tap causes an impulse which decays while Down remains held.
        for f in delta.fields:
            if f.size != 2 or abs(f.address-pos.address) > 64:
                continue
            v = f.series(adapter, b)
            if any(v[:13]) or not all(v[i] > v[i+1] > 0 for i in range(13, 18)):
                continue
            for w in stores(b, 13, f):
                if w.value == v[13] and w.value <= 16383:
                    yield Prediction(Override(13, w, w.value*4), pos, 26, 4 << 16, min_pixels=100)


def evidence(name, adapter, traces, delta, result):
    """Keep related fields and call context separate from verified interventions."""
    a, b, c = traces
    target = result["intervention"]
    tick = target["tick"]
    source = Field(int(target["address"], 16), target["size"])
    event = next(w for w in stores(b, tick, source) if w.pc == int(target["pc"], 16))
    fields = {source: "pickup counter u16" if name == "ring_pickup" else "charge u8.8"}
    pairs = motion(adapter, b, delta)
    if name != "ring_pickup":
        hits, pos, vel, _ = pairs[0]
        fields[pos] = "position 16.16"
        for h, p, v, _ in pairs:
            if (h, p) == (hits, pos):
                fields[v] = "speed s8.8"
        # A flag that switches on at trigger, stays set, and clears at landing/release.
        for f in delta.fields:
            if f.size != 1 or abs(f.address-pos.address) > 64 or name == "run_right":
                continue
            v = f.series(adapter, b)
            trigger = 1 if name == "jump" else 7
            if v[0] or not v[trigger] or not any(w.caller == event.caller for w in stores(b, trigger, f)):
                continue
            if name == "spin_dash" and v[7:19] == [1]*12 and not v[19]:
                fields[f] = "charge flag"
            if name == "jump" and v[1] == v[25] and not v[-1]:
                fields[f] = "air-state candidate"
    output = {}
    for f, label in sorted(fields.items()):
        sites = {}
        for i in range(1, len(b.frames)):
            for w in stores(b, i, f):
                sites.setdefault(hex(w.pc), dict(first=i, call=hex(w.caller) if w.caller else None))
        output[hex(f.address)] = dict(role=label, size=f.size, writers=sites,
                                      series=[f.series(adapter, tr, "s8.8" in label) for tr in traces])
    return dict(order=["control", "action", "perturbed"], fields=output,
                motion=[dict(matches=h, position=hex(p.address), velocity=hex(v.address),
                             sample="current" if lag else "previous",
                             position_fraction=p.size*4, velocity_fraction=v.size*4)
                        for h, p, v, lag in pairs])


def write_json(path, data):
    path.write_text(json.dumps(data, sort_keys=True, separators=(",", ":"))+"\n", encoding="utf-8")


def experiment(adapter, out=None):
    verified = {}
    for name, (checkpoint, inputs) in ROUTES.items():
        traces, delta, result, rejected = probe(adapter, checkpoint, inputs,
                                               lambda *args: candidates(name, *args))
        print(name, result, "rejected", len(rejected), flush=True)
        if out:
            folder = out/name
            folder.mkdir(exist_ok=True)
            write_json(folder/"discovery.json", dict(**delta.export(gap=3), rejected=rejected))
        if result is None:
            continue
        if out:
            from dpimg import Image
            context = evidence(name, adapter, traces, delta, result)
            write_json(folder/"trajectory.json", context)
            for branch, tr in zip(context["order"], traces):
                frame = tr.frames[result["tick"]]
                Image.frombytes("RGB", (adapter.width, adapter.height), frame.rgb).save(
                    str(folder/(branch+".png")))
            start = traces[0].frames[0]
            Image.frombytes("RGB", (adapter.width, adapter.height), start.rgb).save(str(folder/"before.png"))
            result["intervention"]["type"] = context["fields"][result["intervention"]["address"]]["role"]
            result["observable"]["type"] = context["fields"][result["observable"]["address"]]["role"]
            result.update(checkpoint_frames=len(checkpoint), checkpoint_sha256=sha256(start.ram+start.rgb).hexdigest(),
                          inputs=inputs, evidence=name+"/trajectory.json")
        verified[name] = result
    return verified


def main():
    parser = argparse.ArgumentParser(description="Probe four Sonic 3 USA actions. Use an x64 MSVC prompt "
                                     "to build both runners, or supply an existing GEN_CAUSAL native runner.")
    parser.add_argument("--rom", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path, help="private proof directory")
    parser.add_argument("--runner", type=Path, help="skip compilation and interpreter parity comparison")
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"port/tools"))
    args.out.mkdir(exist_ok=True, parents=True)
    (args.out/"causal_map.json").unlink(missing_ok=True)
    with TemporaryDirectory(dir=args.out) as tmp:
        work = Path(tmp)
        reference = None
        if not args.runner:
            reference = Genesis(args.rom, build_runner(args.rom, work, False), work, recording=True)
            experiment(reference)
        native = Genesis(args.rom, args.runner or build_runner(args.rom, work, True), work)
        verified = experiment(native, args.out)
        if reference and reference.digests != native.digests:
            raise RuntimeError("interpreter and translated capture hashes differ")
        write_json(args.out/"causal_map.json", dict(rom_sha256=sha256(native.data).hexdigest(),
                   parity=bool(reference), actions=verified))
        write_json(args.out/"captures.json", native.digests)
        if verified.keys() != ROUTES.keys():
            raise SystemExit("one or more actions unverified")
