"""Compare walked instructions against Capstone x86-32 detail, independently of the lifter.
Usage: python check_decoder.py WORKSPACE [--sample N]. Requires Capstone 5.
All instructions get length checks. For translated instructions compare the mnemonic and
architectural operands after accounting for the IR's implicit operands and aliases.
"""
import argparse
import collections
import contextlib
import pathlib
import subprocess
import tempfile
import random
import sys

import capstone as cs

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "translator"))

REG = {8: "al cl dl bl ah ch dh bh".split(), 16: "ax cx dx bx sp bp si di".split(),
       32: "eax ecx edx ebx esp ebp esi edi".split()}
D9 = {0xf0: "f2xm1", 0xf1: "fyl2x", 0xf2: "fptan", 0xf3: "fpatan", 0xf4: "fxtract",
      0xf5: "fprem1", 0xf9: "fyl2xp1", 0xfb: "fsincos", 0xfd: "fscale", 0xfe: "fsin", 0xff: "fcos"}
STRINGS = {"movs", "cmps", "stos", "lods", "scas"}
PREDICATES = "eq lt le unord neq nlt nle ord".split()


def disassembler():
    engine = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
    engine.detail = True
    return engine


def operand(o):
    kind, n = o[:2]
    if kind == "r":
        return REG[o[2]][n], o[2]
    if kind == "seg":
        return ("es", "cs", "ss", "ds", "fs", "gs")[n], 16
    if kind == "i":
        return "imm", n, o[2]
    if kind == "j":
        return "imm", n, 32
    if kind == "m":
        base, index = (None if i is None else REG[32][i] for i in o[1:3])
        return "mem", base, index, o[3], o[4], o[5], len(o) > 6 and bool(o[6])
    if kind == "st":
        return "st(%d)" % n, 80
    if kind == "x":
        return "xmm%d" % n, 128
    if kind == "q":
        return "mm%d" % n, 64
    raise ValueError(o)


def translated(ins):
    mn, ops = ins.mn, ins.ops
    mn = {"getseg": "mov", "setseg": "mov", "pushseg": "push", "popseg": "pop"}.get(mn, mn)
    if mn == "rdtsc" and ops == ("record",):
        return mn, []  # The scripted result has no encoded operand.
    if mn in ("in", "out"):
        port, width = ops
        acc = ("r", 0, width)
        ops = (acc, port) if mn == "in" else (port, acc)
    if mn == "ftrans":
        return D9[ops[0]], []
    if mn in STRINGS:
        return mn + {8: "b", 16: "w", 32: "d"}[ops[0]], [ops[1]]
    if mn in ("fst", "fist"):
        mn, ops = mn + "p" * ops[1], ops[:1]
    elif mn in ("fcom", "ficom", "fcomi"):
        if len(ops) == 3 and ops[2]:
            mn = "fu" + mn[1:]
        mn = mn.removesuffix("i") + "p" * ops[1] + ("i" if ins.mn == "fcomi" else "")
        if ops[1] == 2 and ops[0] != ("st", 1):
            raise ValueError("double-pop comparison requires ST1")
        ops = ops[:0 if ops[1] == 2 else 1]
    elif mn == "fcmov":
        mn, ops = mn + ops[1], (("st", 0), ops[0])
    elif mn.startswith("f") and len(ops) == 3:
        mn, ops = mn + "p" * ops[2], ops[:2]
    return mn, [operand(o) for o in ops]


def reference(r):
    mn = r.mnemonic.split()[-1]
    if mn[:-1] in STRINGS and r.opcode[0] in (0xa4, 0xa5, 0xa6, 0xa7, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf):
        # Capstone omits the F2 repeat prefix on unconditional MOVS.
        return mn, [next((b for b in reversed(r.bytes[:-1]) if b in (0xf2, 0xf3)), None)]
    if mn.startswith("prefetch") or mn in ("wait", "sfence", "wbinvd"):
        return "nop", []
    mn = {"pushal": "pushad", "popal": "popad", "sal": "shl", "movntps": "movaps", "movntq": "movq"}.get(mn, mn)
    ops = []
    for i, o in enumerate(r.operands):
        bits = o.size * 8
        if o.type == cs.CS_OP_REG:
            ops.append((r.reg_name(o.reg), bits))
        elif o.type == cs.CS_OP_MEM:
            m = o.mem
            fs = mn != "lea" and r.reg_name(m.segment) == "fs"
            ops.append(("mem", r.reg_name(m.base), r.reg_name(m.index), m.scale, m.disp & 0xffffffff, bits, fs))
        elif o.type == cs.CS_OP_IMM:
            if mn in ("ret", "enter"):
                bits = 16 if not i else 8
            elif mn in ("shl", "shr", "sar", "rol", "ror", "rcl", "rcr", "shld", "shrd"):
                bits = 8
            ops.append(("imm", o.imm & ((1 << bits) - 1), bits))
        else:
            raise ValueError(o.type)
    if r.opcode[0] == 0x8e and r.modrm >= 192:  # only the low word is read
        ops[1] = REG[16][r.modrm & 7], 16
    if mn in ("fnsave", "frstor"):
        ops[0] = (*ops[0][:5], 16 if 0x66 in r.prefix else 32, ops[0][-1])
    if mn == "les":
        ops[1] = (*ops[1][:5], ops[0][1]+16, ops[1][-1])
    if mn == "ret" and not ops:
        ops = [("imm", 0, 16)]
    if mn == "enter" and ops[-1] == ("imm", 0, 8):
        ops.pop()
    if mn == "xchg" and 0x91 <= r.opcode[0] <= 0x97:
        ops.reverse()
    if mn == "fxch" and len(ops) == 2:
        ops.pop(0)
    if mn.startswith(("fadd", "fmul", "fsub", "fdiv", "fiadd", "fimul", "fisub", "fidiv")) and len(ops) == 1:
        ops.insert(1 if mn.endswith("p") else 0, ("st(0)", 80))
    if mn.startswith("cmp") and mn[3:-2] in PREDICATES and mn[-2:] in ("ss", "ps"):
        ops.append(("imm", PREDICATES.index(mn[3:-2]), 8))
        mn = "cmp" + mn[-2:]
    return mn, ops


def difference(ins, ref):
    if ref is None or ins.size != ref.size:
        return "size", (ins.size, ref and ref.size)
    if ins.mn is None:
        return None
    try:
        m, a = translated(ins)
        n, b = reference(ref)
    except (ValueError, KeyError, IndexError, TypeError) as exc:
        return "operands", str(exc)
    if m != n:
        return "mnemonic", (m, n)
    if ins.lock != (ref.prefix[0] == 0xf0):
        return "lock", (ins.lock, ref.prefix[0])
    if a != b:
        return "operands", (a, b)
    return None


# Unicorn loses sticky x87 flags. Optional 32-bit helper, built in an x86 MSVC
# prompt. Compile a fixed catalog of single instructions, never guest code.
# Every memory form addresses only the private ten-byte argument at [ecx].
@contextlib.contextmanager
def hardware():
    engine = disassembler()
    cases = []
    for op in range(0xd8, 0xe0):
        for mod in [*range(0xc0, 256), *range(1, 64, 8)]:
            r = next(engine.disasm(bytes([op, mod]), 0, 1), None)
            if not r or not r.mnemonic.startswith("f") or r.mnemonic.startswith(("fcmov", "fnstenv", "fldenv",
                    "frstor", "fnsave", "fsetpm", "fdisi", "feni")):
                continue
            if op == 0xd9 and mod in D9 and mod not in (0xf4, 0xf5, 0xfd):
                continue
            cases.append("case %d: __asm { lea ecx, buf[108] } __asm { _emit %d } __asm { _emit %d } break;" % (op*256+mod, op, mod))
    source = r"""
#include <stdio.h>
#include <fcntl.h>
#include <io.h>
int main(void) {
    unsigned char buf[120];
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
    while (fread(buf, 1, 120, stdin) == 120) {
        unsigned short key = *(unsigned short*)(buf+118);
        if (key < 256) {
            __asm { movups xmm0, buf }
            __asm { movups xmm1, buf[16] }
            switch (key) {
                case 0x58: __asm { addps xmm0, xmm1 } break;
                case 0x59: __asm { mulps xmm0, xmm1 } break;
                case 0x5c: __asm { subps xmm0, xmm1 } break;
                case 0x5e: __asm { divps xmm0, xmm1 } break;
                default: return 2;
            }
            __asm { movups buf, xmm0 }
            fwrite(buf, 1, 120, stdout); fflush(stdout);
            continue;
        }
        *(unsigned short*)buf |= 63;
        if (key == 0xd929) buf[108] |= 63;
        if (key == 0xdd20) {
            __asm { _emit 0x66 }
            __asm { frstor buf }
        } else {
            __asm { frstor buf }
        }
        switch (key) {
            case 0xdd20: case 0xdd21: case 0xdd30: case 0xdd31: break;
            CASES
            default: return 2;
        }
        __asm { pushfd }
        __asm { pop eax }
        __asm { mov word ptr buf[118], ax }
        if (key == 0xdd30) {
            __asm { _emit 0x66 }
            __asm { fnsave buf }
        } else {
            __asm { fnsave buf }
        }
        fwrite(buf, 1, 120, stdout); fflush(stdout);
    }
    return 0;
}"""
    with tempfile.TemporaryDirectory() as d:
        path = pathlib.Path(d)
        (path / "probe.c").write_text(source.replace("CASES", "\n".join(cases)))
        subprocess.run(["cl", "/nologo", "/Od", "/W4", "/WX", "probe.c"], check=True, cwd=d)
        with subprocess.Popen([str(path / "probe.exe")], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
            try:
                yield p
            finally:
                p.stdin.close()
                p.wait()


def main():
    from x86core import func, workspace
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("workspace")
    ap.add_argument("--sample", type=int)
    args = ap.parse_args()
    ws = workspace.open_ws(args.workspace)
    engine = disassembler()
    n = named = 0
    bad = collections.Counter()
    starts = ws.starts
    if args.sample is not None:
        starts = random.Random(87).sample(starts, min(args.sample, len(starts)))
    for addr in starts:
        for a, ins in func.walk(ws, addr, ws.limit(addr)).insns.items():
            ref = next(engine.disasm(ws.buf[a - ws.base:a - ws.base + 15], a, 1), None)
            n += 1
            named += ins.mn is not None
            diff = difference(ins, ref)
            if diff:
                bad[diff[0]] += 1
                if bad.total() <= 20:
                    print(ins, diff)
    print("check_decoder: %d functions, %d instructions, %d translated, disagreements %s" %
          (len(starts), n, named, dict(bad)))
    return int(bool(bad) or not named)


if __name__ == "__main__":
    sys.exit(main())
