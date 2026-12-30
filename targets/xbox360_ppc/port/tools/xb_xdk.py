"""Opt-in XDK kernels over the raw generated C, before the nativiser rewrites it.

The first word only selects candidates. Require the entire guest routine
and its generated function, including the call ABI, to match independently.
Relocated direct calls retain their original targets. No title or PC keys.
"""
from collections import defaultdict
import json
import re

import xb_dsp
import xb_media
from xb_xdk_catalogue import ROWS
from xb_xdk_match import Catalogue, body_digest, digest
from xb_crt_signatures import RELOCATED, SIGNATURES
from xb_media_signatures import SIGNATURES as MEDIA

ENTRY = re.compile(r"\b(?:u64|void|f64) fn_[0-9a-f]{8}\([^;{}]*\)\s*\{")
INDEX = defaultdict(dict)
for kind, prefix, length, machine, generated in SIGNATURES + MEDIA:
    INDEX[bytes.fromhex(prefix)].setdefault(length, {}).setdefault(machine, {})[generated] = kind


MASKED = Catalogue([row for row in ROWS + RELOCATED if row[0] != "clip"])


def candidates(image, base, slots):
    found = {}
    for pc in slots:
        at = pc - base
        if not 0 <= at <= len(image) - 4 or pc & 3:
            continue
        hit = MASKED.lookup(image, at)
        for length, table in INDEX.get(image[at:at+4], {}).items():
            if at + length <= len(image):
                match = table.get(digest(image[at:at+length]))
                if match:
                    hit.update(match)
        if hit:
            found[pc] = hit
    return found


def scan(ws, slots):
    base = json.loads((ws / "image.json").read_text()).get("load_address", 0x82000000)
    return candidates((ws / "image.bin").read_bytes(), base, slots)


def crt(kind, body):
    args = "(u32)arg_r3, (u32)arg_r4, (u32)arg_r5"
    if kind == "xmemset":
        anchor = "if (((u32)arg_r4 & 0xffu) != 0u) {"
        return body.replace(anchor, """if (!xb_vmx_mode && !(r11 & 127u) && xb_crt_span((u32)r11, (u32)r9 << 7)) {
            memset(tc_base + tc_port_address((u32)r11), (u8)arg_r4, (u32)r9 << 7);
            r11 += r9 << 7;
        } else """ + anchor)
    if kind == "qsort":
        return re.sub(r"do \{\n(\s+)r8 = \(u64\)rd8\(\(u32\)r11\);",
                      r"{ u32 n = xb_swap_prefix((u32)r11, (u32)(r9+r11), (u32)r10); "
                      r"r11 += n; r10 -= n; }\n\1\g<0>", body)
    if kind == "floor":
        constants = re.findall(r"rdf64\(0x\w+u\)", body)
        if len(constants) != 2:
            return body
        return body.replace("{\n", """{
    if (arg_f1 != 0.0 && fabs(arg_f1) < 4503599627370496.0 &&
        fabs(arg_f1) <= """ + constants[0] + " && " + constants[1] + " == 1.0) return floor(arg_f1);\n", 1)
    if kind == "memcpy":
        # Save before reading src and restore from memory in case dst aliases the save.
        anchor = "wr64((u32)((u64)sp0 - 8ull), arg_r3);"
        return body.replace(anchor, anchor + f"\n    if (xb_crt_copy({args}, 0)) return rd64(sp0 - 8u);", 1)
    if kind == "xmemcpy":
        anchor = "else if ((u32)r29 >= 0x80u) {"
        return body.replace(anchor, anchor + """
            u32 skip = xb_vmx_mode ? 0u : xb_crt_blocks((u32)r30, (u32)r31, (u32)r29);
            r30 += skip; r31 += skip; r29 -= skip;""", 1)
    if kind == "memmove":
        # The forward tail dispatch has its own frame, hooks and stack writes.
        anchor = "if (!c0lt) {"
        return body.replace(anchor, anchor + f"\n        if (xb_crt_copy({args}, 1)) return arg_r3 + (arg_r5 & 0xffffffff00000000ull);", 1)
    if kind == "memset":
        start = """if (xb_crt_span((u32)arg_r3, (u32)arg_r5)) {
        memset(tc_base + tc_port_address((u32)arg_r3), (u8)arg_r4, (u32)arg_r5);
        return;
    }"""
    elif kind == "memcmp":
        start = ("if (xb_crt_span((u32)arg_r3, (u32)arg_r5) && xb_crt_span((u32)arg_r4, (u32)arg_r5))"
                 f"\n        return xb_crt_compare({args});")
    elif kind == "sqrt":
        start = "if (arg_f1 >= 0.0) return sqrt(arg_f1);"
    elif kind in ("sin", "cos", "atan2", "log"):
        return body.replace("ppc_fmadd(", "xb_crt_madd(")
    elif kind == "pow":
        # x^0 is the only path here with neither a nested guest call nor
        # an approximation. Keep both argument saves and every frame spill.
        zero = re.search(r"f27 = (rdf64\(0x\w+u\));\n    if \(arg_f2 != f27\)", body)
        one = re.search(r"f1 = (rdf64\(0x\w+u\));\n    return f1;\n\}$", body)
        if not zero or not one:
            return body
        start = f"""if ((tc_sp >> 29) != 4u && arg_f2 == {zero[1]} && xb_crt_span(tc_sp - 0x48u, 0x44u)) {{
        wr32(tc_sp - 8u, 0x700ff000u);
        memset(tc_base + tc_port_address(tc_sp - 0x48u), 0, 0x40u);
        wr32(tc_sp - 0xb0u, tc_sp);
        wrf64(tc_sp + 0x10u, arg_f1);
        wrf64(tc_sp + 0x18u, arg_f2);
        return {one[1]};
    }}"""
    else:
        return body
    return body.replace("{\n", "{\n    " + start + "\n", 1)


def apply(text, pc, match):
    if not match:
        return text
    m = ENTRY.search(text)
    if not m or f"fn_{pc:08x}(" not in m[0]:
        return text
    end = text.find("\n\n", m.end())
    if end < 0:
        return text
    body = text[m.start():end]
    kind = match.get(digest(re.sub(r"fn_[0-9a-f]{8}", "@", body).encode()))
    kind = kind or match.get(body_digest(body))
    if not kind:
        return text
    if kind.startswith("wmv_"):
        updated, header = xb_media.apply(kind, body), "xb_media.h"
    elif kind in xb_dsp.KINDS:
        updated, header = xb_media.pack_args(xb_dsp.apply(kind, body)), "xb_dsp.h"
    else:
        updated, header = crt(kind, body), "xb_crt.h"
    if updated == body:
        return text
    # Older port C counted a.r12 as a reference to a local r12.
    if not re.search(r"(?<![.\w])r12\b", updated.replace(", r12 = 0", "")):
        updated = updated.replace(", r12 = 0", "")
    prefix = text[:m.start()]
    if kind == "reverb":
        # The compact VMX check loop otherwise trips clang's misleading-indentation diagnostic.
        loop = "for(k_=0;k_<4;k_++)\nif(m_&(1<<k_))q_.w[k_]=s_.w[k_];"
        prefix = prefix.replace(loop, loop.replace("\n", "{") + "}")
    print(f"xdk-hle: {kind} {pc:08x}", flush=True)
    return f'#include "{header}"\n' + prefix + updated + text[end:]
