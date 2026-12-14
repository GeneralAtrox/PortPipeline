"""Summarize the JSON lines from translate.py."""
from collections import Counter
import json
import sys

with open(sys.argv[1], encoding="utf8") as source:
    rows = [json.loads(line) for line in source]
print("images", len(rows), "name groups", len({r[1] for r in rows}),
      "unique hashes", len({r[2] for r in rows}))
for k in [3, 4]:
    counts = Counter()
    for row in rows:
        counts.update(row[k])
    print(counts.most_common(), sum(counts.values()))
print("without emitted sites", [r[0] for r in rows if not r[3].get("emitted")])
