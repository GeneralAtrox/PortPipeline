"""Bit scans and tests, double shifts, rotates through carry, exchanges and the system instructions to C
(decode_bits.py). Same contract as lift.lift: (C text, (kind, defined, undefined, read)); kind 1 is a count in CL,
which changes no flag when CL & 31 is 0; kind 6 sets AF from a value (popfd), as sahf does. A bsf or bsr of zero
leaves its destination as it was, as the processor does (the manuals call it undefined). The console instructions
(int3 hlt rdtsc cpuid in out) call the port's runtime (xb_rt.h); only port builds decode them."""
from .decode import MASK
from .decode_bits import PORT
from .lift import AF, ALL, CF, NONE, OF, PF, SF, SZP, ZF, Unsupported, ea, hx, mask, nb, rd, szp, wr


def _scan(ins):
    d, s = ins.ops
    if ins.mn == "popcnt":
        return ("{ u32 v = %s, n = 0; zf = (u32)!v; cf = 0; pf = 0; af = 0; sf = 0; of = 0; "
                "while (v) { ++n; v &= v - 1u; } %s }" % (rd(s), wr(d, "n"))), (0, ALL, 0, 0)
    if ins.mn == "lzcnt":
        return ("{ u32 v = %s, n = v ? %du - xb_bsr(v) : %du; cf = (u32)!v; zf = (u32)!n; %s }"
                % (rd(s), nb(d)-1, nb(d), wr(d, "n"))), (0, CF | ZF, OF | SF | AF | PF, 0)
    if ins.mn == "tzcnt":
        return ("{ u32 s = %s; cf = (u32)(s == 0u); zf = s & 1u; %s }" %
                (rd(s), wr(d, "s ? xb_bsf(s) : %du" % nb(d))), (0, CF | ZF, OF | SF | AF | PF, 0))
    f = "xb_bsf" if ins.mn == "bsf" else "xb_bsr"
    return ("{ u32 s = %s; zf = (u32)(s == 0u); if (s) { %s } }" % (rd(s), wr(d, "%s(s)" % f)),
            (0, ZF, CF | OF | SF | AF | PF, 0))


def _bt(ins):
    d, s = ins.ops
    bits, mn = nb(d), ins.mn
    upd = {"bts": "v | m", "btr": "v & ~m", "btc": "v ^ m"}.get(mn)
    fl = (0, CF, OF | SF | AF | PF, 0)
    if d[0] == "m" and s[0] == "r":  # the bit offset is signed and reaches past the addressed word
        shift = 4 if bits == 16 else 5
        src = f"(s{bits})o"
        update = f"wr{bits}(p, {upd}); " if upd else ""
        c = (f"{{ u32 o = {rd(s)}; u32 p = {ea(d)} + (u32)(({src} >> {shift}) * {bits // 8}); "
             f"u32 v = rd{bits}(p); o &= {bits - 1}u; " + ("u32 m = 1u << o; " if upd else "")
             + f"cf = (v >> o) & 1u; {update}}}")
        return c, fl
    # a plain bt writes nothing back, so it makes no mask (an unused local is a /W4 warning)
    c = "{ u32 o = %s & %du; u32 v = %s%s; cf = (v >> o) & 1u; %s}" % (
        rd(s), bits - 1, rd(d), ", m = 1u << o" if upd else "", wr(d, mask(bits, upd)) + " " if upd else "")
    return c, fl


def _back(d):
    return wr(d, "a") if d[0] == "m" else ""


def _dshift16(d, s, cnt, left):
    # n=17..31 is architecturally undefined. Match x86's concatenated
    # rotate while marking all status flags undefined in the reference.
    var = cnt[0] == "r"
    count = cnt[1] & 31
    if not var and not count:
        return ("{ u32 a = %s; %s }" % (rd(d), _back(d)) if _back(d) else ";"), NONE
    turn = ("((pair << n) | (pair >> (32u - n)))" if left else
            "((pair >> n) | (pair << (32u - n)))")
    carry = "(16u - n) & 31u" if left else "n - 1u"
    overflow = "((a >> 14) ^ (a >> 15)) & 1u" if left else "((a >> 15) ^ b) & 1u"
    body = (f"u32 pair = a | (b << 16); u32 r = {turn} & 0xffffu; "
            f"cf = (pair >> ({carry})) & 1u; of = {overflow}; "
            + szp(16) + " " + wr(d, "r"))
    if var:
        body = "if (n) { " + body + " }" + (" else { " + _back(d) + " }" if _back(d) else "")
    c = "{ u32 n = %s, a = %s, b = %s; %s }" % ("ecx & 31u" if var else hx(count), rd(d), rd(s), body)
    if not var and count > 16:
        return c, (0, 0, ALL, 0)
    one = not var and count == 1
    return c, (int(var), CF | SZP | (OF if one else 0), AF | (0 if one else OF), 0)


def _dshift(ins):
    d, s, cnt = ins.ops
    if nb(d) == 16:
        return _dshift16(d, s, cnt, ins.mn == "shld")
    if nb(d) != 32:
        raise Unsupported(ins.mn + " 16-bit")
    var, back = cnt[0] == "r", _back(d)
    if not var and cnt[1] & 31 == 0:
        return ("{ u32 a = %s; %s }" % (rd(d), back) if back else ";"), NONE
    N = "n" if var else "%du" % (cnt[1] & 31)
    if ins.mn == "shld":
        core = "u32 r = (a << %s) | (b >> (32u - %s)); cf = (a >> (32u - %s)) & 1u; " % (N, N, N)
    else:
        core = "u32 r = (a >> %s) | (b << (32u - %s)); cf = (a >> (%s - 1u)) & 1u; " % (N, N, N)
    of1 = ("of = ((a >> 30) ^ (a >> 31)) & 1u; " if ins.mn == "shld" else
           "of = ((a >> 31) ^ b) & 1u; ")
    tail = szp(32) + " " + wr(d, "r")
    if var:
        c = "{ u32 n = ecx & 31u; u32 a = %s, b = %s; if (n) { %s%s%s }%s }" % (
            rd(d), rd(s), core, of1, tail, " else { %s }" % back if back else "")
        return c, (1, CF | SZP, OF | AF, 0)
    one = cnt[1] & 31 == 1
    c = "{ u32 a = %s, b = %s; %s%s%s }" % (rd(d), rd(s), core, of1, tail)
    return c, (0, CF | SZP | (OF if one else 0), AF | (0 if one else OF), 0)


def _rc(ins):
    d, cnt = ins.ops
    bits, mn = nb(d), ins.mn
    w, top, var, back = bits + 1, bits - 1, cnt[0] == "r", _back(d)
    if not var and cnt[1] & 31 == 0:
        return ("{ u32 a = %s; %s }" % (rd(d), back) if back else ";"), NONE
    k = "k" if var else "%du" % ((cnt[1] & 31) % w)
    rot = ("(v << %s) | (v >> (%du - %s))" if mn == "rcl" else "(v >> %s) | (v << (%du - %s))") % (k, w, k)
    core = "u64 v = ((u64)cf << %d) | a; v = (%s) & 0x%xull; u32 r = (u32)v & %s; cf = (u32)(v >> %d) & 1u; " % (
        bits, rot, (1 << w) - 1, hx(MASK[bits]), bits)
    overflow = ("((a >> %d) ^ (a >> %d)) & 1u" % (top, top - 1) if mn == "rcl" else
                "(a >> %d) ^ cf" % top)
    if var:
        c = "{ u32 n = ecx & 31u; u32 a = %s; u32 k = n %% %du; if (k) { of = %s; %s%s }%s }" % (
            rd(d), w, overflow, core, wr(d, "r"), " else { %s }" % back if back else "")
        return c, (1, CF, OF, CF)
    if (cnt[1] & 31) % w == 0:
        return ("{ u32 a = %s; %s }" % (rd(d), back) if back else ";"), NONE
    one = cnt[1] & 31 == 1
    c = "{ u32 a = %s; of = %s; %s%s }" % (rd(d), overflow, core, wr(d, "r"))
    return c, (0, CF | (OF if one else 0), 0 if one else OF, CF)


def _cmpxchg8b(ins):
    # Snapshot the address before either implicit destination changes.
    c = ("{ u64 cmp = ((u64)edx << 32) | eax; "
         "u64 old = xb_rmw64(%s, ((u64)ecx << 32) | ebx, cmp, %du); "
         "zf = (u32)(old == cmp); if (!zf) { eax = (u32)old; edx = (u32)(old >> 32); } }"
         % (ea(ins.ops[0]), ins.lock))
    return c, (0, ZF, 0, 0)


def atomic(ins):
    """Compute flags and register outputs solely from the pre-RMW operands."""
    if ins.mn == "cmpxchg8b":
        return _cmpxchg8b(ins)
    mn, d = ins.mn, ins.ops[0]
    bits = nb(d)
    acc = ("r", 0, bits)
    op = {"xchg": "SWAP", "cmpxchg": "CAS", "or": "OR", "and": "AND"}.get(mn, "ADD")
    value = rd(ins.ops[1]) if len(ins.ops) > 1 else "1u"
    update = "0xffffffffu" if mn == "dec" else "b"
    old = f"xb_rmw{bits}({ea(d)}, XB_{op}, {update}, {rd(acc) if mn == 'cmpxchg' else '0u'})"
    if mn == "xchg":
        return "{ u32 b = %s, a = %s; %s }" % (value, old, wr(ins.ops[1], "a")), NONE
    if mn == "cmpxchg":
        c = "{ u32 b = %s, a = %s; b = %s; " % (value, rd(acc), old)
    else:
        c = "{ u32 b = %s, a = %s; " % (value, old)
    if mn in ("and", "or"):
        symbol = "&" if mn == "and" else "|"
        return c + f"u32 r = a {symbol} b; cf = of = 0u; " + szp(bits, True) + " }", (0, CF | OF | SZP, AF, 0)
    sub = mn in ("dec", "cmpxchg")
    c += "u32 r = %s; " % mask(bits, "a - b" if sub else "a + b")
    flags = ALL
    if mn in ("inc", "dec"):
        flags &= ~CF
    else:
        c += "cf = (u32)(a < b); " if sub else "cf = (u32)(r < a); "
    c += "of = (((a ^ r) & (%s)) >> %d) & 1u; " % ("a ^ b" if sub else "b ^ r", bits - 1)
    c += "af = ((a ^ b ^ r) >> 4) & 1u; " + szp(bits)
    if mn == "xadd":
        c += " " + wr(ins.ops[1], "a")
    elif mn == "cmpxchg":
        c += " if (!zf) { " + wr(acc, "b") + " }"
    return c + " }", (0, flags, 0, 0)


def _xchg_ops(ins):
    d, s = ins.ops
    bits = nb(d)
    sb = bits - 1
    if ins.mn == "xadd":
        # An exchanged register may also contribute to the effective address.
        # Commit memory first. For xadd reg,reg the sum must win instead.
        writes = (wr(s, "a"), wr(d, "r"))
        if d[0] == "m":
            writes = writes[::-1]
        c = ("{ u32 a = %s, b = %s; u32 r = %s; cf = (u32)(r < a); of = (((a ^ r) & (b ^ r)) >> %d) & 1u; "
             "af = ((a ^ b ^ r) >> 4) & 1u; %s %s %s }" % (rd(d), rd(s), mask(bits, "a + b"), sb, szp(bits), *writes))
        return c, (0, ALL, 0, 0)
    acc = ("r", 0, bits)  # cmpxchg: the processor writes the destination either way
    c = ("{ u32 a = %s, b = %s; u32 r = %s; cf = (u32)(a < b); of = (((a ^ b) & (a ^ r)) >> %d) & 1u; "
         "af = ((a ^ b ^ r) >> 4) & 1u; %s if (zf) { %s } else { %s%s } }" % (
             rd(acc), rd(d), mask(bits, "a - b"), sb, szp(bits), ";" if d == s else wr(d, rd(s)),
             wr(d, "b") + " " if d[0] == "m" else "", wr(acc, "b")))
    return c, (0, ALL, 0, 0)


def _misc(ins):
    mn = ins.mn
    if mn == "crc32":
        d, s = ins.ops
        return ("{ u32 v = %s ^ %s; for (u32 j = 0; j < %du; ++j) "
                "v = (v >> 1) ^ ((v & 1u) ? 0x82f63b78u : 0u); %s }"
                % (rd(d), rd(s), nb(s), wr(d, "v"))), NONE
    if mn in ("bswap", "movbe"):
        d, s = ins.ops[0], ins.ops[-1]
        if nb(d) == 16:
            # BSWAP r16 is undefined. Match this Intel CPU's zero low word.
            if mn == "bswap":
                return wr(d, "0u"), NONE
            return "{ u32 v = %s; %s }" % (rd(s), wr(d, "((v & 255u) << 8) | (v >> 8)")), NONE
        swap = "(v << 24) | ((v & 0xff00u) << 8) | ((v >> 8) & 0xff00u) | (v >> 24)"
        return "{ u32 v = %s; %s }" % (rd(s), wr(d, swap)), NONE
    if mn == "xlatb":
        return wr(("r", 0, 8), "rd8(ebx + (eax & 0xffu))"), NONE
    if mn == "enter":
        (_, size, bits), (_, level, _) = ins.ops
        n = bits // 8
        code = f"esp -= {n}u; wr{bits}(esp, ebp); u32 frame = esp; "
        if level > 1:
            code += (f"for (u32 j = 1; j < {level}u; ++j) {{ esp -= {n}u; "
                     f"wr{bits}(esp, rd{bits}(ebp - j * {n}u)); }} ")
        if level:
            code += f"esp -= {n}u; wr{bits}(esp, frame); "
        code += wr(("r", 5, bits), mask(bits, "frame"))
        return "{ " + code + " esp -= %s; }" % hx(size), NONE
    if mn == "pushad":
        # All eight expressions see the original ESP.
        return ("wr32(esp-4u, eax); wr32(esp-8u, ecx); wr32(esp-12u, edx); wr32(esp-16u, ebx); "
                "wr32(esp-20u, esp); wr32(esp-24u, ebp); wr32(esp-28u, esi); wr32(esp-32u, edi); esp -= 32u;"), NONE
    if mn == "popad":
        return ("edi = rd32(esp); esi = rd32(esp+4u); ebp = rd32(esp+8u); ebx = rd32(esp+16u); "
                "edx = rd32(esp+20u); ecx = rd32(esp+24u); eax = rd32(esp+28u); esp += 32u;"), NONE
    bits = 16 if ins.ops else 32
    if mn == "pushfd":
        system_flags = "(c->irq_disabled ? 0u : 0x200u) | c->eflags_id" if PORT else "0x200u"
        return ("{ u32 t = cf | 2u | (pf << 2) | (af << 4) | (zf << 6) | (sf << 7) | " + system_flags + " | (df << 10) | (of << 11); "
                f"esp -= {bits//8}u; wr{bits}(esp, t); }}"), (0, 0, 0, ALL)
    if mn == "popfd":
        irq_restore = "c->irq_disabled = !(t & 0x200u); c->eflags_id = t & 0x200000u; " if PORT else ""
        if bits == 16 and PORT:
            irq_restore = "c->irq_disabled = !(t & 0x200u); "
        return (f"{{ u32 t = rd{bits}(esp); esp += {bits//8}u; cf = t & 1u; pf = (t >> 2) & 1u; af = (t >> 4) & 1u; "
                "zf = (t >> 6) & 1u; sf = (t >> 7) & 1u; df = (t >> 10) & 1u; of = (t >> 11) & 1u; "
                + irq_restore + "}"), (6, ALL, 0, 0)
    if mn in ("cli", "sti"):
        return f"c->irq_disabled = {int(mn == 'cli')}u;", NONE
    if mn == "salc":
        return wr(("r", 0, 8), "cf ? 0xffu : 0u"), (0, 0, 0, CF)
    if mn == "rdtsc":
        return "{ u64 t = xb_rdtsc(); eax = (u32)t; edx = (u32)(t >> 32); }", NONE
    if mn == "cpuid":
        return "{ u32 r[4]; xb_cpuid(eax, ecx, r); eax = r[0]; ebx = r[1]; ecx = r[2]; edx = r[3]; }", NONE
    if mn == "int2d":
        return "XB_SAVE(c); xb_trap(c, %s, 0x2du); XB_LOAD(c);" % hx(ins.addr), NONE
    if mn == "int":
        return "XB_SAVE(c); xb_trap(c, %s, %du); return;" % (hx(ins.addr), ins.ops[0][1]), NONE
    if mn == "ud2":
        return "XB_SAVE(c); xb_trap(c, %s, 6u); return;" % hx(ins.addr), NONE
    if mn in ("int3", "hlt"):
        return "XB_SAVE(c); xb_trap(c, %s, %du); return;" % (hx(ins.addr), 3 if mn == "int3" else 0xF4), NONE
    port, bits = ins.ops
    if mn == "in":
        return wr(("r", 0, bits), mask(bits, "xb_port_in(%s, %du)" % (rd(port), bits))), NONE
    return "xb_port_out(%s, %du, %s);" % (rd(port), bits, rd(("r", 0, bits))), NONE


HANDLERS = {"lzcnt": _scan, "popcnt": _scan, "tzcnt": _scan, "bsf": _scan, "bsr": _scan, "bt": _bt, "bts": _bt, "btr": _bt, "btc": _bt, "shld": _dshift,
            "shrd": _dshift, "rcl": _rc, "rcr": _rc, "cmpxchg": _xchg_ops, "cmpxchg8b": _cmpxchg8b, "xadd": _xchg_ops,
            **{k: _misc for k in ("bswap", "movbe", "crc32", "xlatb", "enter", "pushad", "popad", "pushfd", "popfd", "salc", "rdtsc", "cpuid", "int2d", "int", "ud2", "int3", "hlt", "in",
                                  "out", "cli", "sti")}}
