"""The catalog inputs of a Win32 executable, without Ghidra or symbols: the loaded image and its facts (winx86/pe.py) and
the function starts of a list find_starts.py wrote. The PE is parsed, never run, and a packed one is refused.

usage: python catalog_inputs.py EXE LIST.tsv OUT_DIR [--load-base 0xBASE] [--name NAME] [--exclude-ranges TSV]
Use - for LIST.tsv to discover on the same mapped bytes. Explicit lists must already use the mapped VAs.
Optional va_start, va_end, library columns tag proven entries by start VA (end exclusive).
A blank end names just one entry. All starts remain available for call resolution.
Writes OUT_DIR/image.bin (the image at its selected base, the k-th import slot holding 0x80000000 | k), image.json (base,
sections, entry, imports, TLS, delay-load, relocation count), import_names.c, project.json (when there is none), catalog_inputs.json
(functions: proven starts only, with the exception stubs and unwind blocks the tables point to; "parts": the catch, filter,
handler and finally blocks a function owns; "candidates": starts nothing refers to, which are never translated) and the
kit's catalogue files (kit_catalog.py).
Nearest existing: targets/xbox_x86/tools/catalog_inputs.py - the same outputs from an XBE, whose thunk table is ordinals.
"""
import argparse
import collections
import csv
import hashlib
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent / "translator"), str(HERE.parents[1] / "x86_core" / "tools")]
from winx86 import pe, seh, registration, cxx  # noqa: E402
import kit_catalog  # noqa: E402

TAKEN = ("function", "ehstub", "unwind")


def exclusions(path, funcs, base, end):
    """Label library entries and return the complement of the union of their spans."""
    starts = sorted(f["addr"] for f in funcs)
    limits = dict(zip(starts, starts[1:] + [end]))
    anchors = {f["addr"]: min(limits[f["addr"]], max(f["addr"] + 1, f["end"])) for f in funcs}
    spans = []
    with open(path, encoding="utf-8-sig", newline="") as src:
        reader = csv.DictReader(src, delimiter="\t")
        if not {"va_start", "va_end", "library"} <= set(reader.fieldnames or ()):
            raise ValueError("expected va_start, va_end, library columns")
        for row in reader:
            if any(row[k] is None for k in ("va_start", "va_end", "library")):
                raise ValueError("incomplete library range on line %d" % reader.line_num)
            lo = int(row["va_start"], 16)
            hi = int(row["va_end"], 16) if row["va_end"] else anchors.get(lo, lo + 1)
            name = row["library"].strip()
            if not name or not 0 <= lo < hi <= 1 << 32:
                raise ValueError("invalid library range on line %d" % reader.line_num)
            if lo < end and hi > base:
                spans.append((max(base, lo), min(end, hi), name))
    # Nested archive and individual object rows are common. The narrowest
    # match supplies the name. A blank end must never claim another entry.
    by_size = sorted(spans, key=lambda s: s[1] - s[0])
    for f in funcs:
        for lo, hi, name in by_size:
            if lo <= f["addr"] < hi:
                f["tier0_library"] = name
                break
    ranges = []
    cursor = base
    for lo, hi, _ in sorted(spans):
        if cursor < lo:
            ranges.append(["%08x" % cursor, "%08x" % lo])
        cursor = max(cursor, hi)
    if cursor < end:
        ranges.append(["%08x" % cursor, "%08x" % end])
    return ranges


def functions(x, list_path, *, discovered=None):
    """(functions, candidates) of a find_starts.py list."""
    if discovered is None:
        with open(list_path, encoding="ascii") as src:
            rows = [ln.rstrip("\n").split("\t") for ln in src][1:]
    else:
        rows = [(hex(a), hex(e), size, grade, why, kind, parent)
                for a, e, size, grade, why, kind, parent in discovered.rows()]
    parts, funcs, cand = collections.defaultdict(list), [], []
    for r in rows:
        if r[5] not in TAKEN:
            parts[int(r[6], 16)].append(dict(addr=int(r[0], 16), kind=r[5]))
    for r in rows:
        a = int(r[0], 16)
        if r[5] in TAKEN and r[3] == "proven":
            if not pe.section_of(x, a):
                raise pe.PeError("catalogue address outside mapped image: %08x" % a)
            f = dict(addr=a, names=["sub_%08x" % a], lib=None, obj="", static=False, section=pe.section_of(x, a)["name"],
                     source=r[4], kind=r[5], end=int(r[1], 16))
            if a in parts:
                f["exception_parts"] = parts.pop(a)
                f["parts"] = sorted(p["kind"] for p in f["exception_parts"])
            funcs.append(f)
        elif r[3] != "proven":
            cand.append("%08x" % a)
            if r[5] in TAKEN:
                parts.pop(a, None)  # the candidate and its parts stay out together
    if parts:
        raise ValueError("exception blocks of no listed function: %s" % ["%x" % a for a in list(parts)[:4]])
    return funcs, cand


def annotate_exceptions(x, img, funcs, found, imports):
    """Apply the same checked exception tables to judge and port images."""
    base = x["base"]
    if found:
        for issue in found.invalid_scopes.values():
            rejected = ["%08x filter %08x handler %08x" % row for row in issue["invalid"]]
            x["notes"].append("SEH owner %(owner)08x site %(site)08x table %(table)08x invalid " % issue
                              + (", ".join(rejected) or "scope table"))
            if not issue["valid_prefix"]:
                for fn in funcs:
                    if fn["addr"] == issue["owner"]:
                        fn["invalid_seh"] = issue
    boundaries = {record[1] for fn in funcs if "parts" in fn and
                  (record := registration.read(img, base, fn["addr"]))}
    for fn in funcs:
        if "parts" in fn and (record := seh.layout(img, base, fn, boundaries)):
            fn["seh3"] = record
    reader = cxx.Reader(img, base, x["sections"])
    slots = {i["slot"]: i["name"] for i in imports}
    shared, missing = {}, []
    for fn in funcs:
        if pair := cxx.registration_info(reader, fn, slots):
            if record := cxx.layout(reader, fn, slots):
                fn["cxx"] = record
                shared[pair] = fn
            elif "catch" not in fn.get("parts", ()):
                missing.append((fn, pair))
    for fn, pair in missing:
        # Linker folding can give two owners the identical handler stub
        # and FuncInfo. Revalidate the complete map for each registration.
        if pair in shared and "parts" not in fn:
            owner = shared[pair]
            parts = dict(parts=owner["parts"], exception_parts=owner["exception_parts"])
            record = cxx.layout(reader, {**fn, **parts}, slots)
            if record and record == owner["cxx"]:
                fn.update(parts, cxx=record)
                continue
        fn["invalid_cxx"] = pair
        x["notes"].append("C++ owner %08x stub %08x FuncInfo %08x missing catches" % (fn["addr"], *pair))


def write_import_names(out, imports):
    names = ["    {0x%xu, %s}," % (i["slot"], json.dumps(i["dll"] + "." + (i["name"] or "#%d" % i["ordinal"])))
             for i in imports]
    # The judge ABI needs one contiguous table, even on import-heavy PEs.
    stride = max(1, (len(names)+396)//397)
    names = ["".join(names[i:i+stride]) for i in range(0, len(names), stride)]
    (out / "import_names.c").write_text("\n".join(  # the port's names (runtime/w32_imports.c)
        ["typedef unsigned int u32;", "const struct { u32 slot; const char *name; } xb_import_names[] = {", *names,
         "    {0u, 0}};", ""]), encoding="ascii")


def build(exe, list_path, out_dir, name, exclude_ranges=None, *, load_base=None, named_gaps=False):
    """Pass list_path=None for one materialization shared by discovery and emission."""
    out = pathlib.Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    d = pathlib.Path(exe).read_bytes()
    x, img = pe.load(d, load_base)
    found = None
    if list_path is None:
        from find_starts import discover
        found = discover(x, img, named_gaps=named_gaps)
    funcs, cand = functions(x, list_path, discovered=found)
    base, end = x["base"], x["base"] + x["image_size"]
    ranges = exclusions(exclude_ranges, funcs, base, end) if exclude_ranges else [["%08x" % base, "%08x" % end]]
    imports, tls, relocs = pe.imports(img, x), pe.tls(img, x), x["relocation_rvas"]
    annotate_exceptions(x, img, funcs, found, imports)
    exports = pe.export_rows(img, x)
    for k, i in enumerate(imports):
        struct.pack_into("<I", img, i["slot"] - x["base"], 0x80000000 | k)
    (out / "image.bin").write_bytes(img)
    info = dict(platform="win32_x86", title=name, base=x["base"], image_size=x["image_size"], entry=x["entry"],
                preferred_base=x["preferred_base"], relocation_rvas=relocs, exports=exports,
                exe_sha256=hashlib.sha256(d).hexdigest(), linker=x["linker"], imports=imports, tls=tls,
                delay_load=sum(i["delay"] for i in imports), relocations=len(relocs), notes=x["notes"],
                sections=[{k: s[k] for k in ("name", "va", "vsize", "rawsize", "flags", "code")} for s in x["sections"]])
    write_import_names(out, imports)
    (out / "image.json").write_text(json.dumps(info, indent=1), encoding="utf-8")
    if not (out / "project.json").exists():
        (out / "project.json").write_text(json.dumps(dict(
            name=name, target="win32_x86", ghidra_name="".join(ch if ch.isalnum() else "_" for ch in name),
            binary="image.bin", binary_sha256=hashlib.sha256(img).hexdigest(),
            game_ranges=ranges), indent=1), encoding="utf-8")
    starts = [f["addr"] for f in funcs]
    for i, f in enumerate(funcs):
        section = pe.section_of(x, f["addr"])
        end_va = section["va"] + min(section["vsize"], section["rawsize"])
        f["limit"] = "%08x" % min(starts[i + 1] if i + 1 < len(funcs) else 1 << 32, end_va)
        f["addr"], f["end"] = "%08x" % f["addr"], "%08x" % f["end"]
    stats = dict(functions=len(funcs), candidates_left_out=len(cand), source="find_starts",
                 by_kind=dict(collections.Counter(f["kind"] for f in funcs)),
                 owning_exception_blocks=sum(1 for f in funcs if "parts" in f))
    catalog = dict(functions=funcs, stats=stats, candidates=cand)
    if exclude_ranges:
        catalog["game_ranges"] = ranges
        stats["tier0_library"] = sum("tier0_library" in f for f in funcs)
    (out / "catalog_inputs.json").write_text(json.dumps(catalog, separators=(",", ":")), encoding="utf-8")
    stats["kit_catalog"] = kit_catalog.write(out)
    return info, stats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("list")
    ap.add_argument("out_dir")
    ap.add_argument("--name")
    ap.add_argument("--load-base", type=lambda v: int(v, 0))
    ap.add_argument("--exclude-ranges", metavar="TSV", help="tag library entries and subtract spans from game_ranges")
    a = ap.parse_args()
    try:
        info, stats = build(a.exe, None if a.list == "-" else a.list, a.out_dir,
                            a.name or pathlib.Path(a.exe).stem, a.exclude_ranges, load_base=a.load_base)
    except (pe.PeError, ValueError) as e:
        print("catalog_inputs: %s" % e)
        return 1
    print(json.dumps(dict(title=info["title"], base=hex(info["base"]), image_size=info["image_size"],
                          imports=len(info["imports"]), delay_load=info["delay_load"], relocations=info["relocations"],
                          tls=bool(info["tls"]), notes=info["notes"], **stats), indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
