"""Closed integer leaves and the Win32 fast-entry ABI.
Nearest existing: x86core.leaf proves more general CFGs for the Xbox ABI.
"""
import re

from w32_access import accesses, spell
from w32_flow import WRITTEN

INTEGER = set("""mov movzx movsx lea nop add sub adc sbb cmp test and or xor inc dec
neg not shl shr sar rol ror clc stc cmc bswap""".split())
ARGS = {"esp", "ecx", "edx"}
PAIR = {"esp", "eax"}


def candidate(addr, steps):
    """Prove a contiguous, balanced leaf before decoded operands are released.
    No frame aliases, variable stack offsets, segment overrides or x87 effects.
    Check potentially aliasing object accesses before changing any state."""
    if not 1 <= len(steps) <= 20 or steps[-1].mn != "ret":
        return None
    pc, dirty, body, checks = addr, set(), [], []
    for s in steps:
        i = s.ins
        if s.addr != pc or s.labels or i.lock or i.rep or i.inline or i.fx is not None:
            return None
        pc += s.size
        if s is steps[-1]:
            m = re.fullmatch(r"esp \+= (\d+)u; goto xb_out;", s.text)
            if not m or i.size not in (1, 3) or not 4 <= int(m[1]) <= 65539:
                return None
            purge = int(m[1])-4
            if purge:
                body.append(f"esp += {purge}u;")
            return " ".join(body), checks, purge
        if s.mn not in INTEGER or s.flow or "c->" in s.text or "XB_" in s.text:
            return None
        for op in i.ops:
            if op[0] == "r" and op[1] == 4 and op[2] != 8:
                return None
            if op[0] == "m":
                if len(op) > 6 or op[2] == 4:
                    return None
                if op[1] == 4 and (s.mn == "lea" or op[2] is not None or not 4 <= op[4] <= 0xffff):
                    return None
        text = re.sub(r"\besp \+ 0x([0-9a-f]+)u", lambda m: f"esp + 0x{int(m[1],16)-4:x}u", s.text)
        found = accesses(text)
        if found is None or "esp" in text and not found:
            return None
        for a in found:
            if dirty.intersection(a.terms):
                return None
            va = spell(a.terms, a.constant)
            if "esp" not in a.terms:
                checks.append(f"(u32)(({va})-esp) > 0x{0xffffffff-3-a.size:x}u")
            # Even in a flat arena, reject writes to mutable executable pages.
            checks.append(f"!W_{'WRITE' if a.write else 'READ'}({va},{a.size}u)")
        dirty.update(m[1] for m in WRITTEN.finditer(text))
        body.append(text)


def inline(leaf, segments, bail):
    body, checks, _ = leaf
    # Slow continuation starts at the original CALL, before the omitted push.
    bad = " || ".join(dict.fromkeys(["W_VERIFY_CALL", "w_watch", f"(c->seg_null & {segments}u)", "!W_WRITE(esp-4u,4u)", *checks]))
    return f"{{ if ({bad}) {bail} {body} }}"


def signature(addr):
    return f"u64 xb_f_{addr:08x}(XbCpu *c, u32 esp, u32 ecx, u32 edx)"


def thunk(addr):
    name = f"xb_fn_{addr:08x}"
    sig = signature(addr)
    return [sig+";", f"void {name}(XbCpu *c)",
           f"{{ w_unpack(c,xb_f_{addr:08x}(c,c->esp,c->ecx,c->edx)); }}"]


def entry(addr, stale, split):
    name = f"xb_fn_{addr:08x}"
    sig = signature(addr)
    out = thunk(addr)
    if split:
        out.append(f"u32 {name}_fast0(XbCpu *, u32);")
    out += [sig, "{"]
    sync = "c->esp=esp; c->ecx=ecx; c->edx=edx;"
    if split:
        out += ["    "+sync, f"    if ({stale}) xb_slow_{addr:08x}(c, 1u);",
                f"    else (void){name}_fast0(c, 1u);", "    return w_result(c);", "}"]
    else:
        out += [f"    if ({stale}) {{ {sync} xb_slow_{addr:08x}(c, 1u); return w_result(c); }}"]
    return out


def single_return(addr, source, instructions):
    """Fuse the two paths only for an optional pure EAX move followed by
    RET. There is no call, branch, store, fault or yield before RET. Even
    originally read-only text can change. Keep both exact live-PC guards,
    and preserve the difference between a stale entry and a failed read."""
    if len(instructions) not in (1, 2) or addr not in instructions:
        return
    head, _, body = source.partition("    XB_ENTER(c);\n")
    if not head.endswith(f"void xb_fn_{addr:08x}(XbCpu *c)\n{{\n") or "owner_" in head:
        return
    pc, value = addr, "c->eax"
    if len(instructions) == 2:
        raw = instructions[addr]
        if len(raw) == 5 and raw[0] == 0xb8:
            value = f"0x{int.from_bytes(raw[1:], 'little'):x}u"
        elif raw in (b"\x8b\xc1", b"\x8b\xc2"):
            value = "ecx" if raw[-1] == 0xc1 else "edx"
        else:
            return
        move = f"    /* {addr:08x} mov */ eax = {value};\n"
        if not body.startswith(move):
            return
        body = body[len(move):]
        pc += len(raw)
    ret = instructions.get(pc)
    if ret != b"\xc3" and not (ret and len(ret) == 3 and ret[0] == 0xc2):
        return
    amount = 4 + int.from_bytes(ret[1:], "little")
    if body.rstrip() != (f"    /* {pc:08x} ret */ esp += {amount}u; goto xb_out;\n"
                         "xb_out:\n    XB_SAVE(c);\n}"):
        return
    sync = "c->esp=esp; c->ecx=ecx; c->edx=edx;"
    out = ['#include "w32_fast.h"', *thunk(addr), signature(addr), "{",
           "    u8 *const ram = w_ram;",
           f"    int precise = W_PRECISE(0u,0x{addr:x}u,0x{pc+len(ret)-1:x}u);",
           f"    if (precise) {{ {sync} }}"]
    if pc != addr:
        out += [f"    if (precise && w_live(0x{addr:x}u) && w_diff(0x{addr:x}u,{pc-addr}u))"
                f" {{ w_execute(c,0x{addr:x}u); return w_result(c); }}"]
    # w_ret can fault. An entry through the original precise dispatcher
    # hasn't spilled the move yet, whereas a failed fast stack check has.
    return out + [f"    u32 eax = {value};",
                  "    if (precise || W_INVALID(!W_READ(esp,4u))) {",
                  f"        if (!precise) {{ {sync} c->eax=eax; }}",
                  f"        if (w_live(0x{pc:x}u) && w_diff(0x{pc:x}u,{len(ret)}u))"
                  f" {{ c->eax=eax; w_execute(c,0x{pc:x}u); return w_result(c); }}",
                  f"        w_ret(esp); c->eax=eax; c->esp=esp+{amount}u;",
                  "    } else w_thread->ret = W_RD32(esp);",
                  f"    return ((u64)(esp+{amount}u)<<32)|eax;", "}"]


def precise_adapter(addr):
    return ['#include "w32.h"', f"void xb_fn_{addr:08x}(XbCpu *);", signature(addr), "{", "    c->esp=esp; c->ecx=ecx; c->edx=edx;",
            f"    xb_fn_{addr:08x}(c); return ((u64)c->esp<<32)|c->eax;", "}"]


def fast_rows(program, data, key, block):
    """Parallel to XbEntry. Never cast the external void callback to WFastFn."""
    block[0] = '#include "w32_fast.h"'
    values = []
    for i, addr in enumerate(data, 1):
        if program and addr in program.cacheable:
            block[i] += " "+signature(addr)+";"
            values.append(f"xb_f_{addr:08x}")
        else:
            values.append("NULL")
    block.append(f"WFastFn const fast_{key}[] = {{"+",".join(values)+"};")


def fast_index(groups, size, header):
    header[0] = '#include "w32_fast.h"'
    names = ["fast_"+g for g in groups]
    for i in range(0, len(names), 16):
        header.append("extern WFastFn const "+", ".join(n+"[]" for n in names[i:i+16])+";")
    header.append("static WFastFn const *const fast_rows[] = {"+(", ".join(names) or "NULL")+"};")
    header.append(f"WFastFn w_fast_entry(u32 i) {{ return fast_rows[i/{size}u][i%{size}u]; }}")


def call(fn, s, text):
    """Only the promoted path can skip spills. Re-enter the precise CALL
    before its push if a changed page or selector invalidates the summary."""
    p = fn.program
    tail = s.ends or "XB_LOAD" not in text
    direct = s.target in p.functions and s.target not in p.checked
    if not tail and s.mn == "call" and (direct or s.indirect) and "setjmp" not in text:
        if direct and s.target in p.leaves:
            return inline(p.leaves[s.target], p.segments[s.target], fn.bail(s.at))
        back = re.search(r"wr32\(esp - 4u, (0x[0-9a-f]+u)\)", text)[1]
        if direct:
            old = f"xb_call(c, 0x{s.target:x}u);"
            invoke = f"w_call(c, xb_f_{s.target:08x}, 0x{s.target:x}u, {back}"
            if p.gpr_mod[s.target] != 255 or p.gpr_in[s.target] != 255:
                text = f"if (w_watch || (c->seg_null & {p.segments[s.target]}u)) {fn.bail(s.at)} " + text
        else:
            old = f"xb_calli(c, t, 0x{s.addr:x}u);"
            invoke = f"w_icall(c, t, 0x{s.addr:x}u, {back}, &ic_{s.at}"
        if old in text:
            fn.calls[s.at] = s.target
            slot = "" if direct else f"static WFastIC ic_{s.at}; "
            text = text.replace(old, slot+f"u64 pair = {invoke}, esp, ecx, edx); esp = (u32)(pair >> 32); eax = (u32)pair;")
    elif direct and tail:
        text = text.replace(f"xb_call(c, 0x{s.target:x}u);", f"w_jump(c, xb_fn_{s.target:08x}, 0x{s.target:x}u);")
    else:
        text = re.sub(r"xb_call\(c, (0x[0-9a-f]+u)\); return;",
                      r"w_invoke(c, \1, w_thread->target); return;", text)
    text = text.replace("XB_SAVE(c);", f"@SAVE{s.at}:{s.before}@").replace("XB_LOAD(c);", f"@LOAD{s.after}@")
    if tail:
        return text
    body = f" if ({fn.stale}) {fn.bail(s.at+1)}"
    return text[:-2] + body + " }" if text.endswith(" }") else text + body


def declarations(texts):
    targets = sorted(set(re.findall(r"\bxb_f(?:n)?_[0-9a-f]{8}\b", " ".join(texts))))
    decls = [f"void {t}(XbCpu *);" if t.startswith("xb_fn") else f"u64 {t}(XbCpu *,u32,u32,u32);" for t in targets]
    return [" ".join(decls[i:i+8]) for i in range(0, len(decls), 8)]
