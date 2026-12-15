"""Collect hypotheses from a workspace without consulting any design map.
Nearest existing: core.rodata_strings - names literal strings but does not trace controller flow.
"""
from collections import defaultdict
import json
import re
import struct

SINKS = {"dreamcast": "maple|peripheral|pad_get|pds_per|pdperipheral|syctrl|a05f6[89]", "saturn": "smpc|per_get|peripheral|201000[0-7]",
         "gamecube": "padread|pad_read|padstatus|cc0064[0-6]", "n64": "oscont|getread|pif|controller|si_dma|a4800000|1fc007c0",
         "xbox": "xinput|getkeystroke|xgetdevice", "xbox360": "xinput|xaminput|xgetdevice"}
TERMS = re.compile(r"health|max[_ ]?hp|\bhp\b|lives|player|velocity|speed|damage|stamina|meter|ammo|"
                   r"invul|score|money|experience|currency|attack|defense|hitpoint", re.I)
ADDRESS = re.compile(r"(?<![a-f0-9])(?:0x|fn_|tx_|gx_|xg_)?([a-f0-9]{8})(?![a-f0-9])", re.I)
ASSIGN = re.compile(r"([\w.>\[\]-]+)\s*(\+?=|-=)\s*([^;\n]+);")
TOKEN = re.compile(r"0x[0-9a-fA-F]+|\b[a-zA-Z_]\w*(?:(?:->|\.)\w+|\[\d+\])*")
CALL = re.compile(r"(?:fn_|tx_|gx_|xg_|tc_call\w*\(\s*0x)([0-9A-Fa-f]{8})")
PATTERNS = {
    "timer": re.compile(r"--\w+|\w+--|(?:-=|-\s*)\s*1u?l{0,2}\b|\+\s*0x(?:f{8}|f{16})u"),
    "clamp": re.compile(r"\b(?:f?min|f?max|clamp)\w*\(|(?:if\s*\(|\?|c\d+(?:lt|gt)\s*=|taken\s*=).{0,64}(?<![<>])[<>]=?\s*(?:0x)?\d+"),
    "euler": re.compile(r"(?:\+=|=\s*\w+\s*\+).{1,80}(?:\*|vel|dt)|(?:fadd|fmadd|px_fmadd)\b|(?:f\d+|c->f\[\d+\])\s*=.{0,60}\+.{0,60}(?:f\d+|c->f\[)", re.I)
}


def table_runs(data, spans, endian):
    """Consecutive rows with a pointer column into the loaded image."""
    import numpy as np
    dtype = ">u4" if endian == "big" else "<u4"
    for base, size, offset, code in spans:
        if code or size < 32:
            continue
        words = np.frombuffer(data, dtype, size//4, offset)
        refs = np.zeros(len(words), bool)
        for a, n, _, _ in spans:
            refs |= (words >= a) & (words < a+n)
        for step in (1, 2, 3, 4, 6, 8, 12, 16, 24, 32):
            if len(words) <= 4*step:
                continue
            mask = refs[:-3*step] & refs[step:-2*step] & refs[2*step:-step] & refs[3*step:]
            mask[step:] &= ~refs[:len(mask)-step]
            for j in np.flatnonzero(mask)[:32]:
                if len(set(map(int, words[j:j+4*step:step]))) > 1:
                    yield {"address": hex(base+int(j)*4), "stride": step*4, "kind": "pointer column"}


def taint(text, sink, pad_names):
    tainted, writes = set(), set()
    stores = re.compile(r"(?:wr(?:8|16|32|64)?|store\w*)\((?:c,)?([^,;]+),([^;]+)\);")
    cursor = 0
    for m in ASSIGN.finditer(text):
        for store in stores.finditer(text, cursor, m.start()):
            if set(TOKEN.findall(store[2])) & tainted:
                writes.add(store[1].strip())
        cursor = m.end()
        if m[3].startswith("="):
            continue
        dest, op, expr = m.groups()
        tokens = set(TOKEN.findall(expr))
        hit = sink.search(expr) or tokens & pad_names or tokens & tainted
        if hit or (op != "=" and dest in tainted):
            tainted.add(dest)
            if any(k in dest for k in ("->", "[", ".")):
                writes.add(dest)
        else:
            tainted.discard(dest)
    for m in stores.finditer(text, cursor):
        if set(TOKEN.findall(m[2])) & tainted:
            writes.add(m[1].strip())
    return sorted(writes)[:8]


def mine(ws, console, data, spans, order, extra=()):
    sink = re.compile(SINKS[console]+r"|host_pads_read|pad_state|padbutton", re.I)
    names, strings, xrefs, funcs = {}, {}, defaultdict(list), {}
    for directory in (ws/"readable/names", ws/"decomp/readable/names"):
        for path in directory.glob("*.json"):
            for match in re.finditer(r'"(?:0x)?([0-9a-f]{8})"\s*:\s*(?:\{[^{}]{0,150}?"(?:name|proto)"\s*:\s*)?"([^"]+)"',
                                     path.read_text(errors="replace"), re.I):
                names[match[1].lower()] = match[2]
    for path in (ws/"ws/image.json", ws/"image.json", ws/"port/recomp/build/ws/image.json"):
        if not path.exists():
            continue
        for imp in json.loads(path.read_text()).get("imports", []):
            if not isinstance(imp, dict):
                continue
            name = imp.get("name") or ""
            if imp.get("library") == "xam.xex" and imp.get("ordinal") == 401:
                name = "XamInputGetState"
            if name and imp.get("thunk"):
                names[f'{int(imp["thunk"]):08x}'] = name
    # XDK and SDK labels may be emitted only in the dispatch table.
    for path in (ws/"gen/tables.c", ws/"out/gen/tables.c", ws/"port/recomp/build/gen/tables.c",
                 *(r.parent.parent/"gen/tables.c" for r in extra)):
        if not path.is_file():
            continue
        for line in path.read_text(errors="replace").splitlines():
            if '"' not in line:
                continue
            match = re.search(r'\{\s*0x([\da-f]{8})u?,[^{}]*?"([^"]+)"', line, re.I)
            if match and (sink.search(match[2]) or TERMS.search(match[2])):
                names[match[1].lower()] = match[2]
    pad_names = {x for k, n in names.items() if sink.search(n)
                 for x in (n, "0x"+k, "fn_"+k, "xb_fn_"+k, "0x"+k.lstrip("0"))}
    for base, size, off, _ in spans:
        for m in re.finditer(rb"[\x20-\x7e]{4,128}", data[off:off+size]):
            text = m[0].decode()
            if TERMS.search(text) or sink.search(text):
                strings[base+m.start()] = text
    for target in strings:
        if sink.search(strings[target]):
            pad_names.add(hex(target))
    fmt = ">I" if order == "big" else "<I"
    if strings:
        for start, length, off, _ in spans:
            for j, (val,) in enumerate(struct.iter_unpack(fmt, memoryview(data)[off:off+length//4*4])):
                if val in strings and len(xrefs[val]) < 16:
                    xrefs[val].append(hex(start+4*j))
    roots = list(extra) or [ws/x for x in ("translated_port", "translated", "matched", "gen", "tx", "native")]
    if not extra and not any(r.exists() for r in roots):
        roots = [ws]
    count = 0
    for root in roots:
        for path in root.rglob("*.c"):
            if not re.fullmatch(r"(?:(?:fn_|tx_)?[\da-f]{8}|unit\d+|txchunk_\d+|raw)\.c", path.name, re.I):
                continue
            src = path.read_text(encoding="utf-8", errors="replace")
            count += 1
            parts = [src] if ADDRESS.search(path.stem) else re.split(r"(?=^(?:static )?(?:u32|void|int)\s+(?:fn_|block_|xg_)[0-9a-f]+\([^;]*?\)\s*\{)", src, flags=re.M)
            for body in parts:
                if not body.strip():
                    continue
                pc = ADDRESS.search(path.stem) or ADDRESS.search(body[:400])
                if not pc:
                    continue
                key = pc[1].lower()
                refs = {int(m[1], 16) for m in ADDRESS.finditer(body)}
                labels = [strings[a] for a in refs & strings.keys()]
                text = names.get(key, "")+" "+" ".join(labels)
                pats = [kind for kind, rx in PATTERNS.items() if rx.search(body)]
                calls = set(k.lower() for k in CALL.findall(body))-{key}
                direct = bool(sink.search(text) or sink.search(body) or any(sink.search(names.get(k, "")) for k in calls)
                              or any(sink.search(names.get(f"{ref:08x}", "")) for ref in refs))
                writes = taint(body, sink, pad_names) if direct else []
                funcs[key] = dict(pc=key, idioms=pats, label=text.strip()[:100], pad=direct, writes=writes,
                                  calls=calls, refs=[hex(v) for v in sorted(refs) if v != int(key, 16)
                                                     and any(a <= v < a+n for a, n, _, _ in spans)][:12])
    frontier = {k for k, f in funcs.items() if f["pad"] or f["writes"]}
    for depth in (1, 2):
        adjacent = {k for k, f in funcs.items() if f["calls"] & frontier}
        adjacent.update(c for k in frontier for c in funcs[k]["calls"] if c in funcs)
        for k in adjacent-frontier:
            funcs[k]["pad_distance"] = depth
        frontier |= adjacent
    candidates = []
    for f in funcs.values():
        f.pop("calls")
        rank = 8*bool(f["writes"]) + 4*f["pad"] + 3*bool(TERMS.search(f["label"]))
        rank += 2*("pad_distance" in f) + len(f["idioms"])
        if rank >= 2 or {"timer", "euler"}.intersection(f["idioms"]):
            candidates.append(dict(f, rank=rank))
    return dict(files=count, functions=len(funcs), named=len(names), pad_slice=len(frontier),
                strings=[dict(address=hex(k), text=v, xrefs=xrefs[k]) for k, v in strings.items()][:512],
                tables=list(table_runs(data, spans, order)),
                candidates=sorted(candidates, key=lambda c: (-c["rank"], c["pc"]))[:512])
