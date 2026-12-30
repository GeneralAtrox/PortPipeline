"""MSVC PE32 FuncInfo records and owned C++ exception entries."""
import struct

from x86core.decode import decode, Undecodable
from . import cxx_gs, registration, seh

EH_PROLOG = bytes.fromhex("6aff5064a100000000508b44240c64892500000000896c240c8d6c240c50c3")
THROW = bytes.fromhex("558bec83ec208b450856576a0859be")
RAISE = bytes.fromhex("8d7de0f3a58945f88b450c8945fc8d45f450ff75f0ff75e4ff75e0ff15")


class Reader:
    def __init__(self, buf, base, sections):
        self.buf, self.base = buf, base
        self.code, self.data = [], []
        for s in sections:
            (self.code if s.get("code") else self.data).append((s["va"], s["va"]+s["rawsize"]))

    def span(self, p, size):
        return any(lo <= p <= hi-size for lo, hi in self.data)

    def is_code(self, p):
        return any(lo <= p < hi for lo, hi in self.code)

    def u32(self, p):
        if self.base <= p <= self.base+len(self.buf)-4:
            return struct.unpack_from("<I", self.buf, p-self.base)[0]


def records(t, info):
    """All or nothing. Keep signed state transitions and source handler order."""
    magic = t.u32(info)
    size = {0x19930520: 28, 0x19930521: 32, 0x19930522: 36}.get(magic)
    if not size or not t.span(info, size):
        return None
    # Dynamic exception specifications need a separate type-list dispatcher.
    es = t.u32(info+28) if size >= 32 else 0
    eh_flags = t.u32(info+32) if size == 36 else 0
    if es or eh_flags & ~5:
        return None
    states, unwind, count, tries, ips = (t.u32(info+4*k) for k in range(1, 6))
    if (ips or not 0 < states <= 4096 or not 0 < count <= 1024
            or not t.span(unwind, 8*states) or not t.span(tries, 20*count)):
        return None
    actions, regions, handlers = [], [], []
    for k in range(states):
        to, action = t.u32(unwind+8*k), t.u32(unwind+8*k+4)
        if (to != 0xffffffff and to >= k) or (action and not t.is_code(action)):
            return None
        actions.append([to, action])
    for k in range(count):
        low, high, last, n, p = (t.u32(tries+20*k+4*j) for j in range(5))
        if (not low <= high < last < states or not 0 < n <= 1024
                or not t.span(p, 16*n) or len(handlers)+n > 8192):
            return None
        regions.append([low, high, last, len(handlers), n, p])
        for j in range(n):
            flags, typ, offset, entry = (t.u32(p+16*j+4*i) for i in range(4))
            if ((flags & ~15 and not (magic == 0x19930522 and flags == 64 and not typ))
                    or not t.is_code(entry) or typ and not t.span(typ, 9)
                    or not typ and offset):
                return None
            handlers.append([flags, typ, offset, entry])
    return dict(info=info, unwind=unwind, tries=tries, actions=actions, regions=regions, handlers=handlers,
                magic=magic, es=es, eh_flags=eh_flags)


def imported(buf, base, target, imports):
    o = target-base
    if 0 <= o <= len(buf)-6 and buf.startswith(b"\xff\x25", o):
        return imports.get(struct.unpack_from("<I", buf, o+2)[0], "")
    return ""


def _registration(t, fn, imports):
    addr = fn["addr"]
    addr = int(addr, 16) if isinstance(addr, str) else addr
    b, base = t.buf, t.base
    o = addr-base
    cookie, offsets = 0, []
    if b.startswith(registration.PROLOG, o) and b.startswith(registration.LOAD+b"\x50"+registration.SAVE, o+10):
        stub = t.u32(addr+6)
    elif b[o:o+1] == b"\xb8" and b[o+5:o+6] == b"\xe8" and o+10 <= len(b):
        stub, helper = t.u32(addr+1), (addr+10+t.u32(addr+6)) & 0xffffffff
        if not t.is_code(helper) or not (b.startswith(EH_PROLOG, helper-base)
                                         or imported(b, base, helper, imports) == "_EH_prolog"):
            return None
    elif gs := cxx_gs.frame(t, o):
        stub, tail, cookie, offsets = gs
    else:
        return None
    if not cookie:
        tail = stub
    if (not t.is_code(stub) or not t.is_code(tail+9) or b[tail-base:tail-base+6:5] != b"\xb8\xe9"
            or not t.is_code((tail+10+t.u32(tail+6)) & 0xffffffff)):
        return None
    info = t.u32(tail+1)
    if t.span(info, 20) and (t.u32(info) & 0x1fffffff) in (0x19930520, 0x19930521, 0x19930522) and t.u32(info+12):
        return stub, info, cookie, offsets


def registration_info(t, fn, imports):
    if result := _registration(t, fn, imports):
        return result[:2]


def layout(t, fn, imports):
    pair = _registration(t, fn, imports)
    if not pair:
        return None
    stub, info, cookie, offsets = pair
    record = records(t, info)
    if not record:
        return None
    roots = {row[3] for row in record["handlers"]}
    parts = fn.get("exception_parts", ())
    if ({p["addr"] for p in parts} != roots or any(p["kind"] != "catch" for p in parts)
            or fn.get("parts") != ["catch"]*len(roots)):
        return None
    record.update(stub=stub, cookie=cookie, offsets=offsets)
    return record


def throws(ws, target):
    b, o = ws.buf, target-ws.base
    if imported(b, ws.base, target, ws.eh_imports) in ("_CxxThrowException", "_CxxThrowException@8"):
        return True
    if o >= 0 and b.startswith(b"\x8b\xff", o):
        o += 2
    if 0 <= o <= len(b)-52 and b.startswith(THROW, o):
        # VC8/10 optionally select the pure-CLR magic before RaiseException.
        if b.startswith(RAISE, o+19):
            end = o+48
        elif (b.startswith(RAISE[:11], o+19) and b.startswith((
                bytes.fromhex("85c05f8945fc5e"), bytes.fromhex("5f8945fc5e85c0")), o+30)
              and b.startswith(bytes.fromhex("740cf600087407c745f400409901")+RAISE[-15:], o+37)
              and o+70 <= len(b)):
            end = o+66
        else:
            return False
        slot = struct.unpack_from("<I", b, end)[0]
        p = struct.unpack_from("<I", b, o+15)[0]-ws.base
        return (ws.eh_imports.get(slot) == "RaiseException" and 0 <= p <= len(b)-32
                and struct.unpack_from("<6I", b, p) == (0xe06d7363, 1, 0, 0, 3, 0x19930520))
    return False


class Owner(seh.Owner):
    def __init__(self, addr, record, ws):
        self.addr, self.record = addr, record
        self.roles = {row[3]: "catch" for row in record["handlers"]}
        self.aliases, self.returns, self.terminal, self.joins = set(), set(), set(), set()
        self.error = None
        for entry in list(self.roles):
            self.scan(ws, entry)
        self.roles.update({a: "handler" for _, a in self.joins})
        for _, action in record["actions"]:
            if action:
                if self.roles.get(action, "unwind") != "unwind" or action not in ws.functions:
                    self.error = "C++ invalid unwind action"
                self.roles[action] = "unwind"

    def scan(self, ws, entry):
        """Only MOV EAX, owner label followed by RET can resume the parent.
        Visit each incoming edge of a return, including branches to a shared RET."""
        seen, todo = set(), [(entry, None)]
        while todo:
            a, prev = todo.pop()
            if (a, prev) in seen:
                continue
            seen.add((a, prev))
            if (a in ws.functions or not ws.eh_tables.is_code(a) or len(seen) > 8192
                    or ws.section(a) != ws.section(self.addr)):
                self.error = "C++ external catch edge"
                return
            try:
                i = decode(ws.buf, a-ws.base, a)
            except (IndexError, Undecodable, struct.error):
                self.error = "C++ undecodable catch"
                return
            if i.mn == "ret":
                if (i.ops[0][1] or not prev or prev in ws.functions or prev in self.roles or self.addr <= prev < self.addr+10
                        or ws.section(prev) != ws.section(self.addr) or not ws.eh_tables.is_code(prev)):
                    self.error = "C++ unproven catch continuation"
                    return
                self.joins.add((entry, prev))
                continue
            if i.stop or not i.mn:
                continue
            if i.mn == "call" and i.ops[0][0] == "j" and throws(ws, i.ops[0][1]):
                self.terminal.add(a)
                continue
            if i.mn.startswith(("j", "loop")):
                if i.ops[0][0] != "j":
                    self.error = "C++ indirect catch branch"
                    return
                todo.append((i.ops[0][1], None))
                if i.mn == "jmp":
                    continue
            value = i.ops[1][1] if i.mn == "mov" and i.ops[0] == ("r", 0, 32) and i.ops[1][0] == "i" else None
            todo.append((a+i.size, value))

    def check(self, w):
        if self.error:
            w.blockers[self.error] += 1
        super().check(w)

    def prologue(self):
        name = "%08x" % self.addr
        body = "xb_cxx_body_" + name
        out = ['#include "xb_cxx_eh.h"', f"static void {body}(XbCpu *, u32);"]
        r = self.record
        arrays = [("Action", r["actions"]), ("Try", r["regions"]), ("Catch", r["handlers"]),
                  ("Join", sorted(self.joins))]
        for tag, rows in arrays:
            out.append(f"static const XbCxx{tag} xb_{tag}_{name}[] = {{")
            for row in rows or [[0, 0]]:
                out.append("    {" + ", ".join("0x%xu" % x for x in row) + "},")
            out.append("};")
        out += [f"const XbCxxOwner xb_cxx_owner_{name} = {{",
                "    " + ", ".join("0x%xu" % x for x in
                                    (self.addr, r["stub"], r["info"], r["unwind"], r["tries"])) + ",",
                *[f"    {len(rows)}u, xb_{tag}_{name}," for tag, rows in arrays],
                f"    {body},",
                "    " + ", ".join("0x%xu" % x for x in
                                    (r["magic"], r["es"], r["eh_flags"], r["cookie"], *(r["offsets"]+[0, 0])[:2])),
                "};",
                f"void xb_fn_{name}(XbCpu *c) {{ {body}(c, 0x{name}u); }}",
                f"static void {body}(XbCpu *c, u32 entry)", "{", "    XB_ENTER(c);",
                "    switch (entry) {",
                *["    case 0x%xu: goto L_%08x;" % (p, p) for p in [self.addr, *sorted(self.roles)]],
                "    default: xb_trap(c, entry, 6u); return;", "    }"]
        return out
