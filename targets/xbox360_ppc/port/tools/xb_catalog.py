"""Cross-check a Xenon analysis catalog, generated dispatch table and MSVC link map.

Nearest existing: gen_xbox.Kit.have counts sources only. A stale table or another
workspace's catalog_inputs.json can leave a real analysis start out of the link.
"""
import argparse
import hashlib
import json
import pathlib
import re


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def normal_starts(project, image):
    """Only transfer addresses. Extents, ABI and control flow belong to the port translator."""
    meta = json.loads((project / "project.json").read_text(encoding="utf-8"))
    if meta["target"] != "xbox360_ppc" or meta["binary_sha256"].lower() != digest(image):
        raise ValueError(f"{project}: catalog project does not match the Xenon image")
    rows = json.loads((project / "state/catalog.json").read_text(encoding="utf-8"))["functions"]
    starts = {int(row["addr"], 16) for row in rows if row["kind"] == "function"}
    if not starts or any(a & 3 or not 0 < a <= 0xFFFFFFFF for a in starts):
        raise ValueError(f"{project}: empty or malformed function catalog")
    return starts


def pending(kit, project=None):
    """Combine the primary port bodies with optional analysis starts for translate --all."""
    have = kit.have()
    starts = set(kit.ws.bodies)
    if project:
        extra = normal_starts(pathlib.Path(project), kit.ws.binary) - starts - have
        imports = {i["thunk"] for i in kit.ws.imports if i.get("thunk")}
        sections = json.loads((kit.wsdir / "image.json").read_text())["sections"]
        code = [(s["start"], s["end"]) for s in sections if s.get("code")]
        for a in sorted(extra):
            if kit.replaced(a):
                continue
            if a in imports or a in kit.ws.catalog or not any(lo <= a < hi for lo, hi in code):
                raise ValueError(f"{a:08x}: analysis start conflicts with the port image or function kind")
            starts.add(a)
    return [a for a in sorted(starts - have) if not kit.replaced(a)]


def dispatch(text):
    """Reject incomplete, duplicate, unsorted or mismatched address/thunk pairs."""
    def section(name):
        return text.split(name + "[] = {", 1)[1].split("};", 1)[0]

    def count(name):
        return int(re.search(rf"const unsigned {name}_count = (\d+);", text)[1])

    rows = re.findall(r"\{0x([0-9a-f]+)u, xg_([0-9a-f]{8})\}", section("xb_fn_table"))
    starts = [int(a, 16) for a, _ in rows]
    decl = [int(a, 16) for a in re.findall(r"^void xg_([0-9a-f]{8})\(", text, re.M)]
    if (starts != decl or starts != sorted(set(starts)) or len(starts) != count("xb_fn")
            or any(int(a, 16) != int(b, 16) for a, b in rows)):
        raise ValueError("inconsistent Xenon dispatch table")
    ranges = [(int(a, 16), int(b, 16)) for a, b in
              re.findall(r"\{0x([0-9a-f]+)u, 0x([0-9a-f]+)u\}", section("xb_boundary"))]
    if len(ranges) != count("xb_boundary") or any(lo >= hi for lo, hi in ranges):
        raise ValueError("inconsistent Xenon replacement table")
    return set(starts), ranges


def reconcile(normal, generated, ranges, linked):
    def addresses(values):
        return [f"{a:08x}" for a in sorted(values)]

    # A generated exception inside a replacement range still needs its own linked symbol.
    absent = normal - generated
    replaced = {a for a in absent if any(lo <= a < hi for lo, hi in ranges)}
    matched = normal & generated & linked
    return dict(normal=len(normal), generated=len(generated), linked=len(linked), matched=len(matched),
                boundary_only=addresses(replaced), missing=addresses(normal - matched - replaced),
                table_only=addresses(generated - linked), map_only=addresses(linked - generated),
                extra=addresses(generated - normal))


def audit(project, image, tables, link_map):
    normal = normal_starts(project, image)
    generated, ranges = dispatch(tables.read_text(encoding="utf-8"))
    symbols = re.findall(r"^\s*[0-9a-f]+:[0-9a-f]+\s+xg_([0-9a-f]{8})\s",
                         link_map.read_text(encoding="utf-8", errors="replace"), re.M | re.I)
    if not symbols:
        raise ValueError("no Xenon public symbols in link map")
    report = reconcile(normal, generated, ranges, {int(a, 16) for a in symbols})
    report["sha256"] = {p.name: digest(p) for p in (project / "state/catalog.json", image, tables, link_map)}
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("project", "image", "tables", "map", "report"):
        parser.add_argument("--" + name, required=True, type=pathlib.Path)
    args = parser.parse_args()
    report = audit(args.project, args.image, args.tables, args.map)
    args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print({k: len(v) if isinstance(v, list) else v for k, v in report.items() if k != "sha256"})
    return int(any(report[key] for key in ("missing", "table_only", "map_only")))


if __name__ == "__main__":
    raise SystemExit(main())
