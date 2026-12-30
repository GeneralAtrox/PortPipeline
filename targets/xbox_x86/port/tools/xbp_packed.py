"""Recognize the translator's four-lane SSE1 and short x87 idioms.

Accept only exact bodies. Every memory expression used twice must consist
solely of guest integer locals and immediates, without calls or increments.
"""
import re
import xbp_xmm

_ADDRESS = r"(?:e(?:[abcd]x|[sb]p|[sd]i)(?: \+ 0x[0-9a-f]+u)?|0x[0-9a-f]+u)"
_PACKED = re.compile(r"^(    /\* [0-9a-f]{8} (movaps|movups|mulps|addps|subps|divps) \*/ )\{ (.+) \}$", re.M)
_HEADER = r"    /\* [0-9a-f]{8} \w+ \*/ "
_PAIR = re.compile(
    rf"^{_HEADER}xb_fld32\(c, rd32\(({_ADDRESS})\)\);\n{_HEADER}"
    rf"(?:xb_fcom_m32\(c, rd32\(({_ADDRESS})\)\); xb_fpop\(c\);|"
    rf"xb_fop_m32\(c, XB_F(ADD|SUB|MUL|DIV), rd32\(({_ADDRESS})\)\);\n"
    rf"{_HEADER}wr32\(({_ADDRESS}), xb_fst32\(c\)\); xb_fpop\(c\);)$", re.M)


def packed(m):
    head, op, body = m.groups()
    regs = re.findall(r"c->xmm\[[0-7]\]", body)
    if not regs:
        return m[0]
    addr = re.match(rf"u32 p = ({_ADDRESS}); ", body)
    mem = addr[1] if addr else None
    dest = regs[-1]
    if op.startswith("mov") and mem:
        writes = " ".join(f"wr32({offset}, {dest}[{i}]);"
                          for i, offset in enumerate(("p", "p + 4u", "p + 8u", "p + 12u")))
        if body == addr[0] + writes:
            return f"{head}xbp_write_ps({mem}, {dest});"
    if mem:
        prefix = addr[0] + "u32 b0 = rd32(p), b1 = rd32(p + 4u), b2 = rd32(p + 8u), b3 = rd32(p + 12u); "
        rhs = f"xbp_read_ps({mem})"
    else:
        prefix = "u32 " + ", ".join(f"b{i} = {regs[0]}[{i}]" for i in range(4)) + "; "
        rhs = f"xbp_vec({regs[0]})"
    if op.startswith("mov"):
        expected = " ".join(f"{dest}[{i}] = b{i};" for i in range(4))
        result = rhs
    else:
        fn = op[:3]
        expected = " ".join(f"{dest}[{i}] = xb_{fn}ss({dest}[{i}], b{i});" for i in range(4))
        result = f"xbp_{op}(xbp_vec({dest}), {rhs})"
    if body != prefix + expected:
        return m[0]
    return f"{head}xbp_put_ps({dest}, {result});"


def pair(m):
    first, compare, op, second, dest = m.groups()
    # Read the first operand as usual. The direct-span check on the second
    # permits fetching it before mutating the x87 stack, even for MMIO titles.
    comment = m[0].split(" */")[0] + " */"
    if compare:
        return f"{comment} xbp_load_compare(c, rd32({first}), {compare});"
    return f"{comment} xbp_binary_store(c, rd32({first}), XB_F{op}, {second}, {dest});"


def shuffle(m):
    """SHUFPS of a register with itself, including broadcasts."""
    reg = m[1]
    lhs = "".join(f"{reg}[{i}] = {name}{lane}; " for i, (name, lane) in
                  enumerate(zip("aabb", m.groups()[1:])))
    prefix = ""
    for name, lanes in (("b", m.groups()[3:]), ("a", m.groups()[1:3])):
        prefix += "u32 " + ", ".join(f"{name}{k} = {reg}[{k}]" for k in sorted(set(lanes))) + "; "
    if m[0] != "{ " + prefix + lhs + "}":
        return m[0]
    imm = sum(int(k) << (2 * i) for i, k in enumerate(m.groups()[1:]))
    return f"xbp_put_ps({reg}, _mm_shuffle_ps(xbp_vec({reg}), xbp_vec({reg}), {imm}));"


_SHUFFLE = re.compile(r"\{ u32 b[0-3] = (c->xmm\[[0-7]\]).+?; \1\[0\] = a([0-3]); \1\[1\] = a([0-3]); "
                      r"\1\[2\] = b([0-3]); \1\[3\] = b([0-3]); \}")
_SINGLE = re.compile(rf"\{{ u32 t = rd32\(({_ADDRESS})\); (c->xmm\[[0-7]\])\[0\] = t; "
                     r"\2\[1\] = \2\[2\] = \2\[3\] = 0; \}")
_VECTORS = re.compile(rf"(?:^{_HEADER}xbp_put_ps\(.+\);\n){{4,}}", re.M)
_READ = re.compile(r"xbp_read_(ps|ss)\((e\w\w)(?: \+ (0x[0-9a-f]+)u)?\)")


def vectors(m):
    """Hoist all direct-memory checks and reuse repeated input vectors.

    No guest writes or integer register changes inside this run. Inspect
    final values for NaNs before committing XMM state. Every arithmetic
    operation here propagates a NaN, and shuffles only copy lanes.
    """
    lines = m[0].splitlines()
    spans, reads, regs, code = {}, {}, {}, []
    for load in _READ.finditer(m[0]):
        kind, base, off = load.groups()
        off = int(off or "0", 16)
        if off > 4096:
            return m[0]
        spans[base] = max(spans.get(base, 0), off + (16 if kind == "ps" else 4))
        if load[0] not in reads:
            name = f"input{len(reads)}"
            reads[load[0]] = name
            code.append(f"__m128 {name} = xbp_direct_{kind}({base} + {off}u);")
    if len(reads) < 2 or len(lines) > 128:
        return m[0]
    for i, line in enumerate(lines):
        dest, expr = line.split("xbp_put_ps(")[1][:-2].split(", ", 1)
        for load, name in reads.items():
            expr = expr.replace(load, name)
        if "xbp_read_" in expr:
            return m[0]
        for reg, name in regs.items():
            expr = expr.replace(f"xbp_vec({reg})", name)
        expr = re.sub(r"xbp_(mul|add|sub|div)ps\(", r"_mm_\1_ps(", expr)
        regs[dest] = f"vec{i}"
        code.append(f"__m128 vec{i} = {expr};")
    checks = " && ".join(f"xbp_direct_ram({base}, {size}u)" for base, size in spans.items())
    valid = " && ".join(f"!_mm_movemask_ps(_mm_cmpunord_ps({v}, {v}))" for v in regs.values())
    return "\n".join(["    {", "        int done = 0;", f"        if ({checks}) {{",
                      *("            " + line for line in code), f"            if ({valid}) {{",
                      *(f"                xbp_put_ps({reg}, {v});" for reg, v in regs.items()),
                      "                done = 1;", "            }", "        }", "        if (!done) {",
                      *lines, "        }", "    }", ""])


def rewrite(text):
    if "xb_fld32(" in text:
        # Leave the cold reference copies inside guarded blocks intact.
        parts = re.split(r"(        if \(!committed\) \{\n.*?\n        \}\n)", text, flags=re.S)
        for i in range(0, len(parts), 2):
            parts[i] = _PAIR.sub(pair, parts[i])
        result = "".join(parts)
        if result != text:
            text = result
            text = '#include "xbp_x87_pair.h"\n' + text
    text = xbp_xmm.rewrite(text)
    if "c->xmm[" in text:
        result = _PACKED.sub(packed, text)
        if result != text:
            result = _SHUFFLE.sub(shuffle, result)
            result = _SINGLE.sub(r"xbp_put_ps(\2, xbp_read_ss(\1));", result)
            result = _VECTORS.sub(vectors, result)
            text = '#include "xbp_packed.h"\n' + result
    return text
