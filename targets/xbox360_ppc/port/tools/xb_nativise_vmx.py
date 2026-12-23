"""The nativiser's vector passes over translated C (xb_nativise.py runs them; the header is runtime/xb_nativise_vmx.h).

vector_inline: each vector helper with an SSE version is that version inlined at its uses. The scalar body the translator wrote stays in
the file as the answer key. vector_carry: after a direct call to a function that cannot touch the vector file, nor can anything it calls,
the registers just stored for the call are not read back."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "translator"))
from xenontranslate import vmx  # noqa: E402

HEADER = '#include "xb_nativise_vmx.h"\n'
# Helpers this pass adds to vmx.SIMD: operands, whether xs_ answers a mask of words left to the scalar body, the check's number (vmx.SIMD
# numbers its own from 0; xb_main.c counts 128)
EXTRA = {
    "xv_ldl": (("ea",), False, 100), "xv_ldr": (("ea",), False, 101), "xv_vpermwi": (("b", "p"), False, 102),
    "xv_vrlimi": (("d", "b", "m", "z"), False, 103), "xv_vcfsx": (("b", "sh"), False, 104), "xv_vcfux": (("b", "sh"), False, 105),
    "xv_vctsxs": (("b", "sh"), False, 106), "xv_vctuxs": (("b", "sh"), False, 107), "xv_vrefp": (("b",), True, 108),
    "xv_vrsqrtefp": (("b",), True, 109), "xv_ld": (("ea",), True, 110), "xv_st": (("ea", "v"), True, 111)}
assert len(vmx.SIMD) <= 100
VECTOR = {"a", "b", "c", "d", "v"}
DEFINITION = re.compile(r"\bstatic\s+(xv|void)\s+(xv_\w+)\(([^)]*)\)\s*\{")


def squeeze(text):
    return re.sub(r"\s+", "", text)


def closing(text, at):
    """The index after the brace that closes the one before AT (helper bodies hold no strings, comments or character constants)."""
    depth = 1
    while depth:
        depth += {"{": 1, "}": -1}.get(text[at], 0)
        at += 1
    return at


def definitions(text):
    """{name: (start, end)} of the file's own helper definitions."""
    return {m[2]: (m.start(), closing(text, m.end())) for m in DEFINITION.finditer(text)}


def canonical(name):
    """The translator's scalar body of helper `name`, alone (vmx_memory.py writes an extern before two of them)."""
    body = vmx.H[name]
    return squeeze(body[body.index("static "):])


def route(name, ops, mask, number, head):
    """xv_<name>_k: the scalar body, or in check mode both, out of line; as vmx.simd_text's, for the helpers this pass adds."""
    args, xs = ", ".join(ops), ", ".join(f"{x}.w" if x in VECTOR else x for x in ops)
    short, first = name[3:], f"static __declspec(noinline) {head.replace(name + '(', name + '_k(')}\n{{\n"
    if name == "xv_st":   # nothing to compare after a store another thread may follow: the bytes it would write, then the scalar store
        return first + ("    if (xb_vmx_mode == 2) {\n        __declspec(align(16)) u32 q_[4];\n        u32 s_[4];\n        int k_;\n"
                        "        for (k_ = 0; k_ < 4; k_++) s_[k_] = _byteswap_ulong(v.w[k_]);\n"
                        "        _mm_store_si128((__m128i *)q_, _mm_shuffle_epi8(XVL(v.w), XN_SWAP));\n"
                        f"        xb_vmx_check({number}, \"st\", q_, s_);\n    }}\n    xv_st_s(ea, v);\n}}\n")
    left = f"m_ = xs_{short}(q_.w, {xs});" if mask else f"m_ = 0, xs_{short}(q_.w, {xs});"
    again = ""
    if name in ("xv_ld", "xv_ldl", "xv_ldr"):   # another thread may write between the two reads: a difference must last eight of them
        again = (f"        for (t_ = 0; t_ < 8 && !m_ && memcmp(q_.w, s_.w, 16); t_++) s_ = {name}_s({args}), {left}\n")
    return first + (f"    xv s_ = {name}_s({args});\n    if (xb_vmx_mode != 1) {{\n        xv q_;\n        int k_, m_{', t_' if again else ''};\n"
                    f"        {left}\n{again}"
                    f"        for (k_ = 0; k_ < 4; k_++)\n            if (m_ & (1 << k_)) q_.w[k_] = s_.w[k_];\n"
                    f"        if (xb_vmx_mode == 2) xb_vmx_check({number}, \"{short}\", q_.w, s_.w);\n"
                    f"    }}\n    return s_;\n}}\n")


def inline(name, ops, mask, head):
    args, xs = ", ".join(ops), ", ".join(f"{x}.w" if x in VECTOR else x for x in ops)
    short, first = name[3:], f"static __forceinline {head}\n{{\n"
    if name == "xv_st":
        return first + "    if (xb_vmx_mode || xs_st(ea, v.w)) xv_st_k(ea, v);\n}"
    if mask:
        return first + f"    xv q_;\n    if (xb_vmx_mode || xs_{short}(q_.w, {xs})) return {name}_k({args});\n    return q_;\n}}"
    return first + f"    xv q_;\n    if (xb_vmx_mode) return {name}_k({args});\n    xs_{short}(q_.w, {xs});\n    return q_;\n}}"


def vector_inline(text):
    """TEXT with its vector helpers inlined, or TEXT itself. A helper whose scalar body is not the translator's present one (an older
    translation) is left as it is: the SSE version is proven against that body only."""
    if "xv_" not in text:
        return text
    found, edits = definitions(text), []
    for name, (start, end) in found.items():
        body = text[start:end]
        if name in ("xv_ldv", "xv_stv"):
            if squeeze(body) == canonical(name):
                edits.append((start, end, "static __forceinline xv xv_ldv(u32 k) { xv r; xs_ldv(r.w, tc_vr[k]); return r; }" if name == "xv_ldv"
                              else "static __forceinline void xv_stv(u32 k, xv v) { xs_stv(tc_vr[k], v.w); }"))
            continue
        known = name in vmx.SIMD
        if not known and name not in EXTRA:
            continue
        ops, mask, number = (vmx.SIMD[name], name in vmx.SIMD_MASK, 0) if known else EXTRA[name]
        head = re.sub(r"\s+", " ", body[len("static"):body.index("{")]).strip()
        scalar_at = found.get(name + "_s")
        scalar = text[scalar_at[0]:scalar_at[1]] if scalar_at else body.replace(name + "(", name + "_s(", 1)
        if squeeze(scalar) != canonical(name).replace(name + "(", name + "_s(", 1):
            continue
        noinline = re.sub(r"^static\s+", "static __declspec(noinline) ", scalar)
        if known:   # the translator's own route switch, as xv_<name>_k
            switch = vmx.simd_text(name, vmx.H[name])
            switch = switch[switch.index("\n}\n") + 3:]
            middle = re.sub(r"^static\s+", "static __declspec(noinline) ", switch).replace(name + "(", name + "_k(", 1) + "\n"
        else:
            middle = route(name, ops, mask, number, head)
        if scalar_at:
            edits.append((*scalar_at, noinline))
            edits.append((start, end, middle + inline(name, ops, mask, head)))
        else:
            edits.append((start, end, noinline + "\n" + middle + inline(name, ops, mask, head)))
    if not edits:
        return text
    for start, end, new in sorted(edits, reverse=True):
        text = text[:start] + new + text[end:]
    return HEADER + "#include <string.h>\n" + text


# ---- vector_carry
ANY_CALL = re.compile(r"\btc_callf?\(\s*(?:0x([0-9a-f]{8})u\s*,)?")
NUMBER = r"(?:0x[0-9a-f]+|\d+)"
STORE = rf"xv_stv\({NUMBER}u,\s*v\d+\);\s*"
CARRY = re.compile(rf"((?:{STORE})+)((?:a\.\w+\[\d+\]\s*=[^;{{}}]*;\s*)*)([^;{{}}]*\btc_callf?)\(0x([0-9a-f]{{8}})u(,\s*&a\)[^;{{}}]*;\s*)"
                   rf"((?:v\d+\s*=\s*xv_ldv\({NUMBER}u\);\s*)+)")
OWN_STORE = re.compile(rf"xv_stv\(({NUMBER})u,\s*v(\d+)\);")
LOAD = re.compile(rf"v(\d+)\s*=\s*xv_ldv\(({NUMBER})u\);\s*")


def outline(text):
    """What vector_carry needs of one function: whether it is without vectors and host helpers, and the functions it calls (None: one
    through a pointer)."""
    plain = not re.search(r"\bxv_|\btc_vr\b|\bxb_|setjmp|longjmp", text)
    calls = {m[1] for m in ANY_CALL.finditer(text)}
    return plain, None if None in calls else {int(c, 16) for c in calls}


def without_vectors(outlines, slots):
    """The addresses whose whole call tree is translated code with no vector register in it: calling one leaves tc_vr alone."""
    clean = {a for a, (plain, calls) in outlines.items() if a in slots and plain and calls is not None}
    callers = {}
    for a in clean:
        for c in outlines[a][1]:
            callers.setdefault(c, []).append(a)
    gone = [c for c in callers if c not in clean]
    while gone:
        for a in callers.get(gone.pop(), ()):
            if a in clean:
                clean.discard(a)
                gone.append(a)
    return clean


def vector_carry(text, clean, slots):
    """Drop the reload of a register stored for a call into CLEAN: its local holds what tc_vr holds. The call goes to the _nv entry,
    which in check mode compares tc_vr across it."""
    dropped = 0

    def call(m):
        nonlocal dropped
        target = int(m[4], 16)
        if target not in clean:
            return m[0]
        own = {v for k, v in OWN_STORE.findall(m[1]) if int(k, 0) == int(v)}

        def load(x):
            nonlocal dropped
            if int(x[1]) != int(x[2], 0) or x[1] not in own:
                return x[0]
            dropped += 1
            return ""
        loads = LOAD.sub(load, m[6])
        if loads == m[6]:
            return m[0]
        return f"{m[1]}{m[2]}{m[3].replace('tc_call', 'xb_tc_call')}_slot_nv({slots[target]}u{m[5]}{loads}"
    return CARRY.sub(call, text), dropped
