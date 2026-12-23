"""Which Dreamcast functions can run a TcFpu step with FPSCR.PR=1 in the oracle, or have fcnvsd/fcnvds: the scope of
target.json stamp scope "fpu_pr_double" (targets/dreamcast_sh4/hooks.py), TcFpu's DN flush on double operands.

Nearest existing: core/sh4_asm.py - it parses a packet's asm.txt, which only a prepared function has, and a stamp is
taken for every harness; this decodes the catalog's bodies (state/function_bodies.txt) from the binary with the SH-4
translator's own decoder.

Without fpscr_model the oracle enters every function with PR=0 (TcOracle) and a mocked call leaves FPSCR as it was,
so PR changes only at the function's own lds or lds.l to FPSCR (or fpchg). A body with none of those words and no
fcnvsd/fcnvds is out of scope. Any other is followed instruction by instruction from PR=0: constants, FPSCR copies
from sts, or/and/xor/not with a known constant, sts.l pushes and lds.l @r15+ pops of FPSCR, literal-pool words. What
is not followed (an unknown value, a merge of two values, an indirect jump's targets, a local bsr, an instruction never
reached) is PR unknown, which is in scope; so is a body outside the binary. scope() is a superset: a wrong "in" only
costs a prepare.
"""
import hashlib
import pathlib
import struct
import sys

TCFPU = frozenset({"fadd", "fsub", "fmul", "fdiv", "fmac", "fsqrt", "fcmp/eq", "fcmp/gt", "fipr", "ftrv", "fsrra",
                   "float", "fcnvds", "fcnvsd", "ftrc"})  # TcFpu.OP_RE
WORDS = {0xF7FD}  # fpchg
MASKED = {0x406A, 0x4066, 0xF0AD, 0xF0BD}  # word & 0xF0FF: lds Rm,FPSCR; lds.l @Rm+,FPSCR; fcnvsd FPUL,DRn; fcnvds
SHIFT = {"shll": 1, "shll2": 2, "shll8": 8, "shll16": 16, "shlr": -1, "shlr2": -2, "shlr8": -8, "shlr16": -16}


def binary(cfg):
    """The workspace's binary bytes, or None when it is missing or its sha256 is not project.json's."""
    p = pathlib.Path(cfg.get("binary_path") or "")
    if not p.is_file():
        return None
    data = p.read_bytes()
    want = cfg.get("binary_sha256")
    return data if not want or hashlib.sha256(data).hexdigest() == str(want).lower() else None


def _tools():
    tx = pathlib.Path(__file__).resolve().parents[1] / "targets" / "dreamcast_sh4" / "translator"
    if str(tx) not in sys.path:
        sys.path.insert(0, str(tx))
    from sh4translate.decode import decode
    from sh4translate.translate_model import FPSCR_PR, R, SYSR, U32, writes
    return decode, FPSCR_PR, R, SYSR, U32, writes


def _const(code, base, x, c, t):
    """The known constants after x (registers x writes are forgotten unless x computes them)."""
    _, _, R, _, U32, writes = t
    o, n, m = x.op, R(x.n), R(x.m)
    c2 = {k: v for k, v in c.items() if k not in writes(x)}
    if o == "mov#":
        c2[n] = x.imm & U32
    elif o in ("mov.w@pc", "mov.l@pc") and 0 <= x.ea - base <= len(code) - (2 if o == "mov.w@pc" else 4):
        c2[n] = struct.unpack_from("<h" if o == "mov.w@pc" else "<I", code, x.ea - base)[0] & U32
    elif o == "mova":
        c2["r0"] = x.ea & U32
    elif o == "mov" and m in c:
        c2[n] = c[m]
    elif o == "add#" and n in c:
        c2[n] = (c[n] + x.imm) & U32
    elif o in ("add", "sub", "or", "and", "xor") and n in c and m in c:
        a, b = c[n], c[m]
        c2[n] = {"add": a + b, "sub": a - b, "or": a | b, "and": a & b, "xor": a ^ b}[o] & U32
    elif o in ("or#", "and#", "xor#") and "r0" in c:
        a, i = c["r0"], x.imm & 0xFF
        c2["r0"] = {"or#": a | i, "and#": a & i, "xor#": a ^ i}[o]
    elif o in SHIFT and n in c:
        s = SHIFT[o]
        c2[n] = (c[n] << s if s > 0 else c[n] >> -s) & U32
    elif o == "not" and m in c:
        c2[n] = ~c[m] & U32
    return c2


def _step(code, base, st, x, t):
    """(PR, {reg: PR bit of an FPSCR copy, "#s": pushed FPSCR PR bits}, constants) after x; None = unknown."""
    _, FPSCR_PR, R, SYSR, _, writes = t
    pr, fp, c = st
    o, n, m = x.op, R(x.n), R(x.m)
    fp2 = {k: v for k, v in fp.items() if k not in writes(x)}
    fpscr = SYSR.get(x.imm) == "fpscr"
    if o == "fpchg":
        pr = None if pr is None else pr ^ 1
    elif o == "sts" and fpscr:
        fp2[n] = pr
    elif o in ("or", "and", "xor") and ((n in fp and m in c) or (m in fp and n in c)):
        f, k = (fp[n], c[m]) if n in fp else (fp[m], c[n])
        bit = bool(k & FPSCR_PR)
        if o == "or":
            fp2[n] = 1 if bit else f
        elif o == "and":
            fp2[n] = f if bit else 0
        else:
            fp2[n] = f if not bit or f is None else f ^ 1
    elif o == "not" and m in fp:
        fp2[n] = None if fp[m] is None else fp[m] ^ 1
    elif o == "mov" and m in fp:
        fp2[n] = fp[m]
    elif o == "sts.l" and fpscr and n == "r15" and fp.get("#s", ()) is not None:
        fp2["#s"] = fp.get("#s", ()) + (pr,)
    elif o == "lds.l" and fpscr:
        if m == "r15" and fp.get("#s"):
            pr, fp2["#s"] = fp["#s"][-1], fp["#s"][:-1]
        elif m in c and 0 <= c[m] - base <= len(code) - 4:
            pr = int(bool(struct.unpack_from("<I", code, c[m] - base)[0] & FPSCR_PR))
        else:
            pr = None
    elif o == "lds" and fpscr:
        pr = int(bool(c[m] & FPSCR_PR)) if m in c else fp.get(m)
    return pr, fp2, _const(code, base, x, c, t)


def in_scope(code, base, entry, spans, t):
    """Whether the function at entry (body spans [lo, hi)) is in the scope (module docstring)."""
    if any(lo < base or hi > base + len(code) for lo, hi in spans):
        return True
    words = (code[o] | code[o + 1] << 8 for lo, hi in spans for o in range(lo - base, hi - base - 1, 2))
    if not any(w in WORDS or (w & 0xF0FF) in MASKED for w in words):
        return False
    decode = t[0]
    insns = {a: decode(code[a - base] | code[a - base + 1] << 8, a) for lo, hi in spans for a in range(lo, hi - 1, 2)}
    if any(i.op in ("fcnvsd", "fcnvds") for i in insns.values()):
        return True
    slots = {a + 2 for a, i in insns.items() if i.delayed}
    if any(i.op == "bsr" and i.ea in insns for a, i in insns.items() if a not in slots):
        return any(i.op in TCFPU for i in insns.values())  # a local subroutine: not followed
    succ = {}
    for a, i in insns.items():
        nx = a + (4 if i.delayed else 2)
        if a in slots or i.op in ("rts", "rte", "jmp", "braf"):
            succ[a] = []
        elif i.op == "bra":
            succ[a] = [i.ea] if i.ea in insns else []
        elif i.op in ("bt", "bf", "bt/s", "bf/s"):
            succ[a] = [b for b in (nx, i.ea) if b in insns]
        else:
            succ[a] = [nx] if nx in insns else []
    state, work = ({entry: (0, {}, {})}, [entry]) if entry in insns else ({}, [])
    at_pr = {}
    while work:
        a = work.pop()
        st, i = state[a], insns[a]
        for x in [i] + ([insns[a + 2]] if i.delayed and a + 2 in insns else []):
            at_pr[x.addr] = st[0] if at_pr.get(x.addr, st[0]) == st[0] else None
            st = _step(code, base, st, x, t)
        pr, fp, c = st
        if i.op in ("bsr", "bsrf", "jsr"):  # a mocked call: r0..r7 and PR (the return register) are the callee's
            lost = {f"r{k}" for k in range(8)} | {"pr"}
            fp = {k: v for k, v in fp.items() if k not in lost}
            c = {k: v for k, v in c.items() if k not in lost}
        for b in succ.get(a, ()):
            if b not in state:
                state[b] = (pr, fp, c)
                work.append(b)
                continue
            opr, ofp, oc = state[b]
            new = (opr if opr == pr else None, {k: (v if fp.get(k) == v else None) for k, v in ofp.items() if k in fp},
                   {k: v for k, v in oc.items() if c.get(k) == v})
            if new != (opr, ofp, oc):
                state[b] = new
                work.append(b)
    return any(x.op in TCFPU and at_pr.get(a) != 0 for a, x in insns.items())  # never reached: unknown


def scope(cfg, bodies_path):
    """(every function of the bodies file, those in scope), or None without the binary or the bodies file."""
    code = binary(cfg)
    if code is None or not pathlib.Path(bodies_path).is_file():
        return None
    base, t, bodies = int(str(cfg.get("load_address") or "0x8c010000"), 16), _tools(), {}
    for ln in pathlib.Path(bodies_path).read_text("utf-8").splitlines():
        w = ln.split()
        if len(w) == 3:
            bodies.setdefault(w[0].lower().rjust(8, "0"), []).append((int(w[1], 16), int(w[2], 16)))
    return set(bodies), {a for a, sp in bodies.items() if in_scope(code, base, int(a, 16), sp, t)}
