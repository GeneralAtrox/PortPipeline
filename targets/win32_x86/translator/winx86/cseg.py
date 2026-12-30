"""Closed assembly leaves in a data-marked CSEG. Never promote the section.

Use direct edges of admitted owners, then replay both the sponsoring edge
and the leaf proof against the mapped workspace. Seal the complete span,
including embedded tables, via the existing non-executable leaf check.
"""
from x86core import func, workspace

SOURCE = "call+cseg:"


def eligible(s):
    return (s and s.get("name") == "CSEG" and s.get("code") is False
            and s.get("flags") == 0xc0000040 and s["rawsize"] > 0)


def direct(buf, base, site, target):
    call = buf[site-base:site-base+5]
    return (len(call) == 5 and call[0] == 0xe8
            and (site + 5 + int.from_bytes(call[1:], "little")) & 0xffffffff == target)


def framed(ws, a, w):
    """Require an assembly register-save pair, an EBP frame, or a
    straight-line setter of mapped writable globals. No padding RETs."""
    first = w.insns[a]
    end = {p.addr+p.size: p.mn for p in w.insns.values()}
    if first.mn == "pushad":
        restore = "popad"
    elif ws.buf.startswith(b"\x55\x8b\xec", a-ws.base):
        restore = "leave"
    else:
        stores = sorted(w.insns.values(), key=lambda p: p.addr)
        if len(stores) < 3 or stores[-1].mn != "ret":
            return False
        for p in stores[:-1]:
            if p.mn != "mov":
                return False
            d, src = p.ops
            if (len(d) != 6 or d[:4] != ("m", None, None, 1) or d[5] != 32 or src[0] != "r"):
                return False
            s = ws.section(d[4])
            if not s or s["code"] or not s["flags"] & 0x80000000 or d[4]+4 > s["va"]+s["vsize"]:
                return False
        return True
    return all(end.get(p.addr) == restore and p.addr not in w.labels for p in w.insns.values() if p.mn == "ret")


def extent(ws, a, w):
    s = ws.section(a)
    if (not eligible(s) or w.blockers or w.calls or w.tails or w.itail or not w.rets
            or not w.insns or min(w.insns) != a or not framed(ws, a, w)):
        return None
    # The image must have a unique mapping for the entire leaf.
    spans = []
    for pc, p in w.insns.items():
        if p.stop or p.mn == "call":
            return None
        spans.append((pc, pc+p.size))
        if p.table is not None:
            table = p.ops[0][4]
            spans.append((table+4*w.table_first[pc], table+4*w.table_sizes[pc]))
            if pc in w.byte_tables:
                spans.append(w.byte_tables[pc])
    end = a
    for lo, hi in sorted(spans):
        if lo < end or hi > ws.limit(a) or lo >= hi:
            return None
        end = hi
    if any(other is not s and other["va"] < end and a < other["va"]+other["vsize"] for other in ws.sections):
        return None
    for p in w.insns.values():
        if p.mn == "mov" and p.ops[0][:3] == ("m", None, None):
            dst = p.ops[0]
            if dst[4] < end and a < dst[4]+dst[5]//8:
                return None
    return end


def rows(finder, sites):
    """No gap, raw pointer, export, or immediate can sponsor a leaf."""
    sections = [s for s in finder.sections if eligible(s)]
    if not sections:
        return []
    base, buf = finder.base, finder.buf
    sponsors = {}
    for owner in sorted(finder.ev):
        if owner in finder.parts:
            continue
        for pc in sorted(finder.body(owner)[0] & sites.keys()):
            target = sites[pc]
            if (finder.ins[pc][0] == 5 and direct(buf, base, pc, target)
                    and any(s["va"] <= target < s["va"]+s["rawsize"] for s in sections)):
                sponsors.setdefault(target, (owner, pc))
    ws = workspace.Workspace.__new__(workspace.Workspace)
    ws.buf, ws.base, ws.sections = buf, base, finder.sections
    ws.wide, ws.sealed_leaf = True, True
    ws.starts = sorted(sponsors)
    # Decode without assuming that a disputed second entry truncates the
    # first. Reject both sides of a direct edge into instruction operands.
    ws.functions = {}
    out, interior = [], set()
    for a in ws.starts:
        w = func.walk(ws, a)
        interior.update(pc+k for pc, p in w.insns.items() for k in range(1, p.size) if pc+k in sponsors)
        end = extent(ws, a, w)
        if end:
            source = SOURCE + "%08x:%08x" % sponsors[a]
            out.append((a, end, end-a, "proven", source, "function", ""))
    return [row for row in out if row[0] not in interior]


def verify(ws):
    """A list's evidence string alone cannot authorize a data target."""
    approved = {}
    for a, fn in ws.functions.items():
        if not eligible(ws.section(a)) or not fn.get("source", "").startswith(SOURCE):
            continue
        try:
            owner, pc = (int(n, 16) for n in fn["source"][len(SOURCE):].split(":"))
        except ValueError:
            continue
        if (owner not in ws.functions or not ws.section(owner)["code"]
                or not direct(ws.buf, ws.base, pc, a)):
            continue
        sponsor = func.walk(ws, owner)
        ins = sponsor.insns.get(pc)
        if (sponsor.blockers or not ins or ins.mn != "call" or ins.size != 5
                or ins.ops != (("j", a),) or a not in sponsor.calls):
            continue
        end = extent(ws, a, func.walk(ws, a))
        if end and fn.get("end") == "%08x" % end:
            approved[a] = end
    return approved
