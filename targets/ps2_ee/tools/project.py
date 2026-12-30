"""Make a game's workspace: one ELF of the main program plus one overlay, its function list and project.json.

    py -3.12 targets/ps2_ee/tools/project.py --main PROGRAM [--overlays FILE --overlay ID] --name NAME --out WORKSPACE
        [--range LO-HI]... [--library TABLE]...
    py -3.12 targets/ps2_ee/tools/project.py --overlays FILE --list

FILE is an MWo3 overlay or an archive of them; an overlay is chosen by the number in its header, because names repeat.
--range names the main program's code ranges when its calls do not show them. TABLE is
DecompilePipeline's `ps2-functions` list, or a table of candidates (address, sdk_name, part). Functions with a proven name
are left out of the game's ranges: a port supplies them, nothing translates them. host_work.tsv lists them, and the
candidates, which stay translated."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import shutil
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from targets.ps2_ee import ee_image  # noqa: E402
from targets.ps2_ee.tools.catalogue import catalogue, code_end, compiler  # noqa: E402

IGNORE = "*\n"


def library_names(paths, parts):
    """(proven, candidates) by address. The first table that knows an address decides; a compiler's own runtime stays."""
    proven, candidates = {}, {}
    for path in paths:
        with open(path, encoding="utf-8", newline="") as f:
            for r in csv.DictReader(f, delimiter="\t"):
                listed = "overlay" in r             # DecompilePipeline's function list; else a table of candidates
                address = int(r["start" if listed else "address"], 16)
                name = r["name" if listed else "sdk_name"]
                if not name or int(r["overlay" if listed else "part"]) not in parts or address in proven \
                        or r.get("compiler") == "metrowerks":
                    continue
                if listed and not name.startswith("?"):
                    proven[address] = name
                else:
                    candidates.setdefault(address, name.lstrip("?"))
    return proven, candidates


def game_ranges(rows, names):
    """Runs of functions that are the game's own."""
    runs, open_run = [], False
    for start, end in rows:
        if start in names:
            open_run = False
        elif open_run:
            runs[-1][1] = end
        else:
            runs.append([start, end])
            open_run = True
    return [[f"{lo:08x}", f"{hi:08x}"] for lo, hi in runs]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--main", type=Path)
    p.add_argument("--overlays", type=Path)
    p.add_argument("--overlay", type=int)
    p.add_argument("--list", action="store_true")
    p.add_argument("--name", default="PS2")
    p.add_argument("--range", action="append", default=[])
    p.add_argument("--library", type=Path, action="append", default=[])
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    rows = ee_image.overlays(args.overlays.read_bytes()) if args.overlays else []
    if args.list:
        for r in rows:
            seg = r["segment"]
            name = seg.data[32:64].split(b"\0")[0].decode("ascii", "replace")
            print(f"id {r['number']} {name}: file {r['offset']:#x}, loads at {seg.base:#x}-{seg.end:#x}, text {r['text']:#x}, "
                  f"data {r['data']:#x}, bss {r['bss']:#x}, constructors {r['ctors'][0]:#x}-{r['ctors'][1]:#x}")
        return 0
    args.out.mkdir(parents=True, exist_ok=True)
    binary = args.main.read_bytes()
    ranges, parts, area = [tuple(int(v, 16) for v in r.split("-")) for r in args.range], {0}, None
    image = ee_image.parse_elf(binary)
    if not ranges:
        seg = image.find(image.entry)
        ranges = [(image.entry, code_end(image, image.entry, seg.base + len(seg.data)))]
    if args.overlay is not None:
        chosen, = [r for r in rows if r["number"] == args.overlay]
        binary = ee_image.link(binary, chosen)
        base = chosen["base"] + ee_image.HEADER
        area = (base, base + chosen["text"])
        ranges.append(area)
        parts.add(args.overlay)
        image = ee_image.parse_elf(binary)
    program = args.out/"program.elf"
    program.write_bytes(binary)
    found, (names, maybe) = catalogue(image, ranges, image.entry, area), library_names(args.library, parts)
    (args.out/"entries.txt").write_text("".join(
        f"{a:08x} {e:08x} {compiler(image, a, e)} {names.get(a, '')}".rstrip() + "\n" for a, e in found), newline="\n")
    (args.out/"host_work.tsv").write_text("address\tname\tstate\n" + "".join(
        f"{a:08x}\t{names.get(a) or maybe[a]}\t{'proven' if a in names else 'candidate'}\n"
        for a, _ in found if a in names or a in maybe), newline="\n")
    (args.out/"project.json").write_text(json.dumps(dict(
        target="ps2_ee", name=args.name, ghidra_name=args.name.replace(" ", "_"), binary="program.elf",
        binary_sha256=hashlib.sha256(binary).hexdigest(), seed_entries="entries.txt", game_ranges=game_ranges(found, names)), indent=1))
    (args.out/"oracle").mkdir(exist_ok=True)
    shutil.copyfile(Path(__file__).parents[1]/"template/TcInputs.java", args.out/"oracle/TcInputs.java")
    (args.out/".gitignore").write_text(IGNORE)
    print(f"{args.out}: {len(found)} functions in {', '.join(f'{lo:x}-{hi:x}' for lo, hi in ranges)}; "
          f"{len([a for a, _ in found if a in names])} known library functions left out, "
          f"{len([a for a, _ in found if a in maybe and a not in names])} candidates kept")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
