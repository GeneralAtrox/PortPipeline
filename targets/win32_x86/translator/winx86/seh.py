"""Fixed-frame MSVC handler3 records. Other layouts stay explicit blockers."""
import struct

from . import registration


def restores_stack(buf, o):
    # Aligned frames reload the saved EBX before jumping to a shared restore.
    if buf.startswith(b"\x8b\x5d\xe4", o):
        o += 3
        if buf[o:o+1] == b"\xeb" and o+2 <= len(buf):
            o += 2 + struct.unpack_from("<b", buf, o+1)[0]
    return o >= 0 and buf.startswith(b"\x8b\x65\xe8", o)


def layout(buf, base, fn, boundaries=()):
    """Recognize the actual FS registration and require every catalogued part
    to match a complete scope triple. Never infer ownership from proximity."""
    parts = {p["addr"]: p["kind"] for p in fn.get("exception_parts", ())}
    if not parts or sorted(parts.values()) != sorted(fn.get("parts", ())):
        return None
    addr = fn["addr"]
    if isinstance(addr, str):
        addr = int(addr, 16)
    evidence = registration.read(buf, base, addr)
    if not evidence:
        return None
    site, table, walker, helper = evidence
    aliases = sorted(p for p, role in parts.items() if role == "finally")
    for p in aliases:
        del parts[p]
    cookie = registration.cookie(buf, base, site, helper)
    header, top = [0]*4, 0xffffffff
    if cookie:
        if not (base <= cookie <= base+len(buf)-4 and base <= table <= base+len(buf)-28):
            return None
        header = list(struct.unpack_from("<4I", buf, table-base))
        if header[1] or header[3] or header[2] < 0xfff00000 or header[2] & 3:
            return None
        if header[0] != 0xfffffffe and (header[0] < 0xfff00000 or header[0] & 3):
            return None
        top = 0xfffffffe
    scopes, found = [], {}
    for k in range(256):
        o = table-base+12*k+(16 if cookie else 0)
        if not 0 <= o <= len(buf)-12 or k and base+o in boundaries:
            break
        level, filt, handler = struct.unpack_from("<III", buf, o)
        if (level != top and level >= k) or parts.get(handler) != "handler":
            break
        if filt:
            if parts.get(filt) != "filter" or not restores_stack(buf, handler-base):
                return None
            found[filt] = "filter"
        found[handler] = "handler"
        scopes.append([level, filt, handler])
    if found == parts and scopes:
        return dict(site=site, table=table, walker=walker, helper=helper, scopes=scopes, aliases=aliases,
                    cookie=cookie, header=header)
    return None


class Owner:
    def __init__(self, addr, record):
        self.addr, self.record = addr, record
        self.roles = {}
        for _, filt, handler in record["scopes"]:
            if filt:
                self.roles[filt] = "filter"
            self.roles[handler] = "handler" if filt else "cleanup"
        self.aliases = set(record.get("aliases", ()))
        self.roles.update(dict.fromkeys(self.aliases, "cleanup"))
        self.terminal, self.returns = set(), set()

    def check(self, w):
        """Reject a filter/cleanup which can run into ordinary code, another
        part, an unmodelled tail or a callee-cleanup return."""
        seen, self.guarded = set(), False
        # Aliases are internal CALL destinations. Prove their reachability
        # from a registered cleanup independently of the normal CALL.
        for root, role in [(self.addr, "handler"), *self.roles.items()]:
            if root in self.aliases:
                continue
            todo = [root]
            while todo:
                a = todo.pop()
                if (a, role) in seen:
                    continue
                seen.add((a, role))
                if a in self.roles and self.roles[a] != role and "filter" in (self.roles[a], role):
                    w.blockers["SEH incompatible shared blocks"] += 1
                i = w.insns.get(a)
                if not i:
                    w.blockers["SEH missing block"] += 1
                    continue
                if i.mn is None:  # walk already reported the unsupported instruction
                    continue
                if i.mn == "ret":
                    if role != "handler":
                        if i.ops[0][1]:
                            w.blockers["SEH non-plain part return"] += 1
                        self.returns.add(a)
                    continue
                if i.mn.startswith("j") or i.mn.startswith("loop"):
                    if i.table is not None:
                        todo.extend(i.table)
                    elif i.ops[0][0] != "j":
                        # A destructor may tail-call a statically identified IAT slot.
                        # xb_cxx_eh_unwind validates the stack and guest return on exit.
                        if role != "unwind" or a not in w.kernel:
                            w.blockers["SEH indirect jump"] += 1
                    elif i.ops[0][1] not in w.tails or i.ops[0][1] in w.labels:
                        todo.append(i.ops[0][1])
                    if i.mn == "jmp":
                        continue
                if i.inline and i.ops[0][1] not in w.inlined:
                    if self.roles.get(i.ops[0][1]) != "cleanup":
                        todo.append(i.ops[0][1])
                elif role == "handler" and i.mn == "call" and self.roles.get(a+i.size) == "filter":
                    # A CRT exit call can abut its filter. Preserve fallthrough
                    # if the call returns, but check the actual guest return
                    # slot before allowing a shared RET to leave this frame.
                    self.guarded = True
                elif not i.stop and a not in w.falls and a not in self.terminal:
                    todo.append(a+i.size)
        if any((a, "cleanup") not in seen for a in self.aliases):
            w.blockers["SEH unproven local cleanup"] += 1
        # Callable unwind functions keep their own catalogue ranges. Their
        # in-owner copies return to the EH dispatcher, not a frame-helper site.
        for a, role in seen:
            if role == "unwind" and a in w.insns:
                w.inlined.setdefault(a, set())
        w.rets = {i.ops[0][1] for a, i in w.insns.items()
                  if i.mn == "ret" and a not in self.returns and a not in w.inlined}

    def part_return(self, a):
        guard = ("if (esp != xb_part_sp || rd32(esp) != xb_part_pc) "
                 "{ XB_SAVE(c); xb_trap(c, 0x%xu, 6u); return; } " % a if self.guarded else "")
        return guard + "esp += 4u; XB_SAVE(c); return;"

    def prologue(self):
        name = "%08x" % self.addr
        body = "xb_seh_body_" + name
        scopes = self.record["scopes"]
        return ['#include "xb_seh.h"', f"static void {body}(XbCpu *, u32);",
                f"static const XbSehScope xb_scopes_{name}[] = {{",
                *["    {0x%xu, 0x%xu, 0x%xu}," % tuple(row) for row in scopes], "};",
                f"const XbSehOwner xb_seh_owner_{name} = {{",
                "    0x%su, 0x%xu, 0x%xu, %du, xb_scopes_%s, %s," %
                (name, self.record["walker"], self.record["table"], len(scopes), name, body),
                "    0x%xu, {%s}" % (self.record["cookie"], ", ".join("0x%xu" % x for x in self.record["header"])), "};",
                f"void xb_fn_{name}(XbCpu *c) {{ {body}(c, 0x{name}u); }}",
                f"static void {body}(XbCpu *c, u32 entry)", "{", "    XB_ENTER(c);",
                *(["    u32 xb_part_sp = esp, xb_part_pc = rd32(esp);"] if self.guarded else []),
                "    switch (entry) {",
                *["    case 0x%xu: goto L_%08x;" % (p, p) for p in [self.addr, *sorted(self.roles)]],
                "    default: xb_trap(c, entry, 6u); return;", "    }"]

    def local_call(self, i):
        return ("{ u32 old_sp = esp; wr32(esp - 4u, 0x%xu); esp -= 4u; XB_SAVE(c); "
                "xb_seh_body_%08x(c, 0x%xu); XB_LOAD(c); "
                "if (esp != old_sp || rd32(esp - 4u) != 0x%xu) { xb_trap(c, 0x%xu, 6u); return; } }" %
                (i.addr+i.size, self.addr, i.ops[0][1], i.addr+i.size, i.addr))
