"""Generate SH-4 reader offsets or compare native-off/on replay JSONL.

python tools/stack_uninit_gate.py --packets WS/packets
python tools/stack_uninit_gate.py --packets WS/packets --off off.jsonl --on on.jsonl
One row per consecutive frame. Log every reader entry in order, including
repeated calls. Words are unsigned guest u32s keyed by signed decimal offsets
from entry SP. Clock values are per-frame deltas, never cumulative totals.
{"frame":0,"clock":{"calls":1},"readers":[{"pc":"8c010000","words":{"-4":5}}]}
Omit --packets for clock-only replays (empty readers). Use --clock repeatedly
to require the exact counter set, e.g. --clock ticks --clock rdtsc --clock calls.

Nearest existing: core/stack_uninit.py identifies readers but cannot compare
their inputs in two live replays. This is an offline verifier, not a logger.
"""
import argparse
import itertools
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from core import stack_uninit
from tools.native_c_judge import check_clock, manifest


def reader_plan(packets):
    plan, unknown = {}, {}
    dirs = [p for p in sorted(packets.iterdir()) if p.is_dir() and re.fullmatch("[0-9a-fA-F]{8}", p.name)]
    if not dirs:
        raise ValueError("no SH-4 packet directories")
    for directory in dirs:
        pc = directory.name.lower()
        result = stack_uninit.scan_packet(directory)
        if result["status"] != "ok":
            unknown[pc] = result["status"]
        elif words := stack_uninit.words(result):
            plan[pc] = [str(w - stack_uninit.ENTRY_SP) for w in words]
    return plan, unknown


def frames(path):
    previous = None
    with path.open(encoding="utf-8-sig") as f:
        for row in f:
            item = json.loads(row, object_pairs_hook=manifest.unique)
            frame = item["frame"]
            if (type(frame) is not int or frame < 0 or (previous is not None and frame != previous + 1)
                    or not isinstance(item["readers"], list) or not isinstance(item["clock"], dict)):
                raise ValueError(f"{path}: malformed or nonconsecutive frame {frame}")
            previous = frame
            yield item


def parity(off, on, plan, counters=("calls",)):
    count = entries = 0
    for left, right in itertools.zip_longest(frames(off), frames(on)):
        if not left or not right or left["frame"] != right["frame"]:
            raise ValueError(f"missing or mismatched frame at row {count + 1}")
        label = f"frame {left['frame']}"
        if set(left["clock"]) != set(counters):
            raise ValueError(f"{label}: require clock deltas {counters}")
        check_clock(left["clock"], right["clock"], label)
        for index, (a, b) in enumerate(itertools.zip_longest(left["readers"], right["readers"])):
            if not a or not b or a["pc"] != b["pc"]:
                raise ValueError(f"{label} reader #{index}: entry mismatch {a} vs {b}")
            pc = a["pc"]
            for entry in (a, b):
                words = entry["words"]
                if (pc not in plan or not isinstance(words, dict) or set(words) != set(plan[pc])
                        or any(type(w) is not int or not 0 <= w <= 0xffffffff for w in words.values())):
                    raise ValueError(f"{label} reader {pc} #{index}: invalid or missing words")
            for offset in plan[pc]:
                x, y = a["words"][offset], b["words"][offset]
                if x != y:
                    raise ValueError(f"{label} reader {pc} #{index} SP{offset}: off {x:#x}, on {y:#x}")
            entries += 1
        count += 1
    if not count or (plan and not entries):
        raise ValueError("no frames or no reader coverage")
    return count, entries


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--packets", type=Path)
    p.add_argument("--off", type=Path)
    p.add_argument("--on", type=Path)
    p.add_argument("--clock", action="append", choices=("calls", "ticks", "rdtsc", "tc_call"))
    args = p.parse_args(argv)
    if bool(args.on) != bool(args.off) or not (args.packets or args.on):
        p.error("supply --packets and/or both --off and --on")
    try:
        plan, unknown = reader_plan(args.packets) if args.packets else ({}, {})
        if not args.on:
            print(json.dumps(dict(readers=plan, unscanned=unknown), indent=2))
        else:
            n, entries = parity(args.off, args.on, plan, args.clock or ["calls"])
            print(f"matched {n} frames, {entries} reader entries, {len(unknown)} unscanned packets")
        if unknown:
            print("INCOMPLETE: unresolved SH-4 scans (see --packets output)", file=sys.stderr)
            return 2
        return 0
    except (OSError, KeyError, TypeError, ValueError, IndexError) as exc:
        print(f"FAIL {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
