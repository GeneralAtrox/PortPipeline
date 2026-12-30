"""SH-4 FunctionTranslator methods, Branches."""
from __future__ import annotations

from .translate_model import (
    DR_OPS, FPSCR_PR, Insn, PR_OPS, R, SYSR, TranslateError, U32, dataclasses, disasm, fold_p0,
    fpscr_pool_word, h, re, sled_stop, writes
)


class Branches:
    def emit_branch(self, i: Insn, slot: Insn | None, consts):
        """C lines for a branch (with its slot folded in) and whether control falls through. A frchg in the slot
        swaps the banks before the branch takes effect: a call's (or tail call's) hand-over moves ahead of the
        swap; on a branch inside the body the slot hands over and takes back the banks itself."""
        L, nxt = self.emit_branch_body(i, slot, consts)
        if "@SLOT_FRCHG@" not in L:
            return L, nxt
        a = i.addr
        k = L.index("@SLOT_FRCHG@")
        sync = f"@SYNC_OUT:{a}@"
        rest = L[k + 1:]
        if any(x.startswith(("@RETURN", "@SYNC_IN_ALL")) for x in rest) and sync not in rest:
            raise TranslateError(f"frchg in the delay slot of a return at {a + 2:08x}")
        if i.op in ("bsr", "bsrf", "jsr", "bra", "braf", "jmp") and sync in rest:
            j = k + 1 + rest.index(sync)
            return L[:k] + [sync, "sh4_frchg();"] + L[k + 1:j] + L[j + 1:], nxt
        if sync in rest:
            raise TranslateError(f"frchg in the delay slot of a conditional call at {a + 2:08x}")
        self.slot_handover.add(a)
        return L[:k] + [sync, "sh4_frchg();", f"@SYNC_IN:{a}@"] + rest, nxt

    def emit_branch_body(self, i: Insn, slot: Insn | None, consts):
        o, a = i.op, i.addr
        L = []
        slot_lines = []
        sw = writes(slot) if slot else set()
        if slot and slot.op == "frchg" and o != "rts":
            slot_lines = ["@SLOT_FRCHG@"]
        elif slot:
            slot_lines = self.emit_insn(slot, consts)
        if o in ("bt", "bf"):
            self.use("t")
            cond = "t" if o == "bt" else "!t"
            if self.local(i.ea):
                L += self.cond_goto(cond, a, [f"goto {self.label(i.ea)};"])
            else:
                L += self.cond_goto(cond, a, self.call_stmt(h(i.ea), tail=True))
            return L, a + 2
        if o in ("bt/s", "bf/s"):
            self.use("t")
            neg = "" if o == "bt/s" else "!"
            if "t" in sw:
                L.append("{ u32 c_ = t;")
                # a slot with its own c_ (rotcl, rotcr, div1) would hide the saved T (C4456): it takes k_ instead
                L += [re.sub(r"\bc_\b", "k_", s) for s in slot_lines]
                cond = f"{neg}c_"
            else:
                L += slot_lines
                cond = f"{neg}t"
            if self.local(i.ea):
                L += self.cond_goto(cond, a, [f"goto {self.label(i.ea)};"])
            else:
                L += self.cond_goto(cond, a, self.call_stmt(h(i.ea), tail=True))
            if "t" in sw:
                L.append("}")
            return L, a + 4
        if o == "bra":
            L += slot_lines
            if i.ea == a and slot and slot.op == "nop":
                L.append(f"@SYNC_OUT:{a}@")
                L.append("tc_halt();")
            elif self.local(i.ea):
                L.append(f"goto {self.label(i.ea)};")
            else:
                if self.halts_at(i.ea):
                    L += self.call_stmt(h(i.ea), halt=True)
                else:
                    L += self.call_stmt(h(i.ea), tail=True)
            return L, None
        if o == "rts":
            if slot and slot.op == "frchg":
                if self.sig.ret == "f32":  # the banks swap on the way out: everything is handed over first, and nothing comes back
                    raise TranslateError(f"a float result with frchg in the return's delay slot at {a + 2:08x}")
                return [f"@SYNC_OUT:{a}@", "sh4_frchg();", f"@RETURN_SWAPPED:{a}@"], None
            L += slot_lines
            L.append(f"@RETURN:{a}@")
            return L, None
        if o == "bsrl":
            self.use("pr")
            L += slot_lines
            return L + [f"pr = {h(a + 4)};", f"goto {self.label(i.ea)};"], None
        if o in ("bsr", "bsrf", "jsr"):
            if o == "bsr":
                tgt = h(i.ea)
                const = i.ea
            else:
                reg = R(i.m)
                self.use(reg)
                d = self.dec_used.get(a)
                const = d[1] if d and d[0] == "const" else None
                expr = reg if o == "jsr" else f"{reg} + {h(a + 4)}"
                if const is not None:
                    tgt = h(const)
                elif reg in sw:
                    L.append(f"{{ u32 g_ = {expr};")
                    tgt = "g_"
                else:
                    tgt = expr
            L += slot_lines
            if const is None and o != "bsr":
                L += self.sentinel_exit(a, tgt)
            if self.pr_read:
                self.use("pr")
                L.append(f"@PR:{a}:{h(a + 4)}@")
            halt = const is not None and self.halts_at(const)
            L += self.call_stmt(tgt, halt=True) if halt else self.call_stmt(tgt)
            if tgt == "g_":
                L.append("}")
            return L, (None if halt else a + 4)
        if o in ("braf", "jmp"):
            reg = R(i.m)
            self.use(reg)
            d = self.dec_used.get(a)
            const = d[1] if d and d[0] == "const" else None
            expr = reg if o == "jmp" else f"{reg} + {h(a + 4)}"
            tgts = self.switches.get(a)
            if const is not None and not tgts:
                L += slot_lines
                if self.local(const):
                    L.append(f"goto {self.label(const)};")
                elif self.halts_at(const):
                    L += self.call_stmt(h(const), halt=True)
                else:
                    L += self.call_stmt(h(const), tail=True)
                return L, None
            if o == "jmp" and not tgts and self.holds_entry_pr(a, reg):
                # a return through the copy of PR the function kept (`sts pr,rN` ... `jmp @rN`): to the caller, whatever PR now holds
                L += slot_lines
                self.direct_rets.add(a)
                L.append(f"@RETURN:{a}@")
                return L, None
            L.append(f"{{ u32 g_ = {expr};")
            L += slot_lines
            if tgts:
                L.append("switch (g_) {")
                for x in sorted(set(tgts)):
                    if self.local(x):
                        L.append(f"case {h(x)}: goto {self.label(x)};")
                        if getattr(fold_p0, "ce", 0) and fold_p0(x & 0x00FFFFFF) == x and x & 0x00FFFFFF != x:
                            # a Windows CE table holds the window form (0x000xxxxx): it is the same code
                            L.append(f"case {h(x & 0x00FFFFFF)}: goto {self.label(x)};")
                        elif a in self.__dict__.get("p0_tables", ()):
                            # the table's words are in the P0 mirror (0x0c...): the same code
                            L.append(f"case {h(x & 0x1FFFFFFF)}: goto {self.label(x)};")
                L.append("default: break;")
                L.append("}")
            if o == "jmp":
                L += self.sentinel_exit(a, "g_")
            L += sled_stop(self, a) or self.call_stmt("g_", tail=True)
            L.append("}")
            return L, None
        raise TranslateError(f"not a branch: {disasm(i)}")

    def fpu_modes(self):
        """FPSCR.SZ and PR at every instruction, followed along the control flow from the ABI's entry state (both 0;
        a callee returns with them as they were, DP's mocked callee). With SZ=1 an fmov moves a 64-bit pair: it is
        renamed fmov.d (fmov.d@_ld, ...). PR also changes at an `lds Rm,FPSCR` of a function whose FPSCR is state
        (fpscr_free: Rm is FPSCR read by sts and changed by `or`/`and` with constants; Spawn's library sets PR around
        its double code and clears it before its calls): the PR it loads is followed through those. With PR=1 the
        instructions with a double form are renamed OP.dr (DR_OPS: the runtime's pair helpers); the others are
        refused (undefined with PR=1). Paths may meet with PR different (Spawn 8c5f6ef0: one clears it, the other
        does at the join), or an lds loads a PR this does not follow (TC 8c0611d8, just before its rts): PR is then
        unknown (None) until an lds sets it again, and any instruction whose meaning PR changes is refused there."""
        ldss = {a for a, i in self.insns.items() if i.op == "lds" and SYSR.get(i.imm) == "fpscr"}
        self.sz_call = {}   # FPSCR.SZ its callee starts in, per call (call_stmt: its SZ at return, sz_exits)
        if not self.entry_sz and not any(self.insns[a].op in ("fschg", "fpchg") for a in self.insns) \
                and not (ldss and self.sig.fpscr_state) and not self.sig.sz_exits:
            if any(i.op in ("fcnvsd", "fcnvds") for i in self.insns.values()):
                raise TranslateError("fcnvsd/fcnvds with FPSCR.PR=0 (undefined) or set where DP cannot follow it")
            return
        ldls = any(i.op == "lds.l" and SYSR.get(i.imm) == "fpscr" for i in self.insns.values())
        free = self.fpscr_free() if ldss or ldls else set()
        self._fpscr_free = None     # (worked out again where it is emitted, after the renaming below)

        def step(st, x):
            sz, pr, fp, c = st
            o, n, m = x.op, R(x.n), R(x.m)
            if o == "fschg" and not pr:
                sz ^= 1
            elif o == "fpchg" and pr is not None:
                pr ^= 1
            fp2 = {k: v for k, v in fp.items() if k not in writes(x)}
            if o == "sts" and SYSR.get(x.imm) == "fpscr":
                fp2[n] = pr
            elif o in ("or", "and") and n in fp and m in c:
                k = bool(c[m] & FPSCR_PR)    # PR set (or) or cleared (and) is known whatever it was
                fp2[n] = (1 if k else fp[n]) if o == "or" else (fp[n] if k else 0)
            elif o in ("or", "and") and m in fp and n in c:     # (the constant in n: fpscr_free's swapped form)
                k = bool(c[n] & FPSCR_PR)
                fp2[n] = (1 if k else fp[m]) if o == "or" else (fp[m] if k else 0)
            elif o == "xor" and n in fp and m in c:     # PR flipped where the constant has it (fpscr_free checked the rest)
                fp2[n] = fp[n] if not c[m] & FPSCR_PR or fp[n] is None else fp[n] ^ 1
            elif x.addr in getattr(self, "_pr_keep", ()) and n in fp:   # (bits that leave PR alone: fpscr_free)
                fp2[n] = fp[n]
            elif o == "mov" and m in fp:
                fp2[n] = fp[m]
            elif o == "lds" and SYSR.get(x.imm) == "fpscr" and x.addr in free:
                pr = fp.get(m, 0 if m in c else None)   # None: not known (TC 8c0611d8; a word from the frame)
            elif o == "sts.l" and SYSR.get(x.imm) == "fpscr" and n == "r15" and fp.get("#fsv", ()) is not None:
                fp2["#fsv"] = fp.get("#fsv", ()) + ((sz, pr),)     # (the modes the frame now holds, popped below)
            elif o == "lds.l" and SYSR.get(x.imm) == "fpscr" and x.addr in free and m == "r15" and fp.get("#fsv"):
                (sz, pr), fp2["#fsv"] = fp["#fsv"][-1], fp["#fsv"][:-1]
            elif o == "lds.l" and SYSR.get(x.imm) == "fpscr" and x.addr in free:
                k = fpscr_pool_word(self, m, c)         # (a pool constant, else a word fpu_quiet_after allows)
                pr = None if k is None else int(bool(k & FPSCR_PR))
            c2 = self.const_step(x, c)
            if o in ("shll", "shll2", "shll8", "shll16") and n in c:   # (a PR mask built as `mov #8,r2; shll16 r2`)
                c2[n] = (c[n] << {"shll": 1, "shll2": 2, "shll8": 8, "shll16": 16}[o]) & U32
            elif o == "not" and m in c:     # (its complement, for `and`: as fpscr_free's konst)
                c2[n] = ~c[m] & U32
            return sz, pr, fp2, c2

        # A return goes where PR points (pr_flow): a local subroutine's rts to its own call's return only, in the
        # modes it was called with (PS2 8c18bf20 calls one subroutine with SZ=0 and SZ=1). Where PR is not followed
        # (an `lds Rm,pr`, or it is lost), every return goes to every pr_targets address, as it always did.
        at = None
        if self.local_calls and not any(i.op == "lds" and i.imm == 2 for i in self.insns.values()):
            at = self.pr_flow(step, sens=True)
        if at is None:
            at = self.pr_flow(step, sens=False)
        for a, i in list(self.insns.items()):
            sz, pr = at.get(a, (0, 0))
            if pr is None and (i.op in PR_OPS and not (i.op in ("fneg", "fabs") and i.n % 2 == 0) or i.op in ("fldi0", "fldi1")):
                raise TranslateError(f"FPSCR.PR not known (paths meet with it different, or loaded) at {a:08x}: {disasm(i)}")
            if pr and i.op in DR_OPS:
                regs = [i.n] + ([i.m] if i.op in ("fadd", "fsub", "fmul", "fdiv", "fcmp/eq", "fcmp/gt") else [])
                if any(k % 2 for k in regs):
                    raise TranslateError(f"double precision (FPSCR.PR=1) at {a:08x} on an odd register: {disasm(i)}")
                i = self.insns[a] = dataclasses.replace(i, op=i.op + ".dr")
            elif pr and i.op in ("fneg", "fabs") and i.n % 2 == 0:
                pass    # DRn's sign is fr n's: the single form on fr n does the same
            elif pr and (i.op in PR_OPS or i.op in ("fldi0", "fldi1")):
                raise TranslateError(f"double precision (FPSCR.PR=1) at {a:08x}: {disasm(i)}")
            elif i.op in ("fcnvsd", "fcnvds"):
                raise TranslateError(f"{i.op} with FPSCR.PR=0 (undefined) at {a:08x}")
            if sz and (i.op == "fmov" or i.op.startswith("fmov.s@")):
                self.insns[a] = dataclasses.replace(i, op=i.op.replace("fmov.s", "fmov.d") if "@" in i.op else "fmov.d")

    def pr_flow(self, step, sens):
        """fpu_modes' flow: (SZ, PR) at every instruction. Each path's state is followed per (address, PR, saved PRs) when sens: PR is the
        caller's at the entry (-1), a call's return after it, pushed by `sts.l pr,@-r15` and popped by `lds.l @r15+,pr`; an rts goes to PR
        (nowhere for the caller's), or to every pr_targets address where PR is not known. Without sens (or past a bound, then None) each
        address has one state and a local subroutine's rts goes to every pr_targets address."""
        k0 = (self.entry, -1, ()) if sens else (self.entry, None, ())
        mode = {k0: (self.entry_sz, 0, {}, {})}
        atk = {}
        work = [k0]
        while work:
            key = work.pop()
            a, pv, sv = key
            st = mode[key]
            i = self.insns[a]
            for x in [i] + ([self.insns[a + 2]] if i.delayed and a + 2 in self.insns else []):
                atk[x.addr, pv, sv] = st[:2]
                st = step(st, x)
                if sens and x.op == "sts.l" and x.imm == 2 and x.n == 15:
                    sv = sv + (pv,)
                elif sens and x.op == "lds.l" and x.imm == 2:
                    pv, sv = (sv[-1], sv[:-1]) if sv and x.m == 15 else (None, sv)
            sz, pr, fp, c = st
            if i.op in ("bsr", "bsrf", "jsr"):
                self.sz_call[a] = sz    # (after its delay slot: `bsr f; fschg` runs f in the other mode)
            x = self.sz_exit(i, c, sz)
            if x is not None:   # a callee that returns with SZ changed (sz_exits): the C sets it after the call
                sz = x
            if i.op in ("bsr", "bsrf", "jsr"):     # the callee returns with the modes as they were (DP's mock)
                lost = {f"r{k}" for k in range(8)} | {"pr"}
                fp = {k: v for k, v in fp.items() if k not in lost}
                c = {k: v for k, v in c.items() if k not in lost}
            if sens and i.op in ("bsr", "bsrf", "jsr", "bsrl"):
                pv = a + 4
            nxt = [(b, pv, sv) for b in self.succ.get(a, ())]
            if not sens and ((i.op == "lds" and i.imm == 2) or (i.op == "rts" and self.local_calls)):
                nxt += [(b, None, ()) for b in sorted(self.pr_targets)]  # (a local subroutine's rts: one of them)
            elif sens and i.op == "rts" and pv != -1:
                nxt += [(pv, pv, sv)] if pv in self.pr_targets else [(b, b, sv) for b in sorted(self.pr_targets)]
            if len(sv) > 8 or len(mode) > 64 * len(self.insns):
                return None     # (PR saved deeper than any library does, or too many states: not followed)
            for kb in nxt:
                b = kb[0]
                if b not in self.insns:
                    continue
                if kb not in mode:
                    mode[kb] = (sz, pr, fp, c)
                    work.append(kb)
                    continue
                osz, opr, ofp, oc = mode[kb]
                if osz != sz:
                    raise TranslateError(f"FPU modes (FPSCR.SZ) differ where paths meet at {b:08x}")
                npr = opr if opr == pr else None
                nfp = {k: (v if fp.get(k) == v else None) for k, v in ofp.items() if k in fp}
                nc = {k: v for k, v in oc.items() if c.get(k) == v}
                if (npr, nfp, nc) != (opr, ofp, oc):
                    mode[kb] = (sz, npr, nfp, nc)
                    work.append(kb)
        at = {}
        for (a, _, _), (sz, pr) in sorted(atk.items(), key=lambda kv: kv[0][0]):
            if a in at and at[a][0] != sz:  # (one address run in both modes: a subroutine called with each)
                raise TranslateError(f"FPU modes (FPSCR.SZ) differ where paths meet at {a:08x}")
            at[a] = (sz, pr if a not in at or at[a][1] == pr else None)
        return at

    def sz_exit(self, i, consts, sz):
        """The FPSCR.SZ a call (bsr, jsr @rN of a constant) returns with when its callee changes it (Signature.sz_exits)
        and sz is its SZ at the call, else None (unknown: kept, as the oracle keeps it)."""
        if not self.sig.sz_exits or i.op not in ("bsr", "jsr") or sz is None:
            return None
        t = i.ea if i.op == "bsr" else consts.get(R(i.m))
        x = self.sig.sz_exits.get(t, "")[sz:sz + 1]
        return int(x) if x in ("0", "1") else None
