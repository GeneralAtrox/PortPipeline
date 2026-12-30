"""One function to C with the target's own translator: core.tx_child's command. Exit 3: refused, the reason on stderr."""
import argparse
import json
from pathlib import Path
import sys


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo", type=Path, help="the translator's folder (here: this target's)")
    p.add_argument("--binary", type=Path, required=True)
    p.add_argument("--addr", type=lambda x: int(x, 16), required=True)
    p.add_argument("--meta", type=Path)
    p.add_argument("--end", type=lambda x: int(x, 16), help="exclusive end, when there is no meta file")
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    repo = str(Path(__file__).resolve().parents[2])
    if repo not in sys.path:
        sys.path.insert(0, repo)
    from targets.ps2_ee import ee_bounds, ee_image
    from targets.ps2_ee.eetranslate.emit import translate
    try:
        meta = json.loads(args.meta.read_text()) if args.meta else {}
        image = ee_image.load(args.binary)
        end = args.end or int(meta.get("end", "0"), 16) or ee_bounds.end_of({}, "", image, args.addr)
        args.out.write_text(translate(image, args.addr, end), encoding="utf-8")
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
