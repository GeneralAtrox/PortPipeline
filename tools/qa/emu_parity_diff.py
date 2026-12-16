"""Compare a phangrade.emu_export.v1 bundle with a bundle or native capture directory.

Nearest existing: port/tools/replay_compare.py - compares frame hashes without page deltas or geometry.
Exit 0 for parity, 1 for divergence, 2 for an invalid or incomplete capture.
"""
import argparse
from decimal import Decimal
import json
import math
from pathlib import Path
import re
import struct
import sys
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "port" / "tools"))
DRAW = struct.Struct("<4sIIHHIIHHIHHIQ")
PACKET = struct.Struct("<IHHII")



def require(ok, message):
    if not ok:
        raise ValueError(message)


def rows(path):
    with path.open(encoding="utf-8-sig") as stream:
        for line in stream:
            yield json.loads(line)


def meta(root):
    doc = json.loads((root / "meta.json").read_text(encoding="utf-8-sig"))
    require(doc["schema"] == "phangrade.emu_export.v1" and doc["complete"] is True
            and doc["dropped_events"] == 0, f"{root}: incomplete or dropped events")
    return doc


def first(a, b, path=""):
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(a.keys() | b.keys()):
            if k not in a or k not in b or a[k] != b[k]:
                return first(a.get(k), b.get(k), f"{path}.{k}".lstrip("."))
    if isinstance(a, list) and isinstance(b, list):
        for i, (x, y) in enumerate(zip(a, b)):
            if x != y:
                return first(x, y, f"{path}[{i}]")
    return path


def page_stream(root, regions):
    with (root / "ram4k_pages.bin").open("rb") as f:
        magic, version, count = struct.unpack("<8sII", f.read(16))
        require((magic, version, count) == (b"PRAM4K01", 1, len(regions)), "invalid RAM header")
        state = {}
        while packet := f.read(16):
            vb, rid, mode, n, _ = PACKET.unpack(packet)
            limit = regions[rid]["page_count"]
            require(0 < limit <= 1048576 and n <= limit and mode in (0, 1), "invalid RAM packet")
            if not mode:
                require(n == limit, "short baseline")
                state[rid] = list(struct.unpack(f"<{n}Q", f.read(n*8)))
            else:
                require(rid in state, "delta before baseline")
                payload = f.read(n*12)
                require(len(payload) == n*12, "short RAM delta")
                for i, h in struct.iter_unpack("<IQ", payload):
                    require(i < limit, "invalid page index")
                    state[rid][i] = h
            yield (vb, rid), state[rid], f.tell() - 16 - n*(12 if mode else 8), 16 + n*(12 if mode else 8)


def canonical_audio(row):
    data = row.get("audio") or {}
    aliases = {"samples_this_vblank": "samples", "pcm_vblank_digest": "pcm_fnv1a64"}
    return {key: data[key] if key in data else data[aliases[key]]
            for key in ("samples_this_vblank", "samples_total", "pcm_vblank_digest")
            if key in data or aliases.get(key) in data}


def simulation(roots, doc, note, audio_only=False):
    def timeline(root):
        data = {}
        for r in rows(root / "vblank_digests.jsonl"):
            v = r.pop("vblank")
            require(v > 0 and v not in data, "invalid or duplicate vblank")
            require(set(r) & {"cpu_digest", "fpu_simd_digest", "ram4k", "audio"}, "no digests")
            data[v] = r
        require(data, "empty digest stream")
        return data
    a, b = map(timeline, roots)
    for v in sorted(a.keys() | b.keys()):
        if v not in a or v not in b:
            note(v, "missing_digest")
            continue
        x, y = a[v], b[v]
        xa, ya = canonical_audio(x), canonical_audio(y)
        for field in sorted(xa.keys() & ya.keys()):
            if xa[field] != ya[field]:
                note(v, "audio_state", field=field)
        if audio_only:
            continue
        for key in ("emu_tick", "pc", "cpu_digest", "fpu_simd_digest", "pad0", "regs_full"):
            if key == "emu_tick" and key not in y:
                continue
            if key == "regs_full" and (not x.get(key) or not y.get(key)):
                continue
            if x.get(key) != y.get(key):
                note(v, key, field=first(x.get(key), y.get(key), key))
        if "ram4k" in x and "ram4k" in y:
            require(x["ram4k"]["region_id"] == y["ram4k"]["region_id"], f"RAM regions at {v}")
        if x.get("ram4k", {}).get("xor_fold_digest") != y.get("ram4k", {}).get("xor_fold_digest"):
            note(v, "ram_fold")
    if audio_only or not any("ram4k" in r for r in a.values()):
        return
    regions = {m["region_id"]: m for m in doc["memory_regions"]}
    streams = [page_stream(root, regions) for root in roots]
    for v in sorted(a.keys() | b.keys()):
        maps = []
        for stream, timeline_data in zip(streams, (a, b)):
            info = timeline_data.get(v, {}).get("ram4k")
            if info is None:
                continue
            packet = next(stream, None)
            require(packet and packet[0] == (v, info["region_id"]) and
                    packet[2:] == (info["bin_offset"], info["bin_bytes"]), f"RAM index at {v}")
            maps.append(packet[1])
        if len(maps) == 2 and maps[0] != maps[1]:
            region = regions[a[v]["ram4k"]["region_id"]]
            base = int(region.get("guest_virt_base", region.get("guest_phys_base", "0")), 0)
            pages = [i for i, (x, y) in enumerate(zip(*maps)) if x != y]
            note(v, "ram4k", page_indices=pages, addresses=[f"0x{base+i*4096:08x}" for i in pages])
    require(all(next(s, None) is None for s in streams), "unindexed RAM packet")


def geometry(root):
    with (root / "bones_or_verts.bin").open("rb") as f:
        magic, version, console, *_ = struct.unpack("<8s6I", f.read(32))
        require(magic == b"PGEOM001" and version == 1 and 1 <= console <= 4, "invalid geometry header")
        while raw := f.read(48):
            magic, vb, n, topo, flags, nm, pre, stride, slots, post, step, ix, count, digest = DRAW.unpack(raw)
            require(magic == b"PDRW" and topo <= 4 and (not post or step == 8) and ix in (0, 2, 4), "bad PDRW")
            mat = (slots*2+15) & ~15
            start = mat + nm*4 + ((ix*count+15) & ~15) + pre*stride*4
            size = start + post*32
            require(size <= 1 << 28, "oversized PDRW")
            data = f.read(size)
            require(len(data) == size, "truncated PDRW")
            f.seek(-size % 16, 1)
            points, invalid = [], any(not math.isfinite(x) for x, in struct.iter_unpack("<f", data[mat:mat+nm*4]))
            for x, y, z, w, u, t, _, _ in struct.iter_unpack("<6fII", memoryview(data)[start:]):
                invalid |= not all(map(math.isfinite, (x, y, z, w, u, t)))
                points.append((x, y) if flags & 64 or not w else (x/w, y/w))
            def flat(i):
                (x, y), (u, v), (p, q) = points[i:i+3]
                return (u-x)*(q-y) == (v-y)*(p-x)
            collapsed = post >= 3 and topo <= 2 and all(flat(i) for i in range(0, post-2, 3 if topo == 0 else 1))
            yield (vb, n), (raw, data, mat, nm, start, invalid, collapsed)


def compare_geom(roots, note, report):
    from itertools import zip_longest
    for a, b in zip_longest(*(geometry(root) for root in roots)):
        if not a or not b or a[0] != b[0]:
            v, n = min(r[0] for r in (a, b) if r)
            note(v, "geometry_order", draw=n)
            return
        (v, n), (head, x, mat, nm, start, bad, flat) = a
        other, y, *_, nan, collapsed = b[1]
        for kind, ref, port in (("nan_inf", bad, nan), ("collapsed", flat, collapsed)):
            if ref or port:
                report["anomalies"].append(dict(vblank=v, draw=n, kind=kind, reference=ref, native=port))
                note(v, kind, draw=n)
        if head != other or x != y:
            i = next((i for i, pair in enumerate(zip(x, y)) if pair[0] != pair[1]), min(len(x), len(y)))
            where = {"payload_byte": i}
            if mat <= i < mat+nm*4:
                where.update(matrix_row=(i-mat)//16, lane=(i-mat)//4 % 4)
            if start <= i < len(x):
                where.update(vertex=(i-start)//32, lane=(i-start)//4 % 8)
            note(v, "geometry", draw=n, **where)


def compare_draws(roots, doc, note):
    def load(root):
        path = root / "draws.jsonl"
        result = {}
        captures = doc.get("vblanks_captured", [])
        for r in rows(path if path.exists() else root / "frame.jsonl"):
            vb = r.pop("vblank", captures[0] if len(captures) == 1 else None)
            key = vb, r.pop("n")
            require(vb and key not in result, "ambiguous draw timeline")
            r.pop("geom_ref", None)
            result[key] = r
        require(result or doc.get("snapshot_tier") == 2, "empty draw stream")
        return result
    a, b = map(load, roots)
    if any(all(r.get("k", "draw") == "draw" for r in data.values()) for data in (a, b)):
        def only_draws(data):
            skipped, result = {}, {}
            for (v, n), row in sorted(data.items()):
                if row.get("k") in ("present", "skip"):
                    skipped[v] = skipped.get(v, 0) + 1
                    continue
                result[v, n - skipped.get(v, 0)] = row
            return result
        if any(r.get("k") in ("present", "skip") for data in (a, b) for r in data.values()):
            a, b = map(only_draws, (a, b))
    for key in sorted(a.keys() | b.keys()):
        x, y = a.get(key, {}), b.get(key, {})
        if not (roots[1] / "draws.jsonl").exists():
            x = {k: val for k, val in x.items() if k not in {"render_gen", "ext", "owner_pc", "rig"} or k in y}
        if x != y:
            note(key[0], "draw", draw=key[1], field=first(x, y), owner_pc=x.get("owner_pc"))
        if x.get("nan_inf") or y.get("nan_inf"):
            note(key[0], "nan_inf", draw=key[1])
        rig = y.get("rig", {})
        if rig.get("tri_total", 0) and rig.get("tri_total") == rig.get("tri_zero_area"):
            note(key[0], "collapsed", draw=key[1])


def frames(root):
    result = {}
    for p in ((root / "frames") if (root / "frames").is_dir() else root).glob("*.png"):
        match = re.fullmatch(r"(?:vblank_|frame_|f)(\d+)", p.stem)
        if match:
            v = int(match[1])
            if v in result and (p.samefile(result[v]) or p.read_bytes() == result[v].read_bytes()):
                continue
            require(v not in result, f"duplicate frame {v}")
            result[v] = p
    require(result, f"{root}: no frames")
    return result


def pixels(path):
    from dpimg import Image
    im = Image.open(str(path)).convert("RGB")
    return im.size, im.tobytes()


def audio(roots, note, report):
    def read(path):
        with wave.open(str(path), "rb") as w:
            require((w.getnchannels(), w.getsampwidth()) == (2, 2), "expected stereo s16le")
            data = w.readframes(w.getnframes())
            require(len(data) == 4*w.getnframes() > 0, "short PCM")
            return w.getframerate(), data
    paths = [root / "audio.wav" for root in roots]
    (rate, a), (hz, b) = map(read, paths)
    report["audio"] = dict(reference_frames=len(a)//4, native_frames=len(b)//4, exact=(rate, a) == (hz, b))
    if rate != hz or a != b:
        import audio_oracle
        i = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b))) // 4
        report["audio"]["first_sample"] = i
        if min(len(a)/rate, len(b)/hz) >= 1 and any(a) and any(b):
            score = audio_oracle.compare(paths[1], paths[0], rate, len(a)//4)
            report["audio"]["oracle"] = score
            if not score["failed"] and abs(score["lag_ms"]) < 1:
                return
        timeline = roots[0] / "vblank_digests.jsonl"
        vb = next((r["vblank"] for r in rows(timeline) if r.get("audio", {}).get("samples_total", 0) > i),
                  None) if timeline.exists() else None
        note(vb, "pcm", sample=i)


def page_symbols(path, pages):
    """Index address-name maps or Ghidra JSON symbols by guest page."""
    require(path.is_file(), f"missing symbol map {path}")
    if path.suffix.lower() == ".json":
        entries = json.loads(path.read_text(encoding="utf-8-sig"))
        if isinstance(entries, dict):
            entries = entries.get("symbols", entries.get("functions", entries))
        if isinstance(entries, dict):
            entries = [{"address": k, "name": v} for k, v in entries.items()]
        def address(item):
            v = item.get("address", item.get("entry", item.get("addr")))
            return int(v, 16) if isinstance(v, str) else int(v)
        symbols = {address(item): item["name"] for item in entries}
    else:
        from perf_late import read_symbols
        symbols = read_symbols(path)
    wanted = set(pages)
    return {f"0x{addr:08x}": name for addr, name in symbols.items() if f"0x{addr & ~4095:08x}" in wanted}


def clocks_match(a, b):
    key = "nominal_samples_per_vblank"
    if not (isinstance(a, dict) and isinstance(b, dict) and key in a and key in b):
        return a == b
    left, right = a.copy(), b.copy()
    x, y = left.pop(key), right.pop(key)
    # Compare reported decimal values inclusively, even at the 0.005 boundary.
    return (left == right and type(x) in (int, float) and type(y) in (int, float)
            and math.isfinite(x) and math.isfinite(y)
            and abs(Decimal(str(x)) - Decimal(str(y))) <= Decimal("0.005"))


def compare(reference, native, mode="all", symbols=None):
    roots = Path(reference), Path(native)
    bare_passes = mode == "passes" and not (roots[0] / "meta.json").exists()
    doc = {} if bare_passes else meta(roots[0])
    if not bare_passes and (roots[1] / "meta.json").exists():
        other = meta(roots[1])
        require(clocks_match(doc.get("clocks"), other.get("clocks")), "unmatched clocks")
        for key in ("console", "memory_regions"):
            if key == "memory_regions" and mode not in ("all", "sim"):
                continue
            require(doc.get(key) == other.get(key), f"unmatched {key}")
        for group, key in (("media", "game_id"), ("media", "disc_header_sha256"), ("determinism", "rtc_seed")):
            require(doc.get(group, {}).get(key) == other.get(group, {}).get(key), f"unmatched {key}")
    report = {"anomalies": [], "differences": {}, "checked": []}
    differences = report["differences"]

    def note(vb, kind, **details):
        differences.setdefault(kind, dict(vblank=vb, **details))

    modes = {"sim": "vblank_digests.jsonl", "draws": "draws.jsonl", "geom": "bones_or_verts.bin",
             "frames": "frames", "audio": "audio.wav"}
    selected = [k for k, path in modes.items() if (roots[0] / path).exists()] if mode == "all" else [mode]
    if mode == "all" and doc.get("exports_enabled"):
        enabled = set(doc["exports_enabled"])
        kinds = {"sim": {"cpu", "ram4k", "audio"}, "frames": {"frames"}, "draws": {"draws", "geom"},
                 "geom": {"geom"}, "audio": {"audio"}}
        selected = [k for k in modes if kinds[k] & enabled]
        if "ram4k" in enabled:
            require((roots[0] / "ram4k_pages.bin").is_file(), "missing RAM pages")
    if mode == "all":
        if all((p / "passes").is_dir() for p in roots):
            selected.append("passes")
        if "geom" in selected and not (roots[1] / modes["geom"]).exists():
            selected.remove("geom")
            report["skipped"] = {"geom": "native geometry unavailable"}
    require(selected, "no comparable streams")
    for kind in selected:
        if kind == "sim":
            simulation(roots, doc, note, audio_only=doc.get("snapshot_tier") == 2)
        elif kind == "draws":
            compare_draws(roots, doc, note)
        elif kind == "geom":
            compare_geom(roots, note, report)
        elif kind == "passes":
            if __package__:
                from .emu_pass_diff import compare_passes
            else:
                from emu_pass_diff import compare_passes
            compare_passes(roots, note, report, pixels)
        elif kind == "frames":
            a, b = map(frames, roots)
            require(set(doc.get("vblanks_captured", a)) == set(a), "reference PNG inventory")
            for v in sorted(a.keys() | b.keys()):
                if v not in a or v not in b:
                    note(v, "frame", missing="native" if v in a else "reference")
                    continue
                (size, x), (other, y) = pixels(a[v]), pixels(b[v])
                if size != other:
                    note(v, "frame", reference_size=size, native_size=other)
                elif x != y and "frame" not in differences:
                    delta = [abs(i-j) for i, j in zip(x, y) if i != j]
                    note(v, "frame", differing_channels=len(delta), max_channel_delta=max(delta))
        elif kind == "audio":
            audio(roots, note, report)
            if "audio_total_frames" in doc:
                require(report["audio"]["reference_frames"] == doc["audio_total_frames"], "WAV length vs metadata")
            if mode == "audio" and all((p / modes["sim"]).exists() for p in roots):
                simulation(roots, doc, note, True)
        report["checked"].append(kind)
    vs = [d["vblank"] for d in differences.values() if d["vblank"] is not None]
    report.update(parity=not differences, first_diverging_vblank=min(vs, default=None))
    if "ram4k" in differences:
        report["diverging_pages"] = differences["ram4k"]["addresses"]
        if symbols:
            report["page_symbols"] = page_symbols(Path(symbols), report["diverging_pages"])
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("native", type=Path)
    parser.add_argument("--mode", choices=("all", "sim", "draws", "geom", "frames", "audio", "passes"), default="all")
    parser.add_argument("--symbols", type=Path, help="guest address map or Ghidra JSON")
    args = parser.parse_args()
    try:
        result = compare(args.reference, args.native, args.mode, args.symbols)
    except (ValueError, KeyError, TypeError, OSError, EOFError, RuntimeError, wave.Error, struct.error) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))
    sys.exit(0 if result["parity"] else 1)
