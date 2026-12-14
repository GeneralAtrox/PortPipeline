"""Render regional findings as Markdown tables with explicit evidence and comparison limits.

Nearest existing: tools/open_list.py - renders a workspace backlog without media or executable comparisons.
"""
from collections import Counter


def safe(value):
    if isinstance(value, int):
        return f"{value:,}"
    return " ".join(str(value).split()).replace("|", r"\|").replace("<", "&lt;").replace(">", "&gt;")


def code(text):
    return "`" + str(text).replace("`", "'") + "`"


def table(out, fields, rows):
    def line(row):
        return "| " + " | ".join(safe(v) for v in row) + " |"
    out.extend([line(fields), line(["---"] * len(fields))])
    out.extend(line(row) for row in rows)
    out.append("")


def matrix(out, builds, items):
    keys = dict.fromkeys(k for info in items for k in info)
    table(out, ["Field", *(m["label"] for m in builds)],
          [[k, *(info.get(k, "—") for info in items)] for k in keys])


def pair(p):
    return f"{p['left']} vs {p['right']}"


def layout(out, builds, pairs):
    tracks = [{t["number"]: t for t in m["tracks"]} for m in builds]
    if not any(tracks):
        return
    out.extend(["## Track layout", "", "Each entry gives the track type, start LBA and stored sectors. "
                "Counts exclude any incomplete final sector.", ""])

    def cell(t):
        return f"{t['kind']} · {t['lba']:,} · {t['sectors']:,} × {t['sector_size']:,}" if t else "—"
    table(out, ["Track", *(m["label"] for m in builds)],
          [[f"{n:02}", *(cell(t.get(n)) for t in tracks)] for n in sorted(set().union(*tracks))])
    audio = [(m["label"], t) for m in builds for t in m["tracks"] if t["kind"] == "Audio"]
    if audio:
        out.extend(["### CD audio", "", "Hashes cover raw stored audio including stored pregaps. "
                    "Different boundaries can change a hash even when the recordings match.", ""])
        for p in pairs:
            matches = p["audio_equal"]
            out.extend([f"**{safe(pair(p))}** · {len(matches)} matching audio tracks"
                        + (" (" + ", ".join(f"{n:02}" for n in matches) + ")" if matches else "") + ".", ""])
        table(out, ["Build", "Track", "Stored pregap", "SHA-256"],
              [[label, t["number"], t["pregap"], code(t["sha256"])] for label, t in audio])


def integrity(out, builds, pairs):
    for m in builds:
        missing = {k: v for k, v in m["files"].items() if v["sha256"] is None}
        if not missing:
            continue
        partial = [(k, v) for k, v in missing.items() if v["available"]]
        out.extend([f"**{safe(m['label'])} is incomplete.** Of {len(m['files']):,} listed files, "
                    f"{len(m['files'])-len(missing):,} are complete, {len(partial):,} "
                    f"{'is' if len(partial) == 1 else 'are'} partial and "
                    f"{len(missing)-len(partial):,} have no payload in the image.", ""])
        for name, v in partial[:3]:
            out.extend([f"{code(safe(name))} starts at {code(format(v['offset'], '#X').replace('0X','0x'))}. The image holds "
                        f"{v['available']:,} of its {v['size']:,} declared bytes.", ""])
    for p in pairs:
        info = p["integrity"]
        if info and info["size_delta"]:
            out.extend([f"{safe(pair(p))} have identical file tables. Their first {info['common_prefix']:,} bytes "
                        f"match. The image lengths differ by {info['size_delta']:,} bytes.", ""])
            if broken := info.get("broken_file"):
                out.extend([f"Within {code(safe(broken['name']))}, the first {broken['matching_prefix']:,} bytes "
                            f"match. The next {broken['remaining']:,} stored bytes begin at the first mismatch. "
                            f"The final {broken['absent']:,} declared bytes lie beyond the shorter image.", ""])


def categories(out, name, groups):
    rows = sorted(groups.items(), key=lambda kv: -sum(kv[1].get(k, 0) for k in ("left_bytes", "right_bytes")))
    table(out, [name, "Left bytes", "Right bytes", "Identical", "Resized", "Same size, changed", "Only L / R", "Unreadable"],
          [[code(k), g["left_bytes"], g["right_bytes"], g.get("identical", 0), g.get("resized", 0),
            g.get("same_size", 0), f"{g.get('left_only', 0):,} / {g.get('right_only', 0):,}", g.get("unreadable", 0)]
           for k, g in rows[:24]])
    if len(rows) > 24:
        out.extend([f"Showing the 24 largest groups of {len(rows):,} by combined declared size.", ""])


def content(out, changes):
    def records(kind):
        return [v[kind] for v in changes.values() if kind in v]
    aklz = records("aklz")
    if aklz:
        totals = [sum(v["sizes"][i] for v in aklz) for i in range(2)]
        exact = [name for name, v in changes.items() if v.get("aklz", {}).get("differing_bytes") == 0]
        out.extend([f"**AKLZ compression.** {len(aklz):,} changed pairs expand to {totals[0]:,} and "
                    f"{totals[1]:,} bytes. Identical after decoding — {len(exact):,}"
                    + (" (" + ", ".join(code(safe(n)) for n in exact[:4]) + ")" if exact else "") + ".", ""])
        examples = [(k, v) for k, v in changes.items() if "aklz" in v and v["aklz"]["differing_bytes"]]
        if examples:
            name, v = max(examples, key=lambda row: row[1]["differing_bytes"]/row[1]["aklz"]["differing_bytes"])
            if v["differing_bytes"] > v["aklz"]["differing_bytes"] * 10:
                out.extend([f"In {code(safe(name))}, {v['differing_bytes']:,} stored byte positions change. "
                            f"After decompression, only {v['aklz']['differing_bytes']:,} differ.", ""])
    chunks = records("textures")
    if chunks:
        totals = [sum(v["chunks"][i] for v in chunks) for i in range(2)]
        out.extend([f"**Embedded textures.** Across {len(chunks):,} changed pairs with GVRT or PVRT headers, "
                    f"{sum(v['shared'] for v in chunks):,} chunks match byte for byte within the same files "
                    f"out of {totals[0]:,} on the left and {totals[1]:,} on the right.", ""])
    rates = Counter(tuple(v["hz"]) for v in records("dsp"))
    if rates:
        table(out, ["DSP rate on left (Hz)", "DSP rate on right (Hz)", "Modified files"],
              [[x, y, n] for (x, y), n in rates.most_common(12)])
    lines = [(k, v["text"]) for k, v in changes.items() if "text" in v]
    if lines:
        table(out, ["Text file", "Left lines", "Right lines", "Different line positions"],
              [[code(k), *v["lines"], v["changed"]] for k, v in lines[:12]])
    archives = [(k, v["archive"]) for k, v in changes.items() if "archive" in v]
    if archives:
        table(out, ["Archive", "Slots L / R", "Changed or exclusive slots (first 20)"],
              [[code(k), " / ".join(map(str, v["slots"])), ", ".join(map(str, v["changed"][:20])) or "None"]
               for k, v in archives[:12]])


def detail(out, p):
    d = p["assets"]
    changes = d["changes"]
    out.extend([f"### {safe(pair(p))}", ""])
    if d["spelling"]:
        out.extend([f"{len(d['spelling']):,} paths differ only in capitalization. "
                    "Check path lookup on case-sensitive hosts.", ""])
    if d["folders"]:
        name, group = max(d["folders"].items(), key=lambda kv: kv[1].get("modified", 0))
        if group.get("modified"):
            out.extend([f"{code(safe(name))} accounts for {group['modified']:,} of "
                        f"{d['counts']['modified']:,} modified files. Its declared size changes by "
                        f"{group['right_bytes']-group['left_bytes']:+,} bytes.", ""])
    categories(out, "Top folder", d["folders"])
    categories(out, "Extension", d["extensions"])
    for status, label in [("left_only", p["left"]), ("right_only", p["right"])]:
        names = [code(safe(k)) for k, v in changes.items() if v["status"] == status]
        if names:
            out.extend([f"**Only in {safe(label)}** · " + ", ".join(names[:15]) +
                        (f" and {len(names)-15:,} more" if len(names) > 15 else "") + ".", ""])
    if d["moves"]:
        out.extend(["**Matching content under different names** · " +
                    ", ".join(f"{code(safe(x))} → {code(safe(y))}" for x, y in d["moves"][:8]), ""])
    content(out, changes)
    modified = sorted(((k, v) for k, v in changes.items() if v["status"] == "modified"),
                      key=lambda row: -row[1]["differing_bytes"])
    if not modified:
        return
    out.extend(["#### Modified files", ""])
    if len(modified) > 16:
        out.extend([f"The 16 largest changes by differing byte count out of {len(modified):,} modified files.", ""])
    table(out, ["Path on left", "Left bytes", "Right bytes", "Differing bytes", "Decoded AKLZ differences"],
          [[code(k), *v["sizes"], v["differing_bytes"], v.get("aklz", {}).get("differing_bytes", "—")]
           for k, v in modified[:16]])


def files(out, builds, pairs):
    out.extend(["## Filesystem and assets", ""])
    if any(p["assets"] is None for p in pairs):
        out.extend(["Standalone executables have no filesystem inventory. File counts cover only pairs "
                    "with two inventories.", ""])
    available = [p for p in pairs if p["assets"] is not None]
    if not available:
        return
    out.extend(["Paths are paired without regard to case where each spelling is unique. Identical files have "
                "matching SHA-256 hashes. A missing payload counts as unreadable. Sizes are declared bytes.", ""])
    table(out, ["Build", "Listed files", "Complete files", "Declared bytes", "Readable file bytes"],
          [[m["label"], len(m["files"]), sum(v["sha256"] is not None for v in m["files"].values()),
            sum(v["size"] for v in m["files"].values()), sum(v["size"] for v in m["files"].values() if v["sha256"])]
           for m in builds if m["filesystem"]])
    keys = ("identical", "modified", "resized", "same_size", "left_only", "right_only", "unreadable")
    table(out, ["Comparison", "Identical", "Modified", "Resized", "Same size, changed", "Left only", "Right only", "Unreadable"],
          [[pair(p), *(p["assets"]["counts"].get(k, 0) for k in keys)] for p in available])
    integrity(out, builds, available)
    complete = [p for p in available if not p["assets"]["counts"].get("unreadable")]
    for p in complete or available:
        detail(out, p)


def programs(out, builds, pairs, console):
    gba = console == "GBA"
    out.extend(["## What changed" if gba else "## Executables and code", ""])
    exes = [m["main_binary"] for m in builds]
    if not gba:
        table(out, ["Build", "Executable", "Bytes", "SHA-256"],
              [[m["label"], code(e["name"]), e["size"], code(e["sha256"])] for m, e in zip(builds, exes)])
    sizes = {m["label"]: e["size"] for m, e in zip(builds, exes)}
    rows = []
    for p in pairs:
        size = max(sizes[p["left"]], sizes[p["right"]])
        n = p["executable"]["differing_bytes"]
        percent = f"{100*(1-n/size):.6f}".rstrip("0").rstrip(".")
        if percent == "100" and n:
            percent = "under 100"
        rows.append([pair(p), n, p["executable"]["tail_bytes"], percent])
    table(out, ["Comparison", "Differing bytes", "Unpaired tail", "Same positions (%)"], rows)
    out.extend(["Byte counts include any unmatched tail. Moving a block can change many positions "
                "without changing its contents.", ""])
    if gba:
        for p in pairs:
            e = p["executable"]
            offsets = [code(f"0x{x:X}" if x+1 == y else f"0x{x:X}–0x{y-1:X}") for x, y in e["ranges"]]
            if offsets:
                out.extend([f"**{safe(pair(p))}** · {e['header_bytes']:,} differing bytes in the 192-byte header "
                            f"and {e['differing_bytes']-e['header_bytes']:,} elsewhere. "
                            + ("First 32 ranges" if e["more_ranges"] else "File offsets")
                            + " (inclusive) are " + ", ".join(offsets) + ".", ""])
            if e["header_fields"]:
                out.extend(["Changed header fields include the " + " and ".join(e["header_fields"]) + ".", ""])
        if "census" in exes[0]:
            matrix(out, builds, [e["census"] for e in exes])
    if any(e["sdk"] or "entry" in e for e in exes):
        matrix(out, builds, [{"Entry point": e.get("entry", "—"),
                              "SDK / library builds": ", ".join(e["sdk"][:16]) or "Unresolved"} for e in exes])
    sections = sorted(set().union(*(e["sections"] for e in exes)))
    if sections:
        out.extend(["### Section layout", ""])
        if console == "Xbox 360":
            out.extend(["XEX page counts and hashes come from the image descriptors. Byte comparisons cover "
                        "stored XEX files. The payload has not been decrypted or decompressed.", ""])
        if len(sections) > 20:
            if console == "Xbox 360":
                rows = []
                for p in pairs:
                    values = list(p["executable"]["sections"].values())
                    rows.append([pair(p), len(values), values.count("Same descriptor"), values.count("Changed descriptor")])
                table(out, ["Comparison", "Shared page groups", "Matching descriptors", "Changed descriptors"], rows)
            kinds = []
            for e in exes:
                sums = Counter()
                for s in e["sections"].values():
                    sums[s["kind"]+" bytes"] += s["size"]
                kinds.append({"Section groups": len(e["sections"]), **sums})
            matrix(out, builds, kinds)
        else:
            def sec(e, k):
                s = e["sections"].get(k)
                return f"0x{s['address']:08X} · {s['size']:,}" if s else "—"
            table(out, ["Section", *(m["label"]+" address · bytes" for m in builds)],
                  [[code(k), *(sec(e, k) for e in exes)] for k in sections])
            table(out, ["Section", *(pair(p) for p in pairs)],
                  [[code(k), *(p["executable"]["sections"].get(k, "—") for p in pairs)] for k in sections])
            out.extend(["Numeric differences compare bytes relative to each section start.", ""])
    if console in ("Dreamcast", "Sega Saturn"):
        out.extend(["Each non-overlapping 32-byte block unique among the left file's blocks is searched at "
                    "every even offset on the right. Only unique matches count. These cover both code and data.", ""])
        rows = []
        for p in pairs:
            blocks = p["executable"]["blocks"]
            rows.append([pair(p), blocks["eligible"], blocks["stationary"], blocks["matched"]-blocks["stationary"]])
        table(out, ["Comparison", "Eligible blocks", "Same offset", "Moved"], rows)
    if any("functions" in p["executable"] for p in pairs):
        if gba:
            out.extend(["The census compares instruction bytes at the same addresses, mapping RAM copies "
                        "back to ROM. Distinct byte counts merge overlapping ranges.", ""])
        else:
            out.extend(["PowerPC function candidates run from one direct relative call target to the next "
                        "or the end of the text section. These spans can include padding and other routines. "
                        "Exact matches pair equal spans once, even when they moved.", ""])
        rows = []
        for p in pairs:
            f = p["executable"].get("functions")
            if f:
                rows.append([pair(p), f["left"], f["right"], f["same_address"], *([] if gba else [f["exact"]])])
        table(out, ["Comparison", "Left", "Right", "Exact at same address", *([] if gba else ["Exact anywhere"])], rows)
    distinct = len({e["sha256"] for e in exes})
    out.extend(["### Port compatibility", "", "The main binaries match. Check asset paths and file coverage "
                "before substituting media." if distinct == 1 else
                "Select the build by SHA-256. Verify entry points, hooks and asset lookups against each build "
                "before reusing an address map.", ""])


def render(report):
    builds, pairs, console = report["builds"], report["comparisons"], report["console"]
    names = ", ".join(safe(m["label"]) for m in builds)
    out = [f"# {safe(report['title'])} on {console} — {names}", ""]
    for p in pairs:
        n = p["executable"]["differing_bytes"]
        summary = f"**{safe(pair(p))}** · "
        summary += (f"**{n:,} differing bytes** in the " + ("ROM" if console == "GBA" else "main executable")
                    if n else "Identical main binaries")
        if p["assets"]:
            c = p["assets"]["counts"]
            summary += f", {c.get('identical', 0):,} identical files and {c.get('modified', 0):,} modified files"
            if c.get("unreadable"):
                summary += f" with {c['unreadable']:,} unreadable pairs excluded"
        f = p["executable"].get("functions")
        if console == "GBA" and f and f["same_address"] == f["left"] == f["right"] and f["left"]:
            summary += f". All {f['left']:,} recovered function bodies match at the same addresses"
        out.extend([summary + ".", ""])
    out.extend(["This static comparison covers the builds identified below. Gameplay and cross-region save "
                "loading have not been tested.", "", "## Cartridge identification" if console == "GBA"
                else "## Build identification", ""])
    matrix(out, builds, [{"Format": m["format"], "Region": m["region"], "Size in bytes": m["size"], **m["header"]}
                         for m in builds])
    table(out, ["Build", "SHA-256"], [[m["label"], code(m["sha256"])] for m in builds])
    if console in ("Dreamcast", "Sega Saturn"):
        out.extend(["Image sizes and hashes cover stored tracks in order, excluding the descriptor.", ""])
    if any(m["format"] == "Directory manifest" for m in builds):
        out.extend(["Directory hashes cover sorted relative paths, each followed by a null byte and its file digest.", ""])
    layout(out, builds, pairs)
    if console != "GBA":
        files(out, builds, pairs)
    programs(out, builds, pairs, console)
    out.extend(["## Save compatibility", ""])
    matrix(out, builds, [m["save"] for m in builds])
    notes = {"GBA": "The native port derives the filename from the little-endian game code. Test a copy under "
                    "the destination name in an isolated save directory.",
             "GameCube": "Compare the memory card game and maker codes before testing a copied save.",
             "Dreamcast": "Check VMU filename collisions and version fields on a spare card.",
             "Sega Saturn": "Check the backup RAM filename and internal version on a copy."}
    out.extend([notes.get(console, "Check the title and save identifiers before testing a copy in a separate profile.")
                + " Matching identifiers alone cannot establish save compatibility.", ""])
    return "\n".join(out)
