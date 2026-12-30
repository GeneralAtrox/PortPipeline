"""Find save checksum candidates. Offsets refer to the decoded file (including VMS/GCI headers).

Nearest existing: tools/save_sweep_seal.py - evaluates a known span but cannot infer its bounds.
"""
import argparse
import json
import operator
import struct
from array import array
from functools import lru_cache
from itertools import accumulate
import zlib
from pathlib import Path

import save_containers as containers
from save_sweep_schema import offset
from save_sweep_seal import seal


def differences(samples):
    """Half-open runs differing from the first sample, across the entire cohort."""
    first, *rest = samples
    if not first or any(len(b) != len(first) for b in rest):
        raise ValueError("expected nonempty saves of the same layout and length")
    if not rest:
        return []
    runs = []
    for i, values in enumerate(zip(*samples)):
        if len(set(values)) > 1:
            if runs and runs[-1][1] == i:
                runs[-1][1] += 1
            else:
                runs.append([i, i + 1])
    return runs


def matches(samples, check):
    for raw in samples:
        buf = bytearray(raw)
        seal(buf, check, offset, None)
        if buf != raw:
            return False
    return True


def crc_sections(samples, low, high, hints):
    """Follow consecutive lengthless [CRC32,data] sections with optional alignment gaps."""
    raw = samples[0]
    if hints:
        for base in dict.fromkeys([low, 0]):
            for order in ("le", "be"):
                rows = [dict(layer="payload", algorithm="crc32", byte_order=order,
                             **{k: base + offset(s[k]) for k in ("start", "end", "target")}) for s in hints]
                if all(low <= r["target"] == r["start"] - 4 < r["end"] <= high
                       and matches(samples, r) for r in rows):
                    return rows

    def find(pos, stop, orders):
        if pos + 8 > stop:
            return
        word = raw[pos:pos + 4]
        if word in (bytes(4), b"\xff" * 4):
            return
        wanted = {int.from_bytes(word, {"le": "little", "be": "big"}[o]): o for o in orders}
        crc = 0
        for end in range(pos + 5, stop + 1):
            crc = zlib.crc32(raw[end-1:end], crc)
            if crc in wanted:
                check = dict(layer="payload", algorithm="crc32", byte_order=wanted[crc],
                             start=pos + 4, end=end, target=pos)
                if matches(samples, check):
                    return check

    for pos in range(low, min(low + 132, high), 4):
        head = find(pos, min(high, pos + 65536), ("le", "be"))
        if not head:
            continue
        rows = [head]
        while True:
            end = rows[-1]["end"]
            for start in dict.fromkeys([end, (end+1) & ~1, (end+3) & ~3, (end+7) & ~7]):
                section = find(start, high, (head["byte_order"],))
                if section:
                    rows.append(section)
                    break
            else:
                break
        if len(rows) > 1:
            return rows
    return []


def algorithms(width, target, high):
    for order in ("le", "be"):
        if width == 2:
            yield dict(algorithm="crc16_ccitt", byte_order=order)
        if width == 4:
            yield dict(algorithm="crc32", byte_order=order)
            if order == "be":
                yield dict(algorithm="gc_card_dual_sum16_be")
        if width > 1:
            yield dict(algorithm=f"xor{width*8}_{order}")
        elif order == "be":
            continue
        for word in (1, 2, 4):
            if word > width:
                continue
            for complement in ("none", "ones", "twos"):
                base = dict(algorithm=f"sum{width*8}", byte_order=order, word_size=word, complement=complement)
                if target + 2*width <= high:
                    yield dict(base, dual_inv_offset=target + width)
                yield base


def xor_start(raw, low, target, width):
    """A padded GCI can contain a data block after a variable banner and icons."""
    total = 0
    wanted = int.from_bytes(raw[target:target+width], "big")
    for i in range(target - width, low - 1, -width):
        total ^= int.from_bytes(raw[i:i+width], "big")
        if total == wanted and target - i >= 8:
            yield i


def first_match(raw):
    """Discard misses on sample zero in constant time for repeated word scans."""
    @lru_cache(maxsize=16)
    def prefix(word, order, alignment, xor):
        fmt = ("<" if order == "le" else ">") + {1: "B", 2: "H", 4: "I"}[word]
        stop = len(raw) - (len(raw)-alignment) % word
        words = map(operator.itemgetter(0), struct.iter_unpack(fmt, memoryview(raw)[alignment:stop]))
        return array("Q", accumulate(words, operator.xor if xor else operator.add, initial=0))

    def check(a, b, t, width, spec):
        algorithm = spec["algorithm"]
        if algorithm.startswith("crc"):
            return True
        xor = algorithm.startswith("xor")
        dual = algorithm == "gc_card_dual_sum16_be"
        word = spec.get("word_size", 2 if dual else width)
        order = spec.get("byte_order", "be")
        sums = prefix(word, order if word != 1 else "be", a % word, xor)
        x, y = sums[a // word], sums[b // word]
        value = (x ^ y) if xor else y - x
        if dual:
            other = (b-a)//2 * 65535 - value
            return raw[t:t+4] == struct.pack(">HH", (value & 65535) % 65535, (other & 65535) % 65535)
        mask = (1 << (width*8)) - 1
        value = {"none": value, "ones": ~value, "twos": -value}[spec.get("complement", "none")] & mask
        endian = "big" if order == "be" else "little"
        if "dual_inv_offset" in spec and (value ^ mask) != int.from_bytes(raw[t+width:t+2*width], endian):
            return False
        return value == int.from_bytes(raw[t:t+width], endian)
    return check


def sweep(samples, low, high, runs, boundaries):
    raw = samples[0]
    possible = first_match(raw)
    used = max(len(b[:high].rstrip(b"\0")) for b in samples)
    ends = [high, *sorted(boundaries, reverse=True)]
    ends += list(dict.fromkeys([(used + n-1) & -n for n in (4, 2, 1)]))
    starts = [low, *sorted(boundaries), *(low+i for i in (4, 8, 16, 32, 64, 128, 256, 512))]
    # Short volatile runs and edges of long runs are likely stored counters or digests.
    spans = [(a, b) for a, b in runs if low <= a < high]
    spans.sort(key=lambda p: (p[1]-p[0] > 8, min(p[0]-low, high-p[1])))
    for width in (4, 2, 1):
        if width == 1 and len(samples) < 2:
            continue
        targets = [end - width - gap for end in ends for gap in (width, 0, 2, 4, 8)]
        targets += [low, *sorted(boundaries)]
        targets += [t for a, b in spans[:24] for t in (a, b-width, a-a%width)]
        for t in dict.fromkeys(targets):
            if t < low or t+width > high:
                continue
            words = {s[t:t+width] for s in samples}
            if len(samples) > 1 and len(words) < 2:
                continue
            if len(words) == 1 and next(iter(words)) in (bytes(width), b"\xff"*width):
                continue
            pairs = [(s, t) for s in starts if low <= s <= t-4]
            pairs += [(t+width, e) for e in ends if t+width+4 <= e <= high]
            pairs += [(t+2*width, e) for e in ends if t+2*width+4 <= e <= high]
            for start, end in sorted(dict.fromkeys(pairs), key=lambda pair: pair[0]-pair[1]):
                # A digest and its inverse also satisfy short XOR identities.
                # Ignore isolated tiny slices unless supported by a boundary.
                if end-start < 8 and high-low > 16 and start != low and end != high and start not in boundaries:
                    continue
                for algo in algorithms(width, t, high):
                    if "dual_inv_offset" in algo and t + width == start:
                        continue
                    mod = algo.get("word_size", width if algo["algorithm"].startswith("xor") else
                                   2 if algo["algorithm"] == "gc_card_dual_sum16_be" else 1)
                    if (end-start) % mod:
                        continue
                    if algo["algorithm"].startswith("xor") and algo["algorithm"].endswith("le"):
                        continue  # XOR on entire words is invariant under a byte-order reversal.
                    if not possible(start, end, t, width, algo):
                        continue
                    check = dict(layer="payload", start=start, end=end, target=t, **algo)
                    if matches(samples, check):
                        return [check]
            if width > 1 and t in (high-width, used-width):
                for start in xor_start(raw, low, t, width):
                    check = dict(layer="payload", algorithm=f"xor{8*width}_be", start=start, end=t, target=t)
                    if matches(samples, check):
                        return [check]
    return []


def solve(samples, kind="raw", trace=(), discovery=None, layout="auto"):
    samples = list(dict.fromkeys(map(bytes, samples)))
    if not samples:
        raise ValueError("no saves")
    if kind == "dci":
        samples = [containers.VMUFile.from_dci(b).data for b in samples]
        kind = "vms"
    runs = differences(samples)
    low, high = 0, len(samples[0])
    outer = []
    if kind == "xbox" and layout == "auto":
        for candidate in ("header", "framed", "trailer"):
            try:
                if all(containers.xbox_verify(b, candidate) for b in samples):
                    layout = candidate
                    break
            except ValueError:
                continue
        else:
            layout = "raw"
    if kind == "vms":
        info = [containers.inspect_vms(b) for b in samples]
        if any(f["verified"] is False or f["truncated"] for f in info):
            raise ValueError("invalid VMS")
        if len({(f["mode"], f["payload_offset"], f["crc_end"]) for f in info}) != 1:
            raise ValueError("mixed VMS layouts")
        f = info[0]
        low, high = f["payload_offset"], f["payload_offset"] + f["payload_size"]
        if f["verified"]:
            outer.append(dict(layer="container", algorithm="dc_vms_crc16_ccitt", start=0,
                              end=f["crc_end"], target=70, zero_target_during_calc=True))
    elif kind == "gci":
        for b in samples:
            containers.unpack_gci(b)
        low = 64
    elif kind == "xbox" and layout != "raw":
        low, high, pos = containers.xbox_span(samples[0], layout)
        if not all(containers.xbox_verify(b, layout) for b in samples):
            raise ValueError("expected virtual Xbox saves")
        outer.append(dict(layer="container", algorithm="xbox_xcalcsig", start=low, end=high,
                          target=pos, key=bytes(16).hex()))
    elif kind not in {"raw", "xbox"}:
        raise ValueError("unknown save format")
    meta = discovery or {}
    boundaries = set()
    for item in [*trace, *meta.get("sections", []), *meta.get("checksum_candidates", [])]:
        if "gci_offset" in item.get("extra", {}):
            item = dict(item, offset=item["extra"]["gci_offset"])
        for key in ("start", "end", "target", "offset", "candidate_target"):
            if item.get(key) is not None:
                boundaries.add(offset(item[key]))
        if "offset" in item and "size" in item:
            boundaries.add(offset(item["offset"]) + offset(item["size"]))
    boundaries = {x for x in boundaries if low <= x < high}
    inner = crc_sections(samples, low, high, meta.get("sections"))
    if not inner:
        inner = sweep(samples, low, high, runs, sorted(boundaries)[:24])
    # A word-wise XOR followed by a store in the same order gives identical
    # bytes in either endian convention. Use the target's spelling when known.
    if kind in {"vms", "xbox"} or meta.get("console") in {"dreamcast", "gba", "xbox"}:
        for row in inner:
            if row["algorithm"].startswith("xor"):
                row["algorithm"] = row["algorithm"].replace("_be", "_le")
    return dict(samples=len(samples), volatile_ranges=runs, checksums=inner + outer,
                mode_c_needed=not inner and not (kind == "xbox" and outer),
                provisional=len(samples) == 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saves", type=Path, nargs="+")
    parser.add_argument("--kind", choices=("raw", "vms", "dci", "gci", "xbox"))
    parser.add_argument("--layout", choices=("auto", "raw", "header", "trailer", "framed"), default="auto")
    parser.add_argument("--trace", type=Path)
    parser.add_argument("--discovery", type=Path)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    paths = []
    for p in args.saves:
        if p.is_dir():
            paths.extend(q for q in sorted(p.rglob("*")) if q.is_file() and
                         q.suffix.lower() not in {".txt", ".md", ".vmi", ".json", ".jsonl", ".ini", ".xbx"})
        else:
            paths.append(p)
    if not paths:
        parser.error("no saves")
    trace = [json.loads(s) for s in args.trace.read_bytes().splitlines() if s.strip()] if args.trace else []
    discovery = json.loads(args.discovery.read_bytes()) if args.discovery else None
    groups = {}
    for path in paths:
        suffix = path.suffix.lower()[1:]
        kind = args.kind or (suffix if suffix in ("vms", "dci", "gci") else "raw")
        data = path.read_bytes()
        key = (kind, len(data))
        if kind in ("vms", "dci"):
            vms = containers.VMUFile.from_dci(data).data if kind == "dci" else data
            info = containers.inspect_vms(vms)
            key += (info["mode"], info["payload_offset"], info["crc_end"])
        groups.setdefault(key, []).append((path, data))
    if len(groups) > 1 and not any(p.is_dir() for p in args.saves):
        parser.error("incompatible saves, supply one layout at a time")
    results = []
    for key, members in groups.items():
        row = solve([data for _, data in members], key[0], trace, discovery, args.layout)
        if len(groups) > 1:
            row["files"] = [str(path) for path, _ in members]
        results.append(row)
    result = results[0] if len(groups) == 1 else {"groups": results}
    output = json.dumps(result, indent=2) + "\n"
    if args.out:
        args.out.write_text(output, encoding="utf-8")
    else:
        print(output, end="")


if __name__ == "__main__":
    main()
