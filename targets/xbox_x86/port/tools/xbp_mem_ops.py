"""Bind the flat view in generated functions only. Preserve scalar fallbacks."""
import re

_ACCESS = re.compile(r"(?<![\w.>])(rd|wr)(8|16|32)\(")
_SIMPLE = re.compile(r"(0x[0-9a-f]+u|esp(?: [+-] 0x[0-9a-f]+u| - 4u)?)(?=[,)])")
_REP = re.compile(r"(\{ u32 d = df \? 0u - ([14])u : \2u; while \(ecx\) \{ "
                  r"wr(8|32)\(edi, (rd\3\(esi\)|eax|\(eax & 0xffu\))\); "
                  r"(esi \+= d; )?edi \+= d; ecx--; \} \})")


def rewrite(text, lo, hi):
    if text.count("XB_ENTER(c);") != 1 or "setjmp" in text:
        return text
    head, body = text.split("XB_ENTER(c);")
    if not _ACCESS.search(body) or body.split("\n}", 1)[-1].strip():
        return text

    def bulk(m):
        copy = bool(m[5])
        if copy != m[4].startswith("rd"):
            return m[0]
        src = "esi" if copy else "eax"
        step = f"esi += ecx * {m[2]}u; " if copy else ""
        return (f"if (!df && xbp_bulk(_mem, edi, {src}, ecx, {m[2]}u, {int(copy)})) "
                f"{{ {step}edi += ecx * {m[2]}u; ecx = 0; }} else {m[0]}")

    body = _REP.sub(bulk, body)

    def replace(m):
        arg = _SIMPLE.match(body, m.end())
        known = "0"
        if arg:
            a, w = arg[0], int(m[2]) // 8
            if a.startswith("esp"):
                known = f"xbp_main_stack({a}, {w}u)"
            elif max(lo, 0x10000) <= int(a[:-1], 16) <= min(hi, 0x4000000) - w:
                known = "1"  # xbp_kmem_reserve permanently owns the image
        return f"xbp_m{m[1]}{m[2]}(_mem, {known}, "

    return ('#include "xbp_bulk.h"\n' + head + "XB_ENTER(c);\n    u8 *const _mem = xbp_mem;"
            + _ACCESS.sub(replace, body))
