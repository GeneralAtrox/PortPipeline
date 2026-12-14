"""Compare two or more regional ROMs, disc images or Xbox builds and write a public Markdown report and optional JSON.

Usage: python tools/region_diff.py USA.gba Europe.gba --census --out docs/USA_VS_EUROPE_DIFFERENCES.md
Use --label once per input to override the header labels. All pairs are compared in argument order.
Nearest existing: tools/census_diff.py - compares catalog revisions without reading game media or assets.
"""
import argparse
import itertools
import json
import re
import struct
import subprocess
import sys
from collections import Counter
from contextlib import ExitStack
from pathlib import Path

if __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parent))

from region_diff_assets import assets
from region_diff_model import BLOCK, byte_delta, mapped
from region_diff_nintendo import gamecube, gba


def read_media(stack, path, census=False):
    ext = path.suffix.lower()
    if path.is_dir() or ext in {".xex", ".xbe"}:
        from region_diff_xbox import xbox
        return xbox(path)
    if ext == ".gba":
        return gba(path, census)
    if ext in {".cue", ".gdi", ".bin", ".raw"}:
        from region_diff_sega import sega
        return sega(stack, path)
    if ext == ".rvz":
        return gamecube(stack, path, None)
    buf = mapped(stack, path)
    if ext == ".gcm" or buf[28:32] == b"\xc2\x33\x9f\x3d":
        return gamecube(stack, path, buf)
    if buf[:4] == b"SEGA":
        from region_diff_sega import sega
        return sega(stack, path)
    from region_diff_xbox import xbox
    return xbox(path, buf)


def integrity(a, b):
    if a.image is None or b.image is None or a.header.get("FST SHA-256") != b.header.get("FST SHA-256"):
        return None
    end = min(a.size, b.size)
    prefix = end
    for i in range(0, end, BLOCK):
        x, y = (m.image[i:min(end, i+BLOCK)] for m in (a, b))
        if x != y:
            prefix = i + next(j for j, (u, v) in enumerate(zip(x, y)) if u != v)
            break
    info = dict(common_prefix=prefix, size_delta=abs(a.size-b.size))
    smaller = min((a,b), key=lambda m: m.size)
    for name, file in smaller.files.items():
        if file.get("available") and file["offset"] <= prefix < smaller.size:
            matched = prefix - file["offset"]
            info["broken_file"] = dict(name=name, matching_prefix=matched,
                                       remaining=file["available"]-matched,
                                       absent=file["size"]-file["available"])
    return info


def sega_blocks(left, right):
    """Search aligned 32-byte reference blocks at every SH instruction boundary in the candidate."""
    reference = Counter(left[i:i+32] for i in range(0, len(left)-31, 32))
    unique = {block for block, n in reference.items() if n == 1}
    found = Counter()
    for i in range(0, len(right)-31, 2):
        block = right[i:i+32]
        if block in unique:
            found[block] += 1
    exact = {k for k, v in found.items() if v == 1}
    stationary = sum(left[i:i+32] in exact and left[i:i+32] == right[i:i+32]
                     for i in range(0, len(left)-31, 32))
    return dict(eligible=len(unique), matched=len(exact), stationary=stationary)


def executable(a, b):
    result = byte_delta(a.main, b.main, True)
    result["sections"] = {}
    left, right = (m.executable["sections"] for m in (a, b))
    for key in sorted(left.keys() & right.keys()):
        x, y = left[key], right[key]
        if "offset" in x and "offset" in y:
            chunks = [m.main[s["offset"]:s["offset"]+s["size"]] for m, s in ((a, x), (b, y))]
            result["sections"][key] = byte_delta(*chunks)["differing_bytes"]
        else:
            result["sections"][key] = "Same descriptor" if x == y else "Changed descriptor"
    if a.functions or b.functions:
        same = sum(a.functions[k] == b.functions[k] for k in a.functions.keys() & b.functions.keys())
        shared = sum((Counter(a.functions.values()) & Counter(b.functions.values())).values())
        result["functions"] = dict(left=len(a.functions), right=len(b.functions), same_address=same,
                                   exact=shared)
    if a.console in {"Dreamcast", "Sega Saturn"}:
        result["blocks"] = sega_blocks(a.main, b.main)
    if a.console == "GBA":
        result["header_bytes"] = byte_delta(a.main[:192], b.main[:192])["differing_bytes"]
        result["header_fields"] = [name for lo, hi, name in (
            (160, 172, "internal title"), (172, 176, "game code"), (176, 178, "maker code"),
            (188, 189, "version"), (189, 190, "checksum")) if a.main[lo:hi] != b.main[lo:hi]]
    return result


def compare(media, title=None, labels=None):
    if len(media) < 2 or len({m.console for m in media}) != 1:
        raise ValueError("Provide at least two inputs from the same console")
    if labels and len(labels) != len(media):
        raise ValueError("Supply one --label per input")
    regions = Counter(m.region for m in media)
    seen = Counter()
    for i, m in enumerate(media):
        seen[m.region] += 1
        suffix = f" {seen[m.region]}" if regions[m.region] > 1 else ""
        m.label = labels[i] if labels else m.region + suffix
    if len({m.label for m in media}) != len(media):
        raise ValueError("Labels must be distinct")
    pairs, cache = [], {}
    for a, b in itertools.combinations(media, 2):
        audio = [{t["number"]: t["sha256"] for t in m.tracks if t["kind"] == "Audio"} for m in (a, b)]
        audio_equal = sorted(k for k in audio[0].keys() & audio[1].keys() if audio[0][k] == audio[1][k])
        pairs.append(dict(left=a.label, right=b.label, executable=executable(a, b),
                          integrity=integrity(a, b), assets=assets(a, b, cache), audio_equal=audio_equal))
    return dict(title=title or media[0].header.get("Internal title") or "Regional comparison",
                console=media[0].console, builds=[m.public() for m in media], comparisons=pairs)


def main(argv=None):
    from region_diff_report import render
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("inputs", nargs="+", type=Path, help="ROM, ISO/GCM/RVZ, CUE/GDI, Xbox ISO, XBE/XEX or folder")
    parser.add_argument("--title", help="public game title")
    parser.add_argument("--label", action="append", help="public build name, repeated in input order")
    parser.add_argument("--census", action="store_true", help="compare recovered GBA instruction bodies")
    parser.add_argument("--out", type=Path, help="Markdown output (default docs/<REGIONS>_DIFFERENCES.md)")
    parser.add_argument("--json", type=Path, help="all paths, hashes and comparison details")
    args = parser.parse_args(argv)
    if len(args.inputs) < 2:
        parser.error("at least two inputs required")
    if args.census and any(p.suffix.lower() != ".gba" for p in args.inputs):
        parser.error("--census requires GBA inputs")
    try:
        with ExitStack() as stack:
            builds = [read_media(stack, p, args.census) for p in args.inputs]
            report = compare(builds, args.title, args.label)
        slug = "_VS_".join(re.sub(r"[^A-Z0-9]+", "_", m.label.upper()).strip("_") for m in builds)
        out = args.out or Path("docs", slug + "_DIFFERENCES.md")
        outputs = [(out, render(report))]
        if args.json:
            outputs.append((args.json, json.dumps(report, ensure_ascii=False, separators=(",", ":")) + "\n"))
        if len({p.resolve() for p, _ in outputs}) != len(outputs):
            raise ValueError("Choose separate Markdown and JSON paths")
        for path, _ in outputs:
            if path.suffix.lower() not in {".md", ".json"} or any(
                    path.resolve() == p.resolve() or p.resolve() in path.resolve().parents for p in args.inputs):
                raise ValueError("Choose .md and .json outputs outside the inputs")
        for path, body in outputs:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(body, encoding="utf-8")
            print(path)
    except (ValueError, OSError, IndexError, struct.error, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
