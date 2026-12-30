"""Lower port SSE instructions while retaining the scalar judge as oracle."""
import re

REG = r"c->xmm\[[0-7]\]"
LINE = re.compile(r"^(    /\* [0-9a-f]{8} (\w+) \*/ )(.+)$", re.M)
BINARY = ("add", "sub", "mul", "div", "min", "max", "cmp")
PRED = ("eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord")


def lower(m):
    head, op, body = m.groups()
    if op in ("comiss", "ucomiss"):
        pair = re.match(rf"\{{ u32 a = ({REG})\[0\], b = ((?:{REG}\[0\]|rd32\([^;]+\))), un = xb_isnan", body)
        if not pair:
            return m[0]
        b = pair[2]
        src = f"xbp_vec({b[:-3]})" if b.endswith("[0]") else "xbp_read_ss" + b[4:]
        return (f"{head}{{ __m128 lhs = xbp_vec({pair[1]}), rhs = {src}; "
                "pf = (u32)_mm_movemask_ps(_mm_cmpunord_ss(lhs, rhs)) & 1u; "
                "zf = pf | ((u32)_mm_movemask_ps(_mm_cmpeq_ss(lhs, rhs)) & 1u); "
                "cf = pf | ((u32)_mm_movemask_ps(_mm_cmplt_ss(lhs, rhs)) & 1u); of = sf = af = 0; }")
    kind, suffix = op[:-2], op[-2:]
    if suffix not in ("ss", "ps") or kind not in (*BINARY, "sqrt", "rsqrt", "rcp", "mov", "mova", "movu", "shuf"):
        return m[0]
    regs = re.findall(REG, body)
    if not regs:
        return m[0]
    if op == "movss" and re.fullmatch(rf"{REG}\[0\] = {REG}\[0\];", body):
        return f"{head}xbp_put_ps({regs[0]}, _mm_move_ss(xbp_vec({regs[0]}), xbp_vec({regs[1]})));"
    if op == "movss" and (load := re.fullmatch(rf"\{{ u32 t = rd32\(([^;]+)\); ({REG})\[0\] = t; "
                                                r"\2\[1\] = \2\[2\] = \2\[3\] = 0; \}", body)):
        return f"{head}xbp_put_ps({load[2]}, xbp_read_ss({load[1]}));"
    if op == "movss" and (store := re.fullmatch(rf"wr32\(([^;]+), ({REG})\[0\]\);", body)):
        return f"{head}wr32({store[1]}, xbp_low_ss(xbp_vec({store[2]})));"
    addr = re.match(r"\{ u32 p = ([^;]+); ", body)
    if addr and kind in ("mova", "movu") and body.startswith(addr[0] + "wr32("):
        if body == addr[0] + " ".join(f"wr32({a}, {regs[0]}[{i}]);" for i, a in
                                       enumerate(("p", "p + 4u", "p + 8u", "p + 12u"))) + " }":
            return f"{head}xbp_store_ps({addr[1]}, xbp_vec({regs[0]}));"
        return m[0]
    dst = regs[-1]
    a = f"xbp_vec({dst})"
    b = f"xbp_read_{suffix}({addr[1]})" if addr else f"xbp_vec({regs[0]})"
    if op == "shufps":
        # Memory SHUFPS reads only selected words. Do not widen those reads.
        pick = re.findall(rf"{re.escape(dst)}\[\d\] = [ab](\d);", body)
        if len(pick) != 4:
            return m[0]
        if addr:
            b = f"xbp_shuffle_src({addr[1]}, {pick[2]}u, {pick[3]}u)"
        imm = sum(int(k) << (2 * i) for i, k in enumerate(pick))
        expr = f"_mm_shuffle_ps({a}, {b}, {imm})"
    else:
        lanes = range(1 if suffix == "ss" else 4)
        src = [f"rd32(p{f' + {4*i}u' if i else ''})" if addr else f"{regs[0]}[{i}]" for i in lanes]
        prefix = (addr[0] if addr else "{ ") + "u32 " + ", ".join(f"b{i} = {s}" for i, s in enumerate(src)) + "; "
        pred = re.search(r", ([0-7])u\);", body)
        if kind == "cmp" and not pred:
            return m[0]

        def rhs(i):
            if kind in ("mova", "movu"):
                return f"b{i}"
            if kind in ("rcp", "rsqrt"):
                return f"xb_u(_mm_cvtss_f32(_mm_{kind}_ss(_mm_set_ss(xb_f(b{i})))))"
            if kind == "sqrt":
                return f"xb_sqrtss(b{i})"
            tail = f", {pred[1]}u" if kind == "cmp" else ""
            return f"xb_{kind}ss({dst}[{i}], b{i}{tail})"

        if body != prefix + " ".join(f"{dst}[{i}] = {rhs(i)};" for i in lanes) + " }":
            return m[0]
        if kind in ("mova", "movu"):
            expr = b
        elif kind in ("add", "sub", "mul", "div"):
            expr = f"xbp_{op}({a}, {b})"
        elif kind in ("rcp", "rsqrt", "sqrt"):
            expr = f"_mm_{kind}_{suffix}({b})"
            if suffix == "ss":
                expr = f"_mm_move_ss({a}, {expr})"
        else:
            if kind == "cmp":
                kind += PRED[int(pred[1])]
            expr = f"_mm_{kind}_{suffix}({a}, {b})"
    return f"{head}xbp_put_ps({dst}, {expr});"


def rewrite(text):
    if "c->xmm[" not in text:
        return text
    result = LINE.sub(lower, text)
    if result == text:
        return text
    return '#include "xbp_packed.h"\n' + result


def cache(text):
    # Keep locals live through branches. All incoming edges share the same
    # function prologue. A CPU escape is a barrier, including indirect calls.
    if ("xbp_put_ps(" not in text or text.count("XB_ENTER(c);") != 1 or
            re.search(r"\breturn\b|setjmp|xbp_math_|#define ", text)):
        return text
    regs = sorted(set(re.findall(REG, text)))
    for reg in regs:
        read, write = f"xbp_vec({reg})", f"xbp_put_ps({reg}, "
        if text.count(reg) < 2 or not text.count(write) or text.count(reg) != text.count(read) + text.count(write):
            continue
        local = "xmm_" + reg[-2]
        init = f"{local} = {read};"
        flush = f"{write}{local}); "
        text = text.replace(read, local)
        text = re.sub(re.escape(write) + r"([^;\n]+)\);", rf"{local} = \1;", text)
        text = text.replace("XB_ENTER(c);", f"XB_ENTER(c);\n    __m128 {init}")
        text = re.sub(r"\bXB_SAVE(?:_GPRS)?\(c\);", lambda m: flush + m[0], text)
        text = re.sub(r"\bXB_LOAD(?:_GPRS)?\(c\);", lambda m: m[0] + " " + init, text)
        text = text.replace("XB_TICK();", flush + "XB_TICK(); " + init)
    return text
