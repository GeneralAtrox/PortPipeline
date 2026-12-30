"""Read-only Saturn SDK audit and B6 compile-time package staging.

Nearest existing: sgl_flirt names libraries. sat_native_c binds verified
manifest entries. This joins the evidence and checks occupancy before staging.
"""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import re
import sys

import sat_native_c as native
from sat_sdk_signatures import CATALOG, ROOT, library, names, scan_entries
import satdisc

sys.path.insert(0, str(ROOT / "tools"))
from merge_rules import hooks

BODIES = ROOT / "port/saturn/sdk_cinepak"
PAIR = ("cinepak_play", "cinepak_reset")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=native.manifest.unique)


def boot(cfg, disc):
    """Reconstruct exactly sat_image_from_disc's flat image without writing it."""
    base = int(cfg["image_base"], 0)
    data = bytearray()
    for name, load in cfg["image_files"]:
        offset = int(load, 0) - base
        payload = disc(name)
        if offset < 0 or not payload or offset + len(payload) > 0x100000:
            raise ValueError(f"bad image extent: {name}")
        data.extend(bytes(max(0, offset + len(payload) - len(data))))
        data[offset:offset + len(payload)] = payload
    if native.sha(data) != cfg["image_sha256"].lower():
        raise ValueError("boot image SHA-256 mismatch")
    return base, bytes(data)


def images(cfg, source, overlays):
    def collect(disc):
        result = {"boot": boot(cfg, disc)}
        for arg in overlays:
            name, load = arg.rsplit("@", 1)
            data = disc("/" + name.lstrip("/"))
            address, *extent = load.split(":")
            if extent:
                offset, length = map(int, extent)
                data = data[offset:offset + length]
                if offset < 0 or len(data) != length:
                    raise ValueError("invalid overlay bounds")
            if not data or arg in result:
                raise ValueError("empty or duplicate overlay")
            result[arg] = int(address, 16), data
        return result

    if source.is_dir():
        return collect(lambda name: (source / name.lstrip("/")).read_bytes())
    cd = satdisc.Disc(source)
    try:
        files = {name: (lba, size) for name, lba, size in cd.walk()}
        files["/@IP"] = (0, int(cd.ip()["ip_size"], 0))
        return collect(lambda name: cd.read(*files[name]))
    finally:
        cd.f.close()


def physical(pc):
    value = pc & 0x0fffffff
    if 0x06000000 <= value < 0x08000000:
        return 0x06000000 | (value & 0xfffff)
    return value


def occupied(port, game, roster):
    matches = [r for r in roster["games"] if r["console"] == "SegaSaturn"
               and Path(r["folder"]).name.casefold() == port.parent.name.casefold()]
    if len(matches) != 1:
        raise ValueError("missing or ambiguous Saturn roster row")
    owners = defaultdict(set)

    def reserve(pc, reason):
        addr = pc if type(pc) is int else native.manifest.address(pc)[0]
        owners[physical(addr)].add(reason)

    def visit(value, reason):
        if isinstance(value, dict):
            for key, item in value.items():
                visit(key, reason)
                visit(item, reason)
        elif isinstance(value, list):
            for item in value:
                visit(item, reason)
        elif type(value) is int and value >= 0x00200000:
            reserve(value, reason)
        elif isinstance(value, str):
            for pc in re.findall(r"(?i)(?<!\w)(?:0x[0-9a-f]{6,8}|[0-9a-f]{8})(?![0-9a-f])", value):
                reserve(pc, reason)

    visit(matches[0], "roster")
    for section in (game, game["saturn"]):
        for key in ("hooks", "hooked_addresses", "patches", "native_c"):
            visit(section.get(key), "registration:" + key)
    for key in native.LEGACY:
        visit(game["saturn"].get(key), "legacy:" + key)
    for path in port.glob("native_c/**/manifest.json"):
        for key in native.manifest.load(path, alignment=2)["functions"]:
            reserve(key, "native_c")
    paths = [port / "game.json", port / "overlays.json", port / "build.py"]
    paths.extend(p for p in port.iterdir() if p.suffix.lower() in hooks.CODE)
    for root in (port / "game", port / "hand", port / "addons"):
        paths.extend(p for p in root.rglob("*") if p.suffix.lower() in hooks.CODE)
    files = {}
    for path in paths:
        if path.is_file():
            key = "port/" + path.relative_to(port).as_posix()
            files[key] = path.read_text(encoding="utf-8-sig")
            if path.parent == port / "hand" and re.fullmatch("[0-9a-fA-F]{8}", path.stem):
                reserve(path.stem, "hand")
            elif path.suffix.lower() in hooks.CODE:
                # Legacy C callbacks compare PCs directly. Conservatively
                # exclude even data references to a candidate code address.
                visit(hooks.clean_code(files[key]), "source:" + path.name)
    counts, errors = hooks.scan(files)
    if errors:
        raise ValueError("\n".join(errors))
    for path, signature, pcs in counts:
        if not pcs and "_hook_add(" in signature:
            raise ValueError(f"unresolved hook in {path}")
        for pc in pcs:
            reserve(pc, path)
    return owners


def audit(blobs, owners, indexes):
    result = []
    for tag, (base, data) in blobs.items():
        rows = {(r["name"], r["pc"]): r for r in names(data, base, indexes)}
        for hit in scan_entries(data, base, CATALOG):
            rows.setdefault((hit["name"], hit["pc"]), {}).update(hit)
        by_name = Counter(r["name"] for r in rows.values())
        by_pc = Counter(r["pc"] for r in rows.values())
        for row in rows.values():
            pc = int(row["pc"], 16)
            reasons = sorted(owners.get(physical(pc), ()))
            ambiguous = bool(row.get("alternatives")) or by_name[row["name"]] > 1 or by_pc[row["pc"]] > 1
            status = "occupied" if reasons else "ambiguous" if ambiguous else "candidate"
            result.append(dict(row, image=tag, owners=reasons, status=status))
    return sorted(result, key=lambda r: (r["image"], r["pc"], r["name"]))


def select(rows):
    pair = []
    for name in PAIR:
        hits = [r for r in rows if r["name"] == name and r.get("digest")]
        if len(hits) != 1:
            raise ValueError(f"{name}: missing or ambiguous entry")
        hit = hits[0]
        if hit["image"] != "boot" or hit["status"] != "candidate":
            raise ValueError(f"{name}: {hit['status']} or nonresident entry")
        pair.append(hit)
    if int(pair[1]["pc"], 16) - int(pair[0]["pc"], 16) != 0x94:
        raise ValueError("inconsistent Cinepak pair layout")
    return pair


def stage(out, rows, sha, bodies=BODIES):
    pair = select(rows)
    package = out / "native_c"
    sources, functions, defines = {}, {}, {}
    evidence = read(bodies / "verified.json")
    for row in pair:
        name, pc = row["name"], row["pc"]
        source = bodies / (name + ".c")
        code = source.read_bytes()
        proof = evidence.get(name, {})
        symbol = "sat_" + name
        if (proof.get("provider") != "DecompilePipeline" or proof.get("verified") is not True
                or proof.get("source_sha256") != native.sha(code) or proof.get("signature") != row["digest"]
                or not re.search(r"\bu32\s+" + symbol + r"\s*\(", hooks.clean_code(code.decode("utf-8")))):
            raise ValueError(f"{name}: missing verified body or stale evidence")
        functions[pc] = dict(symbol=symbol, tier=proof.get("tier"))
        sources[source.name] = code
        defines["SAT_" + name.upper() + "_PC"] = int(pc, 16)
        for i, slot in enumerate(row["slots"]):
            defines[f"SAT_{name.upper()}_SLOT_{i}"] = int(slot, 16)
    spec = native.manifest.validate(dict(sha256=sha, functions=functions, sources=list(sources),
                                         defines=defines), alignment=2)
    native.validate_entries(spec)
    native.check_hooks(spec, [bodies / name for name in sources])
    package.mkdir()
    for name, code in sources.items():
        (package / name).write_bytes(code)
    (package / "manifest.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")


def write_audit(out, blobs, rows):
    out.mkdir(parents=True, exist_ok=True)
    records = {tag: dict(base=f"{base:08x}", size=len(data), sha256=native.sha(data))
               for tag, (base, data) in blobs.items()}
    selected = [r for r in rows if r["status"] == "candidate"]
    summary = Counter(r["family"] for r in selected if r["image"] == "boot")
    for tag, (_, data) in blobs.items():
        records[tag]["stamps"] = [s.decode("ascii") for s in re.findall(
            rb"(?:GFS_S[BG]L|STM_S[BG]L|CDC|PCM|CPK) Version [0-9.]+ [0-9-]+", data)]
    result = dict(images=records, boot_candidates=summary, matches=rows)
    (out / "audit.json").write_text(json.dumps(result, separators=(",", ":")) + "\n", encoding="utf-8")
    with (out / "matches.tsv").open("w", encoding="utf-8", newline="") as f:
        w = csv.writer(f, delimiter="\t", lineterminator="\n")
        w.writerow(["image", "family", "pc", "name", "releases", "signature", "slots"])
        for r in selected:
            w.writerow([r["image"], r["family"], r["pc"], r["name"], "|".join(r.get("releases", [])),
                        r.get("digest", ""), "|".join(r.get("slots", []))])
    print(out.name, dict(summary), Counter(r["status"] for r in rows))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("game", "roster", "disc", "out"):
        ap.add_argument("--" + arg, type=Path, required=True)
    ap.add_argument("--overlay", action="append", default=[], metavar="FILE@HEX_BASE[:OFFSET:SIZE]")
    ap.add_argument("--enable-cinepak", action="store_true")
    args = ap.parse_args()
    port = args.game.resolve()
    game = read(port / "game.json")
    owners = occupied(port, game, read(args.roster))
    blobs = images(game["saturn"], args.disc, args.overlay)
    rows = audit(blobs, owners, list(library(port.parents[1] / "reference/symbols")))
    write_audit(args.out, blobs, rows)
    if args.enable_cinepak:
        stage(args.out, rows, native.sha(blobs["boot"][1]))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, OSError) as exc:
        raise SystemExit(str(exc)) from exc
