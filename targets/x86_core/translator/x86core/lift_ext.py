"""Instructions beyond lift.py's first integer subset, to C: string instructions, divide, lahf/sahf and the flag
instructions. Same contract as lift.lift: (C text, (kind, defined, undefined, read)). Kind 5: a repeated compare or
scan, which changes no flag when ECX is 0; kind 6: sahf, which sets AF from a register (the Ghidra answer key
models that, unlike arithmetic AF)."""
from .lift import AF, ALL, CF, NONE, OF, PF, SF, SZP, ZF, hx, mask, rd, szp, wr
from .decode import MASK

FAULT = "{ XB_SAVE(c); xb_divide_fault(c, %s); return; }"


def _sub_flags(bits):
    return ("u32 r = %s; cf = (u32)(a < b); of = (((a ^ b) & (a ^ r)) >> %d) & 1u; af = ((a ^ b ^ r) >> 4) & 1u; %s"
            % (mask(bits, "a - b"), bits - 1, szp(bits)))


def string(ins):
    bits, rep = ins.ops
    mn, n = ins.mn, bits // 8
    al = rd(("r", 0, bits))

    def address(name):
        return f"({name} & 65535u)" if ins.addr16 else name

    def advance(name):
        if ins.addr16:
            return f"{name} = ({name} & 0xffff0000u) | (({name} + d) & 65535u);"
        return f"{name} += d;"

    src, dst = address("esi"), address("edi")
    if mn in ("movs", "stos"):
        value = f"rd{bits}({src})" if mn == "movs" else al
        body = f"wr{bits}({dst}, {value});"
    elif mn == "lods":
        body = wr(("r", 0, bits), f"rd{bits}({src})")
    else:
        value = f"rd{bits}({src})" if mn == "cmps" else al
        body = f"{{ u32 a = {value}, b = rd{bits}({dst}); {_sub_flags(bits)} }}"
    if mn in ("movs", "lods", "cmps"):
        body += " " + advance("esi")
    if mn != "lods":
        body += " " + advance("edi")
    step = "u32 d = df ? 0u - %du : %du;" % (n, n)
    compare = mn in ("cmps", "scas")
    if not rep:
        return "{ %s %s }" % (step, body), ((0, ALL, 0, 0) if compare else NONE)
    stop = " if (zf != %du) break;" % (1 if rep == 0xF3 else 0) if compare else ""
    if ins.addr16:
        return ("{ %s while (ecx & 65535u) { %s ecx--;%s } }" %
                (step, body, stop)), ((5, ALL, 0, 0) if compare else NONE)
    return "{ %s while (ecx) { %s ecx--;%s } }" % (step, body, stop), ((5, ALL, 0, 0) if compare else NONE)


def divide(ins):
    s = ins.ops[0]
    bits, signed = (s[5] if s[0] == "m" else s[2]), ins.mn == "idiv"
    fault = FAULT % hx(ins.addr)
    wide = {32: "((u64)edx << 32) | eax", 16: "((edx & 0xffffu) << 16) | (eax & 0xffffu)", 8: "eax & 0xffffu"}[bits]
    if signed:
        sa = {32: "(s64)(%s)", 16: "(s64)(s32)(%s)", 8: "(s64)(s16)(%s)"}[bits] % wide
        sb = "(s64)(s%d)(%s)" % (bits, rd(s))
        lo, hi = -(1 << (bits - 1)), (1 << (bits - 1)) - 1
        c = ("{ s64 a = %s, b = %s, q, m; if (b == 0 || (b == -1 && a == (-9223372036854775807ll - 1))) %s "
             "q = a / b; m = a - q * b; if (q < %dll || q > %dll) %s " % (sa, sb, fault, lo, hi, fault))
    else:
        c = ("{ u64 a = %s, b = %s, q, m; if (b == 0) %s q = a / b; m = a %% b; if (q > %sull) %s "
             % (wide, rd(s), fault, "0x%x" % MASK[bits], fault))
    if bits == 32:
        c += "eax = (u32)q; edx = (u32)m; }"
    elif bits == 16:
        c += "%s %s }" % (wr(("r", 0, 16), "(u32)q & 0xffffu"), wr(("r", 2, 16), "(u32)m & 0xffffu"))
    else:
        c += "eax = (eax & 0xffff0000u) | (((u32)m & 0xffu) << 8) | ((u32)q & 0xffu); }"
    return c, (0, 0, ALL, 0)


def simple(ins):
    mn = ins.mn
    low = SF | ZF | AF | PF | CF
    if mn == "lahf":
        return wr(("r", 4, 8), "(sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf"), (0, 0, 0, low)
    if mn == "sahf":
        return ("{ u32 t = (eax >> 8) & 0xffu; sf = t >> 7; zf = (t >> 6) & 1u; af = (t >> 4) & 1u; "
                "pf = (t >> 2) & 1u; cf = t & 1u; }"), (6, low, 0, 0)
    if mn in ("cld", "std"):
        return "df = %du;" % (mn == "std"), NONE
    if mn == "cmc":
        return "cf ^= 1u;", (0, CF, 0, CF)
    return "cf = %du;" % (mn == "stc"), (0, CF, 0, 0)


def rdtsc(ins):
    if not ins.ops:  # Port decoder: keep its native clock.
        from .lift_bits import HANDLERS as port
        return port["rdtsc"](ins)
    return "XB_SAVE(c); xb_mock_rdtsc(c); eax = c->eax; edx = c->edx;", NONE


def decimal(ins):
    mn = ins.mn
    if mn == "aad":
        return ("{ u32 r = (eax + (eax >> 8) * %du) & 255u; eax = (eax & 0xffff0000u) | r; %s }"
                % (ins.ops[0][1], szp(8))), (0, SZP, CF | OF | AF, 0)
    # Never use an output flag as an arithmetic temporary. The port can
    # prune any flag assignment when later guest code does not read it.
    low = "u32 low = (u32)((eax & 15u) > 9u || af); "
    sign = "+" if mn in ("aaa", "daa") else "-"
    if mn in ("aaa", "aas"):
        return ("{ " + low + "af = low; cf = low; eax = (eax & 0xffff0000u) | ((eax " + sign +
                " low * 262u) & 0xff0fu); }"), (0, CF | AF, SZP | OF, AF)
    # DAS can borrow in the low adjustment even without a high adjustment.
    borrow = " | (u32)(low && a < 6u)" if mn == "das" else ""
    return ("{ u32 a = eax & 255u; " + low + "u32 high = cf | (u32)(a > 153u); "
            f"u32 r = (a {sign} low * 6u {sign} high * 96u) & 255u; af = low; cf = high{borrow}; "
            "eax = (eax & 0xffffff00u) | r; " + szp(8) + " }"), (0, CF | AF | SZP, OF, CF | AF)


HANDLERS = {**dict.fromkeys(("aad", "aaa", "aas", "daa", "das"), decimal), "rdtsc": rdtsc, "movs": string, "stos": string, "lods": string, "cmps": string, "scas": string, "div": divide,
            "idiv": divide, "lahf": simple, "sahf": simple, "cld": simple, "std": simple, "clc": simple,
            "stc": simple, "cmc": simple}
