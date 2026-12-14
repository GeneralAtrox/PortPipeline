"""Score numeric intervals only. No reference strings are returned to the pipeline."""
import argparse
import csv
import json
from pathlib import Path


def number(s):
    return int(s, 0) if isinstance(s, str) else int(s)


def spans(path):
    with path.open(encoding="utf-8-sig") as stream:
        rows = json.load(stream) if path.suffix.lower() == ".json" else csv.DictReader(stream)
        result = {}
        for row in rows:
            start = number(row["start"])
            end = number(row["end"]) if row.get("end") else start + number(row.get("size") or 0)
            key = (number(row.get("overlay") or 0), start)
            if key in result or not 0 <= start <= end <= 2**32:
                raise ValueError("invalid or duplicate span")
            result[key] = (end, row.get("abi") or None)
    if not result:
        raise ValueError("empty table")
    return result


def score(reference, candidate):
    if reference.resolve().is_relative_to(Path(__file__).resolve().parents[3]):
        raise ValueError("keep reference metadata outside the checkout")
    truth, actual = spans(reference), spans(candidate)
    common = truth.keys() & actual.keys()
    result = dict(reference=len(truth), candidate=len(actual), starts=len(common),
                  precision=len(common)/len(actual), recall=len(common)/len(truth))
    for i, name in enumerate(("end", "abi")):
        known = [k for k in truth if truth[k][i] != (None if i else k[1])]
        result[name] = dict(known=len(known), matched=sum(
            k in common and actual[k][i] == truth[k][i] for k in known))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    print(json.dumps(score(args.reference, args.candidate)))
