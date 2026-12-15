"""level_census.py: find the 3D level files on a game disc or cartridge, offline, from their vertex data.

Stage A drops code and media and peels containers (level_containers.py; CAFF and LZX stages in level_x360.py).
Stage B finds runs of 3D vertices: float32 at all four byte alignments and strides of 12 to 64 bytes, the N64 Vtx
record, Saturn 16.16 points. Stage C keeps files whose vertices span a world, groups siblings, splits menu hubs
off by archive layout, and records whether members are named after their archive (stem_bound_members).

usage: py -3.12 tools/qa/level_census.py <disc_or_rom_or_folder> [--console auto|xbox|x360|dc|gc|sat|n64]
       [--out <json>] [--min-span <units>]

Nearest existing: tools/region_diff_assets.py - compares the assets of two discs and opens a few containers; it has
no vertex detector, no world-scale gate and no grouping of sibling level files.
"""
import argparse
import collections
import hashlib
import json
import math
import sys
import time
from pathlib import Path, PurePosixPath

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import level_x360
from level_containers import CAP, member_names, peel, reader, rel_data
from level_vertices import MIN_RUN, entropy, vertex_runs

MIN_SPAN = {"float": 10.0, "n64": 1000.0, "sat": 64.0}   # middle world extent, in the format's own units
N64_MAGIC = tuple(bytes.fromhex(m) for m in ("80371240", "37804012", "40123780"))
CODE_EXT = {".xbe", ".xex", ".exe", ".dll", ".dol", ".rel"}
MEDIA_EXT = {".avi", ".wmv", ".wma", ".wav", ".xma", ".ogg", ".mp3", ".sfd", ".adx", ".dsp", ".jbc", ".sfx", ".bik",
             ".cpk", ".thp", ".h4m", ".dds", ".pvr", ".tga", ".png", ".bmp", ".jpg", ".xbt", ".xtp", ".ttf", ".abc",
             ".ini", ".txt", ".scc", ".aif", ".aiff"}
MEDIA_MAGIC = (b"RIFF", bytes.fromhex("3026b2758e66cf11"), b"\x00\x00\x01\xba", b"\x00\x00\x01\xb3", b"FILM",
               b"BIKi", b"DDS ", b"PVRT", b"GBIX", b"GVRT", b"gmIX", b"\x89PNG", b"OggS")


def detect(path):
    if path.is_dir():
        return "xbox"
    with open(path, "rb") as f:
        head = f.read(64)
    if head[:4] in N64_MAGIC:
        return "n64"
    if head[0x1C:0x20] == bytes.fromhex("c2339f3d") or head[:4] == b"CISO" or head[:3] in (b"RVZ", b"WIA"):
        return "gc"
    suffix = path.suffix.lower()
    if suffix in (".gdi", ".cue", ".bin") or head[:12] == b"\x00" + b"\xff" * 10 + b"\x00":
        try:
            reader("targets/saturn_sh2/tools", "satdisc").Disc(path).ip()
            return "sat"
        except (ValueError, OSError, SystemExit):
            return "dc"
    with reader("targets/xbox360_ppc/tools", "xiso").Disc(path) as disc:
        return "x360" if any(e[0].lower() == "default.xex" for e in disc.entries()) else "xbox"


def n64_members(path):
    """The cart's compressed segments, and its raw data past the boot segment in 1 MiB parts."""
    rom = reader("targets/n64_mips/tools", "n64rom").load(path)[0]
    for magic in (b"Yaz0", b"MIO0", b"Yay0", b"\x1f\x8b\x08"):
        at = rom.find(magic, 0x1000)
        while at >= 0:
            if not at % 2:
                yield f"seg/{at:08x}.{magic[:4].hex()}", CAP // 8, lambda at=at: rom[at:at + CAP // 8]
            at = rom.find(magic, at + 4)
    for at in range(0x101000, len(rom), 1 << 20):
        yield f"raw/{at:08x}.bin", min(1 << 20, len(rom) - at), lambda at=at: rom[at:at + (1 << 20)]


def read_head(path, limit):
    with open(path, "rb") as f:
        return f.read(-1 if limit is None else limit)


def disc_files(path, console):
    """[(path, size, read)] of every file on the medium."""
    if path.is_dir():
        for p in sorted(path.rglob("*")):
            if p.is_file():
                yield p.relative_to(path).as_posix(), p.stat().st_size, lambda n=None, p=p: read_head(p, n)
    elif console == "n64":
        yield from n64_members(path)
    elif console in ("xbox", "x360"):
        disc = reader("targets/xbox360_ppc/tools", "xiso").Disc(path)
        for name, sector, size, is_dir in disc.entries():
            if not is_dir:
                yield name, size, lambda limit=None, s=sector, n=size: disc.read(s, limit or n)
    else:
        sub, module = {"dc": ("targets/dreamcast_sh4/tools", "gdrom"), "gc": ("targets/gamecube_ppc/tools", "gcdisc"),
                       "sat": ("targets/saturn_sh2/tools", "satdisc")}[console]
        disc = reader(sub, module).Disc(path)
        boot = disc.ip()["boot_file"].upper() if console == "dc" else None
        for name, at, size in disc.walk():
            if name.strip("/").upper() != boot:
                yield name.lstrip("/"), size, lambda limit=None, a=at, n=size: disc.read(a, limit or n)


def code_ext(ext, console):
    """A GameCube .rel may hold a level: a module's data sections, or a game's own format under that name."""
    return ext in CODE_EXT and not (console == "gc" and ext == ".rel")


def excluded(name, data, console):
    ext = PurePosixPath(name).suffix.lower()
    if code_ext(ext, console) or data[:2] == b"MZ" or data[:4] in (b"XBEH", b"XEX2"):
        return "code"
    if (ext in MEDIA_EXT or data.startswith(MEDIA_MAGIC) or (data[:2] == b"\x80\x00" and b"(c)CRI" in data[:512])
            or (data[:4] == b"FORM" and data[8:12] in (b"AIFF", b"AIFC"))):
        return "media"
    if console == "dc" and len(data) > 1024:
        if reader("targets/dreamcast_sh4/tools", "gdrom").code_score(data, vers=False)[0] >= 0.3:
            return "code"
    if console == "sat" and len(data) > 1024:
        score, high = reader("targets/saturn_sh2/tools", "satdisc").code_score(data)[:2]
        if score >= 2.5 and high >= 50:
            return "code"
    return None


def scan_file(name, data, console, min_span, opaque, containers=None, size=None):
    """One file's census: vertex totals and world spans, or None when it holds no vertex run."""
    leaves = peel(name, data)
    if not leaves:                                # an empty archive, e.g. an AFS of empty slots
        return None
    archive = len(leaves) > 1 or leaves[0][0] != name
    size = size or len(data)
    runs, geometry, indexed = [], [], False
    for member, blob in leaves:
        if archive and excluded(member, blob, console):
            continue
        found = None
        if console == "x360" and not archive:
            found, indexed = level_x360.scan(name, blob, containers, reader, CAP, size)
            if indexed is not None and found == []:
                return None
        if found is None:
            if console == "gc" and member.lower().endswith(".rel"):
                blob = rel_data(blob)
            found = vertex_runs(blob, console)
        if found:
            runs.extend(found)
            geometry.append(member)
        elif len(blob) > 64 << 10 and entropy(blob) >= 7.65:
            opaque.append(f"{name}!{member}" if archive else name)
    if not runs:
        return None
    points = np.concatenate([xyz for _, _, xyz in runs])
    spans = np.sort(np.percentile(points, 98, axis=0) - np.percentile(points, 2, axis=0)).tolist()
    strides = collections.Counter()
    for stride, _, xyz in runs:
        strides[stride] += len(xyz)
    total, (s0, s1, s2) = len(points), spans
    enough = total >= MIN_RUN if indexed else (total >= 500 and len(runs) >= 2) or total >= 1500
    world = enough and s1 >= min_span and s2 / max(s1, 1e-3) <= 25 and s0 >= min(0.25, min_span / 40)
    signature = set()
    if archive:
        for member, _ in leaves:
            p = PurePosixPath(member.lower().replace("\\", "/"))
            # File types and top folders: deeper folders are named after each level's own materials.
            signature.update([p.suffix] + ([f"{p.parts[0]}/"] if len(p.parts) > 1 else []))
    return dict(path=name, size=size, magic=data[:4].hex(), archive=archive, vertices=total, runs=len(runs),
                spans=[round(s, 2) for s in spans], stride=strides.most_common(1)[0][0],
                alignments=sorted({a for _, a, _ in runs}), world=bool(world), geometry=geometry,
                signature=sorted(signature), names=member_names(data, leaves) if archive else set(),
                sha=hashlib.sha256(data).hexdigest())


def jaccard(a, b):
    return len(a & b) / max(len(a | b), 1)


def split_by_layout(files):
    """Medoid clusters of archive layouts: the best-connected layout and everything within 0.55 of it."""
    pending = list(files)
    while pending:
        signatures = [set(f["signature"]) for f in pending]
        medoid = max(signatures, key=lambda s: sum(jaccard(s, t) for t in signatures))
        near = [f for f, s in zip(pending, signatures) if jaccard(s, medoid) >= 0.55]
        yield near
        pending = [f for f in pending if f not in near]


def fold_companions(clusters):
    """A smaller group in a level group's sub-folder, mostly named after those levels, is their companion data."""
    levels, companions = [], []
    for c in clusters:
        stems = [PurePosixPath(m["path"].lower()).stem for m in c["members"]]
        owner = next((b for b in levels if c["parent"].startswith(b["parent"] + "/")
                      and sum(s in {PurePosixPath(m["path"].lower()).stem for m in b["members"]} for s in stems)
                      > len(stems) / 2), None)
        if owner:
            companions.append(dict(parent=c["parent"], ext=c["ext"], of=f'{owner["parent"]}/*{owner["ext"]}',
                                   files=[m["path"] for m in c["members"]]))
        else:
            levels.append(c)
    return levels, companions


def group_magics(files):
    """{path: the first word to group a plain file by}. A printable tag is kept. Where more than four in five
    files of a folder and extension have a first word of their own, it is a count, an id or a pointer: ""."""
    plain = collections.defaultdict(list)
    for f in files:
        if not f["archive"]:
            p = PurePosixPath(f["path"].lower())
            plain[(str(p.parent), p.suffix)].append(f)
    keys = {}
    for group in plain.values():
        seen = collections.Counter(f["magic"] for f in group)
        loose = len(group) >= 4 and sum(seen[f["magic"]] == 1 for f in group) > 0.8 * len(group)
        for f in group:
            keys[f["path"]] = "" if loose and not bytes.fromhex(f["magic"]).isalnum() else f["magic"]
    return keys


def stem_bound(members):
    """True when most distinct archives name a member after their file (or a copy's): a swap would miss those names."""
    named = collections.defaultdict(bool)
    for m in members:
        if m["archive"]:
            named[m["sha"]] |= any(PurePosixPath(m["path"]).stem.lower() in n for n in m["names"])
    return sum(named.values()) > len(named) / 2


def cluster(files, names):
    """Sibling level families among the world-scale files, largest first, and the files that joined none."""
    groups = collections.defaultdict(list)
    magics = group_magics(files)
    for f in files:
        p = PurePosixPath(f["path"].lower())
        groups[(str(p.parent), p.suffix, "archive" if f["archive"] else magics[f["path"]])].append(f)
    clusters, outliers = [], []
    for (parent, ext, magic), group in groups.items():
        for members in (split_by_layout(group) if magic == "archive" else [group]):
            kept = members
            if magic == "archive":                # stubs that share a level's layout hold far fewer or more points
                logs = np.log([m["vertices"] for m in members])
                centre = float(np.median(logs))
                limit = max(2.5 * float(np.median(np.abs(logs - centre))), math.log(4))   # never within 4x
                kept = [m for m, v in zip(members, logs) if abs(v - centre) <= limit]
            outliers += [dict(path=m["path"], reason="vertex_count_outlier") for m in members if m not in kept]
            firsts = {}
            for m in sorted(kept, key=lambda m: m["path"].lower()):
                firsts.setdefault(m["sha"], m["path"])
            if len(firsts) < 2:                   # copies of one file are one file, not siblings
                outliers += [dict(path=m["path"], reason="ui_or_hub_outlier") for m in kept]
                continue
            bound = stem_bound(kept)
            for m in kept:
                if firsts[m["sha"]] != m["path"]:
                    m["copy_of"] = firsts[m["sha"]]
                p = PurePosixPath(m["path"].lower())
                m["companions"] = [n for n in names.get(p.stem, []) if n.lower() != str(p)
                                   and (PurePosixPath(n.lower()).parent == p.parent
                                        or PurePosixPath(n.lower()).parent.parent == p.parent)]
            clusters.append(dict(parent=parent, ext=ext, stem_bound_members=bound, count=len(kept), members=[
                {k: m[k] for k in ("path", "vertices", "runs", "spans", "stride", "alignments", "companions", "copy_of")
                 if k in m}
                for m in sorted(kept, key=lambda m: m["path"].lower())]))
    levels, companions = fold_companions(sorted(clusters, key=lambda c: -c["count"]))
    return levels, companions, sorted(outliers, key=lambda o: o["path"])


def census(path, console="auto", min_span=None):
    path = Path(path)
    console = detect(path) if console == "auto" else console
    min_span = min_span if min_span is not None else MIN_SPAN.get(console, MIN_SPAN["float"])
    skipped, opaque, errors, files, rejected = collections.Counter(), [], [], [], []
    names, oversize, scanned, containers = collections.defaultdict(list), [], 0, []
    for name, size, read in disc_files(path, console):
        names[PurePosixPath(name.lower()).stem].append(name)
        ext = PurePosixPath(name).suffix.lower()
        if code_ext(ext, console) or ext in MEDIA_EXT:
            skipped["code" if code_ext(ext, console) else "media"] += 1
            continue
        try:
            want = None
            if size > CAP:            # only a CAFF whose .data stream fits is read, and only up to its end
                want = level_x360.data_end(read(128), CAP) if console == "x360" else 0
                if not want:
                    oversize.append(name)
                    continue
            data = read(want) if want else read()
            reason = excluded(name, data, console)
            if reason:
                skipped[reason] += 1
                continue
            scanned += 1
            found = scan_file(name, data, console, min_span, opaque, containers, size)
        except (ValueError, OSError, MemoryError) as e:
            errors.append(f"{name}: {e}")
            continue
        if found:
            (files if found["world"] else rejected).append(found)
    clusters, companions, outliers = cluster(files, names)
    return dict(disc=path.name, console=console, min_span=min_span, files_scanned=scanned, excluded=dict(skipped),
                levels=sum(c["count"] for c in clusters), clusters=clusters, companion_groups=companions,
                outliers=outliers, **({"x360_containers": containers} if console == "x360" else {}),
                rejected_not_world_scale=[{k: f[k] for k in ("path", "vertices", "spans")} for f in rejected],
                compressed_opaque=opaque, oversize_not_scanned=oversize, errors=errors)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("disc", type=Path)
    ap.add_argument("--console", default="auto", choices=["auto", "xbox", "x360", "dc", "gc", "sat", "n64"])
    ap.add_argument("--out", type=Path)
    ap.add_argument("--min-span", type=float)
    args = ap.parse_args(argv)
    start = time.time()
    report = census(args.disc, args.console, args.min_span)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(report, indent=1), encoding="utf-8")
    print(f"{report['disc']} [{report['console']}]: {report['files_scanned']} files scanned, {report['levels']} level "
          f"files in {len(report['clusters'])} groups, {time.time() - start:.0f} s")
    for c in report["clusters"]:
        print(f"  {c['count']:4} x {c['parent']}/*{c['ext']}  stem_bound_members={c['stem_bound_members']}")
    for label in ("outliers", "compressed_opaque", "oversize_not_scanned", "errors"):
        if report[label]:
            print(f"  {label}: {len(report[label])}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
