"""C text for a translated function: PortPipeline's raw-C form (only `#include "tc_rt.h"`, the exported function
and static helpers, no globals), clean under MSVC /W4 /WX.

The blocks print in goto form (labels, `goto`, `if (c) goto`, a jump table as `{ u32 g_ = E; switch (g_) { case
V: goto L; ... default: break; } <tail call> }`); structure.py / cfgstruct.py then lay it out as loops and ifs.
"""
from __future__ import annotations

import re

from . import expr as X
from . import vmx
from .emit_helpers import DEPS, HELPERS, ORDER
from .expr import render
from .ir import Assign, CallS, Comment, Goto, If, Ret, Store, Switch

CTYPE = {"flag": "u32", "bool": "u32"}
GOTO_TARGET = re.compile(r"\bgoto (L_\w+);")

FULL_ORDER = [("r", k) for k in range(8)] + [("f", k) for k in range(13)]  # px_a's parameters
FULL_ARGS = sorted(FULL_ORDER)
S_ORDER = [("s", k) for k in range(8)]  # px_b's last 8


def coerce(e, ty):
    """e as a value for a variable/field of type ty, with an explicit cast where C would narrow or convert."""
    ty = CTYPE.get(ty, ty)
    et = CTYPE.get(e.ty, e.ty)
    if et == ty:
        return e
    if (ty in X.FLOAT) != (et in X.FLOAT):
        return X.cast(ty, e)
    if ty in X.FLOAT:
        return e if ty == "f64" else X.cast(ty, e)
    if X.INT_BITS[et] > X.INT_BITS[ty]:
        return X.cast(ty, e)
    if (et in X.SIGNED) != (ty in X.SIGNED) and X.INT_BITS[et] == X.INT_BITS[ty]:
        return e        # same width: C converts without a warning
    return e


class Emitter:
    def __init__(self, ft, fn, short=False):
        self.ft, self.fn = ft, fn
        self.avals = {}
        self.short = short  # a call passing every field fills its TcArgs with one px_a

    def r(self, e):
        return render(e)

    def stmt(self, s, out, ind="    "):
        if isinstance(s, Comment):
            out.append(f"{ind}/* {s.text} */")
        elif isinstance(s, Assign):
            value = self.r(coerce(s.e, self.fn.ty(s.dst)))
            # Copy propagation can leave a register move to itself. Keep a
            # statement for a possible label, without clang-cl's self-assignment.
            if value == s.dst and getattr(self.ft.facts, "port", False):
                out.append(f"{ind}(void){value};")
            else:
                out.append(f"{ind}{s.dst} = {value};")
        elif isinstance(s, Store):
            if s.fn == "px_q":
                out.append(f"{ind}px_q({self.r(s.g)}, {self.r(s.addr)}, {self.r(coerce(s.val, 'f64'))});")
            else:
                vt = STORE_TYPES[s.fn]
                out.append(f"{ind}{s.fn}({self.r(coerce(s.addr, 'u32'))}, {self.r(coerce(s.val, vt))});")
        elif isinstance(s, CallS):
            # tc_call reads the TcArgs and never changes it, so a field already holding the same value in this
            # block is not written again (self.avals: field -> (text, variables it reads, whether it reads memory))
            sargs = self.stack_args(s.args)
            lines, new = [], {}
            for fld, k, e in s.args:
                if sargs is not None and fld == "s":
                    continue
                txt = self.r(coerce(e, 'f64' if fld == 'f' else 'u64'))
                new[(fld, k)] = (txt, set(IDENT.findall(txt)), e.has_load())
                if self.avals.get((fld, k), (None,))[0] != txt:
                    lines.append(f"{ind}a.{fld}[{k}] = {txt};")
            if sargs is not None:
                txt = self.r(coerce(sargs, "u32"))
                new[("S", 0)] = (txt, set(IDENT.findall(txt)), True)
                if self.avals.get(("S", 0), (None,))[0] != txt:
                    lines.append(f"{ind}px_sargs(&a, {txt});")
            if self.short:
                keys = sorted(k for k in new if k[0] in "rf")
                pa = None
                if keys == FULL_ARGS and ("S", 0) in new:
                    pa = f"{ind}px_a(&a, {', '.join(new[k][0] for k in FULL_ORDER)}, {new[('S', 0)][0]});"
                elif keys == FULL_ARGS and all(("s", k) in new for k in range(8)):
                    pa = f"{ind}px_b(&a, {', '.join(new[k][0] for k in FULL_ORDER + S_ORDER)});"
                if pa and ("sp", 0) not in new and len(pa.replace(' ', '')) < sum(len(x.replace(' ', '')) for x in lines):
                    lines = [pa]
            out += lines
            self.avals.update(new)
            if ("S", 0) in new:     # px_sargs wrote all 8 stack fields: a field's own remembered value is gone
                for k in range(8):
                    self.avals.pop(("s", k), None)
            elif any(k[0] == "s" for k in new):
                self.avals.pop(("S", 0), None)
            t = self.r(coerce(s.target, "u32"))
            jm = getattr(self.ft.facts, "jumps", {}).get(s.target.v & 0xFFFFFFFF) if isinstance(s.target, X.Const) else None
            if jm == "setjmp":
                # docs/x360/EXCEPTIONS_AND_LONGJMP.md: the host setjmp, in this function's own frame, on a runtime slot for the guest
                # jmp_buf at r3; xb_longjmp lands here with the value. The TcArgs fields written before it may have changed by then
                if s.note == "dead" or s.kind == "v":
                    out.append(f"{ind}(void)setjmp(*xb_setjmp_slot(&a));")
                else:
                    out.append(f"{ind}if (setjmp(*xb_setjmp_slot(&a))) r3 = xb_setjmp_landed(); else r3 = 0;")
                self.avals = {}
            elif jm == "longjmp":
                out.append(f"{ind}xb_longjmp(&a);")
            elif s.note == "dead" or s.kind == "v":
                out.append(f"{ind}(void)tc_call({t}, &a);")
            elif s.kind == "f":
                out.append(f"{ind}f1 = tc_callf({t}, &a);")
            else:
                out.append(f"{ind}r3 = tc_call({t}, &a);")
        elif hasattr(s, "c_lines"):    # exit_form.ExitRec
            out.extend(s.c_lines(self, ind))
        else:
            raise TypeError(s)
        self.forget(s)

    def forget(self, s):
        """Drop the remembered TcArgs fields that s may have changed: those reading a variable s writes, and after a
        store or a call (a callee may write memory) those reading memory."""
        if not self.avals:
            return
        w = set(s.writes()) if hasattr(s, "writes") else set()
        mem = isinstance(s, (Store, CallS))
        for key in [k for k, (_, vs, ld) in self.avals.items() if (vs & w) or (mem and ld)]:
            del self.avals[key]

    @staticmethod
    def stack_args(args):
        """The address of s0 when the call's 8 stack arguments are rd64 of 8 consecutive doublewords, else None."""
        s = [e for fld, _, e in args if fld == "s"]
        if len(s) != 8 or not all(isinstance(e, X.Call) and e.fn == "rd64" for e in s):
            return None
        ads = [e.args[0] for e in s]
        if all(isinstance(x, X.Const) for x in ads):
            return ads[0] if all(ads[k].v == ads[0].v + 8 * k for k in range(8)) else None
        return None

    def body(self):
        out = []
        blocks = self.fn.blocks
        refs = set()
        for b in blocks:
            refs |= set(b.term.succs())
        for n, b in enumerate(blocks):
            nxt = blocks[n + 1].label if n + 1 < len(blocks) else None
            self.avals = {}
            if b.label in refs:
                out.append(f"{b.label}:;")
            for s in b.stmts:
                self.stmt(s, out)
            t = b.term
            if isinstance(t, Goto):
                if t.label != nxt:
                    out.append(f"    goto {t.label};")
            elif isinstance(t, If):
                c = t.cond
                if t.yes == nxt:
                    out.append(f"    if ({self.r(X.lnot(c))}) goto {t.no};")
                else:
                    out.append(f"    if ({self.r(c)}) goto {t.yes};")
                    if t.no != nxt:
                        out.append(f"    goto {t.no};")
            elif isinstance(t, Switch):
                out.append(f"    {{ u32 g_ = {self.r(coerce(t.e, 'u32'))};")
                out.append("    switch (g_) {")
                for v, lab in t.cases:
                    out.append(f"    case {X.lit(v, 'u32') if v >= 10 else f'0x{v:x}u'}: goto {lab};")
                out.append("    default: break;")
                out.append("    }")
                for s in t.default:
                    if isinstance(s, Ret):
                        out.append(f"    {self.ret(s)}")
                    else:
                        self.stmt(s, out)
                out.append("    }")
            elif isinstance(t, Ret):
                out.append(f"    {self.ret(t)}")
        named = {m for x in out for m in GOTO_TARGET.findall(x)}
        return [x for x in out if not (x.endswith(":;") and x[:-2] not in named)]

    def ret(self, t):
        if t.e is None:
            return "return;"
        return f"return {self.r(coerce(t.e, self.ft.sig.ret))};"


DECL_TYPES = ("u32", "u64", "s32", "f64", "f32", "xv")
STORE_TYPES = {"wr8": "u8", "wr16": "u16", "wr32": "u32", "wr64": "u64", "wrf32d": "f64", "wrf64": "f64",
               "wr16r": "u16", "wr32r": "u32", "xv_st": "xv", "xv_stl": "xv", "xv_str": "xv", "xv_stew": "xv",
               "xv_steh": "xv", "xv_steb": "xv", "xv_stv": "xv", "tc_sync": "u32", "tc_lwsync": "u32", "tc_eieio": "u32", "tc_lwarx": "u32", "tc_ldarx": "u32", "tc_stwcx": "u32",
               "tc_stdcx": "u64", "tc_stg": "u64", "tc_stf": "f64", "tc_stfpscr": "u32"}


def declarations(names, fn):
    by = {}
    for n in sorted(names, key=natural):
        t = CTYPE.get(fn.ty(n), fn.ty(n))
        by.setdefault(t, []).append(n)
    out = []
    for t in sorted(by, key=lambda t: DECL_TYPES.index(t) if t in DECL_TYPES else 99):
        z = "0.0" if t in X.FLOAT else "{0}" if t == "xv" else "0"
        names_ = by[t]
        for k in range(0, len(names_), 12):
            out.append(f"    {t} " + ", ".join(f"{n} = {z}" for n in names_[k:k + 12]) + ";")
    return out


def natural(n):
    m = re.match(r"([a-z_]+)(\d*)(.*)", n)
    return (m.group(1), int(m.group(2)) if m.group(2) else -1, m.group(3))


IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
EXIT = re.compile(r"\bbreak;|\bgoto ")


def drop_after_endless(body):
    """Statements after a `for (;;)` loop that has no break or goto, up to the end of the block holding the loop,
    when no label is among them: nothing reaches them (the loop leaves only by return, or the judge model makes it
    endless, e.g. a counter kept in a register a mocked callee clears), and MSVC /W4 rejects unreachable code
    (C4702)."""
    n = 0
    while n < len(body):
        ln = body[n]
        ind = len(ln) - len(ln.lstrip(" "))
        if ln.strip() != "for (;;) {":
            n += 1
            continue
        close = " " * ind + "}"
        end = next((m for m in range(n + 1, len(body)) if body[m] == close), None)
        if end is None:
            return body
        stop = end + 1
        while stop < len(body) and (len(body[stop]) - len(body[stop].lstrip(" ")) >= ind or not body[stop].strip()):
            stop += 1
        if stop > end + 1 and not any(EXIT.search(x) for x in body[n + 1:end]) and \
                not any(x.endswith(":;") for x in body[end + 1:stop]):
            body = body[:end + 1] + body[stop:]
        n += 1
    return body


def function_text(ft, fn, structured=True, short=False):
    from . import structure
    em = Emitter(ft, fn, short)
    body = em.body()
    if structured:
        structure.CURRENT = f"{ft.entry:08x}"
        body = structure.structure(body)
    body = drop_after_endless(body)
    code = "\n".join(x for x in body if not x.strip().startswith("/*"))
    # TcArgs fields such as a.r12[0] are not local register references. Keep a real r12 on the RHS.
    named = {m.group() for m in IDENT.finditer(code) if not m.start() or code[m.start() - 1] != "."}
    params = {p[0] for p in ft.sig.params}
    local = [n for n in named if n in fn.types and n not in params and n != "g_" and n != "sp0" and n != "tcr12" and n != "tcr13" and not n.startswith("tcnv") and n not in ("ehland", "ehsp")]
    for extra in ("ct_", "sw_", "fl_", "jt_"):
        if extra in named and extra not in local:  # (a second text of the same function has it already)
            local.append(extra)
            fn.types.setdefault(extra, "u32")
    sig = ft.sig
    if sig.generic:
        used = [p for p in sig.params if p[0] in named]
        ptxt = ", ".join(f"{k} {n}" for n, k, _, _ in used) or "void"
        sig.params = used
        sig.text = f"{sig.ret} {sig.name}({ptxt})"
    out = ["#include \"tc_rt.h\"", ""]
    if "sp0" in named:                  # port form: the stack pointer arrives in tc_sp (tc_call sets it from TcArgs.sp)
        out += ["extern __declspec(thread) u32 tc_sp;", ""]
    for r in ("12", "13"):              # a funclet's parent frame (tc_call sets it from TcArgs.r12); the thread's processor block
        if f"tcr{r}" in named:
            out += [f"extern __declspec(thread) u32 tc_r{r};", ""]
    if any(n.startswith("tcnv") for n in named):
        out += ["extern __declspec(thread) const u64 *tc_nv;", ""]
    if "xb_setjmp_slot" in named:       # port form: the game's setjmp / longjmp (jumps.json), runtime/xb_call.c
        out += ["#include <setjmp.h>", "jmp_buf *xb_setjmp_slot(const TcArgs *a);", "u64 xb_setjmp_landed(void);", ""]
    if "xb_longjmp" in named:
        out += ["void xb_longjmp(const TcArgs *a);", ""]
    if "ehland" in named:                # port form: a landing for the game's catch blocks (eh.json), runtime/xb_eh.h
        from .eh import HEADER
        out += HEADER
    need = {h for h in HELPERS if h in named}
    for h in list(need):
        need |= set(DEPS.get(h, []))
    for h in ORDER:
        if h in need:
            out += [HELPERS[h], ""]
    port = bool(getattr(ft.facts, "port", False))   # port form: the SSE fast path of the vector helpers (vmx.SIMD)
    xvn = [n for n in named if n.startswith("xv_")]
    vh = vmx.helper_text(xvn, port=port)
    if port and vmx.helper_closure(xvn) & set(vmx.SIMD):
        out[2:2] = [vmx.SIMD_INCLUDE, ""]   # next to tc_rt.h's include: gen_xbox.py's build looks for it in the first lines
    if vh or "xv" in named:
        out += [vmx.TYPEDEF, ""]
        for h in vh:
            out += [h, ""]
    out.append(sig.text)
    out.append("{")
    decl = declarations(local, fn)
    if "xb_setjmp_slot" in named or "ehland" in named:
        # after xb_longjmp lands, a local changed since the setjmp holds its last value only if volatile (C11 7.13.2.1); the vectors
        # come back through tc_vr, which the runtime puts back
        decl = [d.replace("    ", "    volatile ", 1) if not d.startswith("    xv ") else d for d in decl]
    out += decl
    if "sp0" in named:
        out.append("    u32 sp0 = tc_sp;")
    if "tcr12" in named:
        out.append("    u32 tcr12 = tc_r12;")
    if "tcr13" in named:
        out.append("    u32 tcr13 = tc_r13;")
    for n in sorted(n for n in named if n.startswith("tcnv")):
        out.append(f"    u64 {n} = tc_nv[{n[4:]}];")
    if "tc_call" in named or "tc_callf" in named or "xb_longjmp" in named:
        out.append("    TcArgs a = {0};")
    if "ehland" in named:
        from .eh import landing_text
        out += landing_text(ft)
    for n, _, _, _ in sig.params:
        if n not in named:
            out.append(f"    (void){n};")
    if port:
        # Structuring can leave only clobber writes to a local. Preserve
        # their RHS (which can load guest state), just as for unused args.
        read = {m.group() for m in IDENT.finditer(code)
                if (not m.start() or code[m.start() - 1] != ".") and not code.startswith(" = ", m.end())}
        out += [f"    (void){n};" for n in sorted(set(local) - read)]
    out += body
    out.append("}")
    return "\n".join(out) + "\n"


LV = r"(?:[A-Za-z_]\w*|a\.[rfs]\[\d+\])"  # a local or a TcArgs field
ZERO = re.compile(rf"((?:{LV}=)*{LV})=(0ull|0\.0|0u);")


def compact(src):
    """The same C without optional whitespace, several statements to a line (sh2-translate's form for functions
    near DP's 60 KB cap). A space stays only between two identifier/number characters or two operator characters,
    so no token changes; the output has no string literals."""
    def idc(c):
        return c.isalnum() or c == "_"
    ops = set("+-*/%&|^<>=!~")
    out = []
    for ln in src.splitlines():
        ln = ln.strip()
        if ln.startswith("#"):
            out.append(ln)
            continue
        r = []
        for k, ch in enumerate(ln):
            if ch == " " and r and k + 1 < len(ln):
                left, right = r[-1], ln[k + 1]
                if not (idc(left) and idc(right)) and not (left in ops and right in ops):
                    continue
            r.append(ch)
        x = "".join(r)
        m = ZERO.fullmatch(x)
        p = ZERO.fullmatch(out[-1]) if out and m else None
        if p and p.group(2) == m.group(2):     # r4=0ull; r5=0ull;  ->  r4=r5=0ull;
            out[-1] = f"{p.group(1)}={m.group(1)}={m.group(2)};"
        elif m and not (out and out[-1].endswith((";", "{", "}"))):
            out.append(x + " ")  # not after a complete statement (a brace-less if's body): the space keeps it alone
        else:
            out.append(x)
    out = [x.rstrip() for x in out]
    joined, cur = [], ""
    for x in out:
        if x.startswith("#") or not x:
            if cur:
                joined.append(cur)
            joined.append(x)
            cur = ""
        elif cur and len(cur) + len(x) <= 160:
            cur += (" " if idc(cur[-1]) and idc(x[0]) else "") + x
        else:
            if cur:
                joined.append(cur)
            cur = x
    if cur:
        joined.append(cur)
    return "\n".join(joined) + "\n"
