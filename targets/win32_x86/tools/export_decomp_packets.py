"""Export PASS Win32 reference packets from a prepared workspace, without building or changing it.

Each JSON contains the matched XbCpu body adapted to xb_readable.check, observed
ABI facts, outgoing mock contracts and coverage. No image, assembly, hidden test
inputs or machine paths are required to read it. Byte size is walked instruction
bytes, not distance to the next catalogue entry. Supply the title's library TSV
when the catalogue alone does not distinguish third-party spans.

Nearest existing: xb_readable.py checks one source, xb_prepare.py writes the
harness, neither selects verified functions or exports their ABI.
"""
import argparse
import bisect
import csv
import json
from pathlib import Path
import re
import stat
import sys
import tempfile

CORE = Path(__file__).resolve().parents[2] / "x86_core"
sys.path[:0] = [str(CORE), str(CORE / "tools"), str(CORE / "translator")]
import xb_readable
from x86core.decode import decode


def exclusions(path):
    if path is None:
        return []
    spans = []
    with path.open(encoding="utf-8-sig", newline="") as f:
        rows = csv.DictReader(f, delimiter="\t")
        for row in rows:
            lo = int(row["va_start"], 16)
            hi = int(row["va_end"], 16) if row["va_end"] else lo + 1  # anchor only
            if not 0 <= lo < hi <= 2**32:
                raise ValueError(f"invalid library range at line {rows.line_num}")
            spans.append((lo, hi))
    if not spans:
        raise ValueError("empty library exclusion table")
    merged = []
    for lo, hi in sorted(spans):
        if merged and merged[-1][1] >= lo:
            lo, hi = merged[-1][0], max(merged.pop()[1], hi)
        merged.append((lo, hi))
    return merged


def overlaps(spans, start, end):
    i = bisect.bisect_left(spans, (end,))
    return i > 0 and spans[i - 1][1] > start


def instructions(path):
    for line in path.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith(";"):
            address, data, *_ = line.split()
            yield int(address, 16), bytes.fromhex(data)


def unique(values):
    return next(iter(values)) if len(values) == 1 else None


def abi(harness, body):
    """Use all valid exits, including tails and guessed call effects. Unknown stays null."""
    calls, depths, fs = [], {}, []
    for a, data in body:
        # Decode only segment-prefixed instructions. An indexed FS access is
        # not evidence of SEH chain maintenance.
        if b"\x64" in data:
            ins = decode(data, 0, a)
            if any(isinstance(o, tuple) and len(o) == 7 and o[0] == "m" and o[6]
                   and o[1:3] == (None, None) and o[4] == 0 for o in ins.ops):
                fs.append(f"{a:08x}")
    depth = 0
    for line in (harness / "vectors.txt").read_text("ascii").splitlines():
        t = line.split()
        if t[0] in ("T", "S"):
            calls.append(dict(kind=t[0], address=f"{int(t[1], 16):08x}", purge=int(t[2], 16),
                              fdelta=int(t[3]) if len(t) > 3 else 0))
        elif t[0] == "Y":
            depth = (len(t) - 2) // 2
        elif t[0] == "V":
            depths[int(t[1], 16)] = depth
            depth = 0
    purges, deltas = set(), {}
    for line in (harness / "expected.txt").read_text("ascii").splitlines():
        t = line.split()
        if t[0] == "V" and t[2] == "OK":
            i = int(t[1])
            # Stack entry is page-aligned + 0x3000 inside a 64 KiB allocation.
            purges.add((int(t[7], 16) - 0x3004) & 0xffff)
            deltas[i] = 0
        elif t[0] == "Y":
            deltas[i] = 8 - int(t[3], 16).bit_count() - depths[i]
    if not purges:
        raise ValueError(f"{harness.name}: no valid reference exits")
    return dict(purge=unique(purges), fdelta=unique(set(deltas.values())), fs0=bool(fs),
                fs0_sites=fs, calls=calls, inference="observed xbref exits and decoded FS operands")


def readable(source, addr):
    signature = f"void xb_fn_{addr}(XbCpu *c)"
    if source.count(signature) != 1:
        raise ValueError(f"{addr}: unrecognised matched entry")
    source = source.replace(signature, "static void xb_readable_entry(XbCpu *c)")
    # Keep labels and actual C, drop disassembly annotations. Split the
    # lifter's one-line statement blocks without touching nested control flow.
    lines = []
    for line in source.splitlines():
        line = re.sub(r"^    /\* [0-9a-f]{8} [^*]*\*/ ", "    ", line)
        if line.startswith("    { ") and line.endswith(" }") and line.count("{") == 1 and "/*" not in line:
            lines.extend(["    {", "        " + line[6:-2].replace("; ", ";\n        "), "    }"])
        else:
            lines.append(line)
    return "\n".join(lines) + "\n"


def check_packet(packet, cfg, harness):
    """Recheck one exported body in a configured kit process with its original harness."""
    with tempfile.TemporaryDirectory() as d:
        source = Path(d) / "reference.c"
        source.write_text(packet["readable_c"], encoding="utf-8")
        addr, sets, build = packet["addr"], ("dev", "hidden"), Path(d) / "build"
        result = xb_readable.check(cfg, addr, source, build, sets, harness)
        # Older xb_readable emits rd_rt.h and *cpu, rejected by its own
        # raw lint. Reconstruct the normal entry and run all raw gates.
        if any('rd_rt.h' in err for err in result.get("lint", ())):
            raw = packet["readable_c"].replace("static void xb_readable_entry(XbCpu *c)",
                                               f"void xb_fn_{addr}(XbCpu *c)")
            source.write_text(raw, encoding="utf-8")
            return xb_readable.xb_check.run_check(cfg, addr, source, sets=sets, build_dir=build,
                                                  harness_dir=harness)
        return result


def packets(root, spans, min_bytes=256, addresses=None):
    catalog = json.loads((root / "catalog_inputs.json").read_bytes())["functions"]
    results = json.loads((root / "state/translator_verdicts.json").read_bytes())["functions"]
    for fn in sorted(catalog, key=lambda x: x["addr"]):
        addr = fn["addr"]
        if addresses is not None and addr not in addresses:
            continue
        if results.get(addr) != "PASS" or fn.get("kind", "function") != "function":
            continue
        if fn.get("tier0_library") or fn.get("lib") or overlaps(spans, int(addr, 16), int(addr, 16) + 1):
            continue
        body = list(instructions(root / "packets" / addr / "asm.txt"))
        size = sum(len(data) for _, data in body)
        if size <= min_bytes or any(overlaps(spans, a, a + len(data)) for a, data in body):
            continue
        harness = root / "harness" / addr
        summary = json.loads((harness / "oracle_summary.json").read_bytes())
        if summary.get("refdis") or min(summary["dev_valid"], summary["hidden_valid"]) < 1:
            raise ValueError(f"{addr}: PASS contradicts oracle summary")
        source = (root / "matched" / f"{addr}.c").read_text("utf-8")
        yield dict(schema="win32_x86.behavior.v1", addr=addr, bytes=size, verdict="PASS",
                   abi=abi(harness, body), oracle_summary=summary, readable_c=readable(source, addr))


def export(root, out, ranges=None, min_bytes=256, addresses=None):
    if out.resolve().is_relative_to(root.resolve()):
        raise ValueError("output must be outside the workspace")
    spans = exclusions(ranges)
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()):
        raise ValueError("use an empty output directory to avoid stale packets")
    count = 0
    for packet in packets(root, spans, min_bytes, addresses):
        path = out / (packet["addr"] + ".json")
        path.write_bytes((json.dumps(packet, sort_keys=True, indent=2) + "\n").encode())
        path.chmod(stat.S_IREAD)
        count += 1
    return count


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workspace", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--exclude-ranges", type=Path)
    parser.add_argument("--min-bytes", type=int, default=256, help="exclusive lower bound")
    parser.add_argument("--address", action="append", help="restrict to this hex VA (repeatable)")
    args = parser.parse_args()
    selected = {f"{int(a, 16):08x}" for a in args.address} if args.address else None
    print(export(args.workspace, args.out, args.exclude_ranges, args.min_bytes, selected), "packets")
