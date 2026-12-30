"""Apply the port-only passes after native library matching."""
import re

import xbp_flags
import xbp_xmm
import xbp_mem_ops

# `mov edi, edi` and `lea esp, [esp]` are padding. clang-cl refuses the self-assignment (-Wself-assign).
_PAD = re.compile(r"^(    /\* [0-9a-f]{8} (?:mov|lea|movaps) \*/ )(e[a-ds][xpi]|xmm_[0-7]) = \2;$", re.M)


def sources(tx, info, out, inline, upload):
    texts = {s.stem: s.read_text(encoding="utf-8") for s in tx}
    if upload:
        pattern = re.compile(r"XBP_DIRECT_CALL\((c, \d+u, 0x%xu, )" % upload)
        cut = re.compile(r"XBP_(?:LIBC|CUT)_CALL\(c, (\d+)u, (0x%xu)(?:, \d+u)?\)" % upload)
        for key, text in texts.items():
            text = cut.sub(r"xbp_run_bound(c, &xbp_fn_table[\1], \2)", text)
            texts[key] = pattern.sub(r"XBP_DIRECT_CALL_SLOW(\1", text)
    texts.update(xbp_flags.run(texts))
    out.mkdir(parents=True, exist_ok=True)
    result = []
    for s in tx:
        text = texts[s.stem]
        if s.name in inline:
            text = xbp_xmm.cache(xbp_xmm.rewrite(text)).replace("xb_pshufw(b, ", "XB_PSHUFW(b, ")
            text = xbp_mem_ops.rewrite(text, info["base"], info["base"] + info["image_size"])
        text = _PAD.sub(r"\1(void)\2;", text)
        text = xbp_flags.declare(text)  # last: the passes above look for the full XB_ENTER
        path = out / s.name
        if not path.exists() or path.read_text(encoding="utf-8") != text:
            path.write_text(text, encoding="utf-8")
        result.append(path)
    return result
