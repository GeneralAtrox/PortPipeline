"""SH-4 FunctionTranslator methods, Rendering."""
from __future__ import annotations

from .translate_control import pr_switches
from .translate_model import (
    MASK_CMP, SELF_CMP, SQ_HELPERS, STATE, TranslateError, _mask_cmp, fill_call_args, h, re, regkey,
    saved_only, sink_steps, sq_callee_helpers, writes
)


class Rendering:
    def render(self, items):
        sig = self.sig
        frs = sorted((x for x in self.used if x.startswith("fr") and x[2:].isdigit()), key=regkey)

        def put(r):
            if r == "t":
                return "sh4_set_t(t);"
            return f"sh4_set_fr({r[2:]}, {r});" if r.startswith("fr") else f"sh4_set_r({r[1:]}, {r});"

        def get(r):
            if r == "t":
                return "t = sh4_t();"
            return f"{r} = sh4_fr({r[2:]});" if r.startswith("fr") else f"{r} = sh4_r({r[1:]});"
        ret_clean = None
        if sig.ret == "void" and (self.sp_input or self.recursive):
            # the port form's body hands back r0 all the same: DP's signature says nothing comes back, but a caller
            # in the port may take the original's r0 (the outer function the judge runs still returns nothing); so
            # does a recursion's, whose code after the self-call reads the inner run's r0 (V8 8c0e2600: tst r0,r0)
            self.use("r0")
            ret = "return r0;"
            # a function that writes fr0 and never r0 (no call either) returns a float DP typed as nothing (PenPen
            # 8c0c4610: fsca, then fmov fr1,fr0 in rts's slot): a caller reads fr0 = u2f(r0), so r0 carries fr0's bits
            wr = set().union(*((writes(i) or set()) for i in self.insns.values()))
            if self.sp_input and "fr0" in wr and "r0" not in wr:
                self.use("fr0")
                frs = frs if "fr0" in frs else sorted(frs + ["fr0"], key=regkey)
                self.helpers.add("f2u")
                ret = "return f2u(fr0);"
                ret_clean = "return f2u(sh4_fr(0));"
        elif sig.ret == "void":
            ret = "return;"
        elif sig.ret == "f32":
            self.use("fr0")
            frs = frs if "fr0" in frs else sorted(frs + ["fr0"], key=regkey)  # (a body that never writes fr0 returns its 0)
            ret = "return fr0;"
            self.helpers.add("u2f")
            ret_clean = "return sh4_fr(0);" if self.sp_input else "return u2f(r0);"
        elif sig.ret_reg:
            if not sig.ret_reg.startswith("r"):
                raise TranslateError(f"result register {sig.ret_reg}")
            self.use(sig.ret_reg)
            ret = f"return ({sig.ret}){sig.ret_reg};"
        elif sig.ret == "u64":
            self.use("r0", "r1")
            ret = "return ((u64)r1 << 32) | r0;"
        elif sig.ret in ("u32", "s32"):
            self.use("r0")
            ret = f"return ({sig.ret})r0;" if sig.ret == "s32" else "return r0;"
        else:
            raise TranslateError(f"result type {sig.ret}")
        # Include implicit return reads in call synchronization. A function
        # forwarding a callee's float can use FR0 only in its return above.
        regs = sorted((x for x in self.used if x.startswith("r") and x[1:].isdigit()), key=regkey)
        state = [r for r in regs + frs if r in self.state] + ["t"] * ("t" in self.state and "t" in self.used)
        # A call of the function itself leaves r1..r7 and fr0..fr11 as its own run ended them, as the original's bsr
        # does (DP's oracle runs a recursion: no mocked callee, so its "value before" a callee's junk is the inner
        # run's; PenPen 8c0cc294 passes on the r5 its inner run set): each return puts them in the caller's array
        # (body's last parameter so_out: rK at K, frK's bits at 8+K) and each self-call takes them back from its
        # own (so_in). Not the result register (r0, fr0 of an f32, ret_reg) nor runtime state.
        keep = [x for x in [f"r{k}" for k in range(1, 8)] + [f"fr{k}" for k in range(12)]
                if self.recursive and x in self.used and x not in self.state and x != "r0" and x != sig.ret_reg
                and not (x == "fr0" and sig.ret == "f32")]
        if any(x.startswith("fr") for x in keep):
            self.helpers.update(("u2f", "f2u"))

        def slot(x):
            return f"{8 + int(x[2:])}" if x.startswith("fr") else x[1:]
        keep_out = [f"so_out[{slot(x)}] = {f'f2u({x})' if x.startswith('fr') else x};" for x in keep]
        keep_in = [f"{x} = {f'u2f(so_in[{slot(x)}])' if x.startswith('fr') else f'so_in[{slot(x)}]'};" for x in keep]

        body = []
        for kind, x in items:
            if kind == "label":
                if x in self.labels_used:
                    body.append(f"L_{x:08x}:;")
                continue
            ind = "    " + " " * (len(x) - len(x.lstrip()))
            y = x.strip()
            if not y:
                continue
            if y.startswith("@SYNC_OUT:"):
                regs_ = [r for r in self.dirty_at(int(y[10:-1])) if r in state]
                if regs_:
                    body.append(ind + " ".join(put(r) for r in regs_))
            elif y.startswith("@SWAPPED_OUT:"):
                a = int(y[13:-1])
                regs_ = [r for r in sorted(self.dirty_out(a, self.dirty_in), key=regkey) if r in state]
                regs_ = [put(r) for r in regs_] + [get(r) for r in state if r in self.handover.get(a, ())]
                if regs_:
                    body.append(ind + " ".join(regs_))
            elif y.startswith("@SYNC_IN:"):
                a = int(y[9:-1])
                regs_ = sorted((r for r in self.live_out[a] & self.handover.get(a, self.state) if r in state
                                and (r != "r0" or a in self.handover)), key=regkey)
                if regs_:
                    body.append(ind + " ".join(get(r) for r in regs_))
            elif y.startswith("@FR0:"):
                a = int(y[5:-1])
                if "fr0" in self.live_out[a] and "fr0" not in self.state:
                    self.helpers.add("u2f")
                    self.use("fr0")
                    if "fr0" not in frs:
                        frs = sorted(frs + ["fr0"], key=regkey)
                    body.append(ind + "fr0 = u2f(r0);")
            elif y.startswith("@RETURN:"):
                a = int(y[8:-1])
                regs_ = [r for r in self.dirty_at(a) if r in state]
                fr0 = ["fr0"] if sig.fr0_result and "fr0" not in self.state else []  # compared at exit too (DP's fr0_results.txt)
                # FPUL as this body leaves it, for its caller (fpul_use)
                fpul = [ind + "sh4_set_fpul(fpul);"] if self.fpul_use()[1] else []
                back = [] if a in self.direct_rets else [ind + x for x in self.pr_dispatch()]
                puts = [ind + " ".join(put(r) for r in regs_)] if regs_ else []
                if back and self.returns_first(a):  # the state is handed over only where the function is left
                    body += [ind + put(r) for r in fr0] + fpul + back + puts
                else:
                    body += ([ind + " ".join(put(r) for r in regs_ + fr0)] if regs_ or fr0 else []) + fpul + back
                if keep_out:
                    body.append(ind + " ".join(keep_out))
                body.append(ind + ret)
            elif y.startswith("@RETURN_CLEAN:"):
                body += [ind + x for x in self.pr_dispatch(self.pr_lds)]
                if keep_out:
                    body.append(ind + " ".join(keep_out))
                body.append(ind + (ret_clean or ret))
            elif y.startswith("@RETURN_SWAPPED:"):
                if self.fpul_use()[1]:
                    body.append(ind + "sh4_set_fpul(fpul);")
                body += [ind + x for x in self.pr_dispatch()]
                if keep_out:
                    body.append(ind + " ".join(keep_out))
                body.append(ind + ret)
            elif y == "@SELF_ARGS@":
                # an r4..r7 the body takes from the runtime at entry (entry_args): the inner run's is the caller's
                # value at the self-call, as the original's bsr leaves it (Speed Devils 8c0b2ca0 passes r7 on)
                regs_ = sorted((r for r in self.entry_args() if r not in self.state and r in self.used), key=regkey)
                if regs_:
                    body.append(ind + " ".join(put(r) for r in regs_))
            elif y == "@SELF_IN@":
                if keep_in:
                    body.append(ind + " ".join(keep_in))
            elif y == "@SYNC_IN_ALL@":
                regs_ = [r for r in state if r != "r0"]
                if regs_:
                    body.append(ind + " ".join(get(r) for r in regs_))
            elif y.startswith("@PR:"):
                a, v = y[4:-1].split(":")
                if "pr" in self.live_out[int(a)]:
                    body.append(ind + f"pr = {v};")
            else:
                body.append(ind + y.replace("@SO_IN@", ", so_in" if keep else ""))
        body = fill_call_args(body) if self.fill_args else body
        out = ['#include "tc_rt.h"', ""]
        if any("tx_call(" in x for x in body):
            out += [
                "/* A call: DP's mocked callee gets r4..r7, the 8 stack words at r15 and r0..r3, and returns r0. */",
                "static u32 tx_call(u32 target, u32 r0, u32 r1, u32 r2, u32 r3, u32 r4, u32 r5, u32 r6, u32 r7,"
                " u32 r15)",
                "{",
                "    TcArgs b;",
                "    u32 i;",
                "    b.r[0] = r4; b.r[1] = r5; b.r[2] = r6; b.r[3] = r7;",
                "    b.rlo[0] = r0; b.rlo[1] = r1; b.rlo[2] = r2; b.rlo[3] = r3;",
                f"    for (i = 0; i < 8; i++) {{ b.fr[i] = {'sh4_fr(4 + i)' if self.sp_input else '0.0f'};"
                " b.s[i] = rd32(r15 + 4u * i); }",
                "    return tc_call(target, &b);",
                "}",
                "",
            ]
        out.append("@HELPERS@")
        if self.sp_input:
            out.append("/* SH-4 scratch registers use runtime state. */")
        extra = self.in_regs()
        if self.recursive or self.sp_input:
            k = sig.text.index("(")
            rest = sig.text[k + 1:]
            if extra:
                more = ", ".join(("f32 in_" if x.startswith("fr") else "u32 in_") + x for x in extra)
                rest = more + ")" if rest.strip() in ("void)", ")") else rest[:rest.rindex(")")] + ", " + more + ")"
            out.append("/* The function's body" + (", which calls itself" if self.recursive else "") +
                       ": sp and ret_addr are r15 and PR on entry. */")
            head = sig.text[:k].replace(sig.name, "body")
            if sig.ret == "void":
                head = head.replace("void", "u32", 1)
            line = "static " + head + "(u32 sp, u32 ret_addr" + (")" if rest.strip() in ("void)", ")") else ", " + rest)
            out.append(line[:-1] + ", u32 *so_out)" if keep else line)
        else:
            out.append(sig.text)
        out.append("{")
        if keep:
            out.append("    u32 so_in[20] = {0};")
        decl = regs + [x for x in ("t", "ss", "sq", "sm", "mach", "macl", "pr", "fpul") if x in self.used]
        import re as _re
        decl += sorted(set(_re.findall(r"\barg_s\d\b", "\n".join(body))))
        direct = {}
        if "params" in self.simplify:
            # a parameter whose register the body never writes is used by its own name (no register copy); so is a u32 one whose register
            # the body only steps from its own value (r4 += 4u, r5 = r5 << 2): the body assigns to the parameter itself
            code = [x for x in body if not x.strip().startswith("/*")]
            for name, kind, st in sig.params:
                if not (kind in ("u32", "s32") and st in [f"r{k}" for k in range(8)] and st in self.sim_live_in):
                    continue
                if not any(_re.search(rf"\b{st}\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)|\b{st}\s*(?:\+\+|--)", x) for x in code):
                    direct[st] = name if kind == "u32" else f"(u32){name}"
                    continue
                plain = [m.group(1) for x in code for m in _re.finditer(rf"\b{st}\s*=(?!=)([^;]*);", x)]
                if kind == "u32" and all(_re.search(rf"\b{st}\b", rhs) for rhs in plain):
                    direct[st] = name
            if direct:
                pat = _re.compile(r"\b(" + "|".join(direct) + r")\b")
                body = [x if x.strip().startswith("/*") else pat.sub(lambda m: direct[m.group(1)], x) for x in body]
        if self.simplify:   # `mov r3,r2; cmp/eq r3,r2` inlined is `r3 == r3`: its value (clang's -Wtautological-compare)
            body = [x if x.strip().startswith("/*") else MASK_CMP.sub(_mask_cmp, SELF_CMP.sub(lambda m: "1u" if m.group(2) == "==" else "0u", x))
                    for x in body]
            body = [_re.sub(r"^(\s*)if \(1u\) (goto \w+;)$", r"\1\2", x) for x in body if not _re.match(r"\s*if \(0u\) goto \w+;$", x)]
        if "struct" in self.simplify and not self.instrument:
            from . import structure as _st
            _st.CURRENT = f"{self.entry:08x}"     # names the function in SH4_CFG_LOG / SH4_CFG_DUMP diagnostics
            # Repeated layout searches across size-fitting passes can dominate large, branch-heavy functions.
            if len(self.primary) <= 4096 or len(self.leaders) <= 512:
                body = _st.structure(body)
            # a saved T, a switch target, the flag of a jump out of nested loops, a computed call target (only when the body names them)
            decl += ["ct_", "sw_", "fl_", "jt_"]
        body = pr_switches(sink_steps(body))
        if self.simplify:   # only the variables the simplified body still names
            import re as _re
            named = set(_re.findall(r"\w+", "\n".join(x for x in body if not x.strip().startswith("/*"))))
            regs = [r for r in regs if r in named]
            decl = [d for d in decl if d in named]
            frs = [r for r in frs if r in named]
        if decl:
            out.append("    u32 " + ", ".join(f"{d} = 0" for d in decl) + ";")
        if frs:
            out.append("    f32 " + ", ".join(f"{d} = 0.0f" for d in frs) + ";")
        if any("tc_call(" in x for x in body):
            out.append("    TcArgs a = {{0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0}};")
        if "sq" in self.helpers:
            q = self.sig.sq_window
            out.append("    SqQueues sq;")
            if any(re.search(r"\bsq_p\b", x) for x in body):
                out.append("    u32 sq_p = 0;")
            # the stream before the queue pointer went out through the queues (a pointer the function builds itself: empty queues)
            out.append(f"    sq_start(&sq, {'sh4_r(' + q[1:] + ')' if q in STATE else '0u'});")
        pmap = {}
        for name, kind, st in sig.params:
            if st in [f"r{k}" for k in range(8)]:
                pmap[st] = name
        live0 = self.sim_live_in if self.simplify else None
        for name, kind, st in sig.params:
            if st.startswith("fr"):  # (simplified: a parameter register the body overwrites before reading it is not copied in)
                if st not in frs or (live0 is not None and st not in live0):
                    out.append(f"    (void){name};")
                continue
            if st not in regs or (self.simplify and st not in self.sim_live_in) or st in direct:
                txt = "\n".join(body)
                # (a parameter the body only assigns, `param_r4 += 32u` where the original's pref read it: clang's
                # -Wunused-but-set-parameter wants a read, so it gets one)
                sets = len(_re.findall(rf"\b{name}\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)|\b{name}\s*(?:\+\+|--)|(?:\+\+|--)\s*{name}\b", txt))
                if st in direct and len(_re.findall(rf"\b{name}\b", txt)) > sets:
                    continue
                out.append(f"    (void){name};")     # (also a direct one the body never names: a halt)
        for r in regs:
            k = int(r[1:])
            if r in pmap:
                if (live0 is None or r in live0 or r in self.entry_dirty) and r not in direct:
                    kind = next(kd for nm, kd, st in sig.params if st == r)
                    if kind == "f32":
                        self.helpers.add("f2u")
                    out.append(f"    {r} = {'f2u(' + pmap[r] + ')' if kind == 'f32' else '(u32)' + pmap[r]};")
            elif r in extra:
                out.append(f"    {r} = in_{r};")
            elif r in self.live_in[self.entry] and (8 <= k <= 14 or r in self.sig.r_out or (self.sp_input and k < 4)):
                out.append(f"    {r} = sh4_r({k});")
            elif r in self.entry_args() and (live0 is None or r in live0):
                out.append(f"    {r} = sh4_r({k});")
            elif k == 15:
                out.append(f"    r15 = {'sp' if self.recursive or self.sp_input else h(self.f.entry_sp)};")
        fparams = {st: (name, kind) for name, kind, st in sig.params if st.startswith("fr")}
        for r in frs:
            if r in fparams:
                if live0 is None or r in live0 or r in self.entry_dirty:
                    name, kind = fparams[r]
                    if kind != "f32":
                        self.helpers.add("u2f")
                    out.append(f"    {r} = {name if kind == 'f32' else 'u2f(' + name + ')'};")
            elif r in extra:
                out.append(f"    {r} = in_{r};")
            elif (r in self.state and r in self.live_in[self.entry]) or (
                    live0 is not None and not self.sp_input and r in self.sim_live_real):
                # (a float no parameter names that the body reads at entry is the caller's, as the runtime holds it:
                # V8 8c04dfa8 pushes fr0..fr15 on a stack in the image, which the judge compares)
                out.append(f"    {r} = sh4_fr({r[2:]});")
        if "fpul" in decl:
            out.append("    fpul = sh4_fpul();")  # FPUL as the caller left it (fpul_use)
        if "t" in state and "t" in decl and "t" in self.live_in[self.entry]:
            out.append("    t = sh4_t();")     # its callers' T, handed back on a path that keeps it (TcTflag)
        if "pr" in self.used and "pr" in decl:
            out.append(f"    pr = {'ret_addr' if self.recursive or self.sp_input else h(self.f.sentinel)};")
        if self.recursive or self.sp_input:
            named = " ".join(out[out.index("{"):] + body)
            out += [f"    (void){x};" for x in ["sp", "ret_addr"] + [f"in_{r}" for r in extra] if not re.search(rf"= {x};", named)]
        if self.simplify and not self.sp_input and not any("sh4_frchg()" in x for x in body):
            # an argument register (r4..r7, fr4..fr11) the plain form's body reads before writing that nothing above
            # gives a value would start at the 0 of its declaration: silently wrong C (a value from the caller lost),
            # so it is refused instead. Registers the runtime holds (self.state, synced at calls and returns), the
            # callee-saved ones (saved and restored) and a body swapping banks (frchg syncs every fr) are left out. The
            # port form takes every unlisted r0..r7, fr4..fr11 as an in_ input; its fr0..fr3 at 0 is the judge's by
            # design (README "Entry reads"), so it is not checked.
            given = {m.group(1) for m in (_re.match(r"    (\w+) = ", x) for x in out) if m}
            unset = sorted(x for x in self.sim_live_real & set(decl + frs)
                           if x not in given and x not in self.state
                           and _re.fullmatch(r"r[4-7]|fr[4-9]|fr1[01]", x) and not saved_only(self, x))
            if unset:
                raise TranslateError(f"reads {', '.join(unset)} at entry, which no parameter or runtime state gives")
        if decl or frs:
            out.append("    " + " ".join(f"(void){d};" for d in decl + frs))
        out += body
        out.append("}")
        if self.recursive or self.sp_input:
            # an r4..r7 handed over (sig.r_out: a callee's output, or the function's own read by its callers) enters
            # as the runtime holds it, as in the plain form: a path that leaves it hands back the caller's value
            zero = ["0.0f" if x.startswith("fr") else f"sh4_r({x[1:]})" if x in self.sig.r_out else "0u" for x in extra]
            call = f"body({', '.join([h(self.f.entry_sp), h(self.f.sentinel)] + [n for n, _, _ in sig.params] + zero + ['so'] * bool(keep))})"
            out += ["", sig.text, "{"] + ["    u32 so[20] = {0};"] * bool(keep)
            out += [f"    (void){call};" if sig.ret == "void" else f"    return {call};", "}"]
        k = out.index("@HELPERS@")
        out[k:k + 1] = self.helper_lines()
        return "\n".join(out) + "\n"

    def helper_lines(self):
        """The static helpers the function uses: the bits of a float as an integer and back."""
        hs = []
        if "u2f" in self.helpers:
            hs.append("static f32 u2f(u32 x) { union { u32 u; f32 f; } v; v.u = x; return v.f; }")
        if "f2u" in self.helpers:
            hs.append("static u32 f2u(f32 x) { union { u32 u; f32 f; } v; v.f = x; return v.u; }")
        if "f_abs" in self.helpers:
            hs.append("static f32 f_abs(f32 x) { return u2f(f2u(x) & 0x7fffffffu); }")
        if "f_dn" in self.helpers:
            hs.append("/* A denormal as the SH-4's FPU reads it (FPSCR.DN=1): a signed zero. */")
            hs.append("static f32 f_dn(f32 x) { u32 u = f2u(x); return (u & 0x7f800000u) ? x : u2f(u & 0x80000000u); }")
        if "f_bits" in self.helpers:
            hs.append("/* The bits of an arithmetic result, a NaN as the judge's reference makes it (0x7fc00000). */")
            hs.append("static u32 f_bits(f32 x) { u32 u = f2u(x); "
                      "return (u & 0x7fffffffu) > 0x7f800000u ? 0x7fc00000u : u; }")
        if "f_nan" in self.helpers:
            hs.append("static f32 f_nan(f32 x) { return u2f(f_bits(x)); }")
        if hs:
            hs = ["/* The bits of a float as an integer and back (the SH-4's FPUL and register moves, fabs). */"] + hs
        if "sq" in self.helpers:
            hs = (SQ_HELPERS if "sqc" not in self.helpers else sq_callee_helpers()) + hs
        return hs + [""] if hs else hs
