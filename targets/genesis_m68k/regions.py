"""Compare complete retail images, keeping each separately named variant distinct."""
import hashlib
import itertools
from pathlib import Path
import sys

retail = {}
for path in sorted(Path(sys.argv[1]).rglob("Sonic The Hedgehog 3*.md")):
    data = path.read_bytes()
    print(path.name, len(data), hashlib.sha256(data).hexdigest())
    if path.stem.endswith(("(USA)", "(Europe)", "(Japan, Korea) (En)")):
        retail[path.name] = data

if len(retail) != 3:
    raise SystemExit("Expected three retail regions")
for a, b in itertools.combinations(retail, 2):
    pairs = itertools.zip_longest(retail[a], retail[b])
    changes = [i for i, (x, y) in enumerate(pairs) if x != y]
    print(a, b, len(changes), [hex(i) for i in changes[:20]])
