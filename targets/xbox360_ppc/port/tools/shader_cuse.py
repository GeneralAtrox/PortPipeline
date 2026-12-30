"""shader_cuse.py: which constant registers a converted shader reads, recorded in its row of gen/shaders.c (runtime/xb.h XbShader.cgrp) so a draw
copies only those to the host (XB_CONST_USE, runtime/xb_d3d_cuse.h).

The converter writes every read of the shader's constant file in one form, c[N] (shader_convert.Shader.const), and a read relative to a0 as
xb_crel(...), whose index is known only on the GPU. So the HLSL text itself says what is read: bit g of the mask is set when the text reads one of
c[4g] .. c[4g + 3]. Anything else in the text that indexes c (a form this scan does not know) or any xb_crel gives every group, as before. The
declaration of the constant buffer (float4 c[256]) is not a read.

Nearest existing: targets/xbox360_ppc/port/tools/shader_convert.py - it makes the text and the rows; this reads the text it made (shader_convert.py
is at its size allowance, so the row's layout moved here with the new field).
"""
import re
import struct

import shader_extra
from shader_decode import alu_fields, old_fetch_grid, old_fetch_semantics
from shader_expr import MAXA_VEC, MOVA_SCA, const_rel, swz_comps

READ = re.compile(r"\bc\[(\d+)\]")
ANY = re.compile(r"\bc\[")
ALL = (1 << 64) - 1


def groups(text):
    """The mask of groups of four constant registers the HLSL text reads; every group when it cannot say."""
    if "xb_crel(" in text:
        return ALL
    reads = [int(n) for n in READ.findall(text)]
    decl = text.count("float4 c[256]")
    if len(ANY.findall(text)) != len(reads) or sum(1 for n in reads if n >= 256) != decl:
        return ALL   # an index the scan does not know, or a register past the file: say every group
    mask = 0
    for n in reads:
        if n < 256:
            mask |= 1 << (n >> 2)
    return mask


def a0_upper(sh):
    """Union every possible address write with the initial zero, including predicated and loop-carried values."""
    upper = writes = 0
    for step, words, _ in sh.steps:
        if step != "alu":
            continue
        a = alu_fields(words)
        for i, enabled in ((0, a["vop"] == MAXA_VEC), (2, a["sop"] in MOVA_SCA)):
            if not enabled:
                continue
            writes += 1
            if i == 2 and a["sclamp"]:
                upper = max(upper, 1)
                continue
            reg = a["reg"][i]
            absolute = reg & 128 if a["sel"][i] else a["abs_const"]
            if a["neg"][i] and absolute:
                continue
            if a["sel"][i] or reg not in sh.literal_regs or all(const_rel(a, i)):
                return 255, None
            value = sh.literal_regs[reg][swz_comps(a["swz"][i])[3]]
            # Only exact small integers. Rounding and floor agree for these.
            if not -255 <= value <= 255 or int(value) != value:
                return 255, None
            upper = max(upper, abs(int(value)))
    return upper, writes


def relative_prefix(sh, text):
    """VS upload only. Keep cgrp conservative for projection detection and snapshot decoding."""
    if sh.kind != "vs" or "xb_crel(" not in text:
        return 0
    helper = shader_extra.relative_const(sh.literal_regs)
    if text.count(helper) != 1:
        return 256
    body = text.replace(helper, "")
    upper, writes = a0_upper(sh)
    offsets = re.findall(r"xb_crel\(xb_a0 \+ (\d+)\)", body)
    if (writes is None or not offsets or len(offsets) != body.count("xb_crel") or
            body.count("xb_a0") != len(offsets) + writes + 1 or "int xb_a0 = 0;" not in body):
        return 256
    direct = groups(re.sub(r"xb_crel\(xb_a0 \+ \d+\)", "0", body))
    end = max(direct.bit_length() * 4, max(map(int, offsets)) + upper + 1)
    return min(256, (end + 15) & ~15)


def vertex_texture_slots(c, sh):
    if c["kind"] != "vs" or not sh.samplers or sh.uses_mx:
        return 0
    # Bit zero keeps the existing mapping from guest slot 16 to host vertex slot 0.
    return sum(2 << slot for slot in sh.samplers) if sh.vs_fetch else 1


def vertex_grid(sh):
    """Recognise XDK 3529 vertex-ID prologues that wrap every fetch to a mesh row.

    Return the width constant plus one and its lane. The high bit distinguishes
    this from the older fixed divisor. The shader still needs the original ID
    to select its corner, even when multiple IDs fetch the same attributes.
    """
    if sh.kind != "vs" or sh.c["container"][:3] != b"\x10\x2a\x11" or not sh.vfetch or sh.uses_mx:
        return 0, 0
    steps = sh.steps
    start = next((i for i, (kind, _, _) in enumerate(steps) if kind == "fetch"), 0)
    if start not in (2, 8):
        return 0, 0
    if any(kind != "alu" or cf["op"] != 1 for kind, _, cf in steps[:start]):
        return 0, 0
    fetches = [words for kind, words, _ in steps if kind == "fetch" and not words[0] & 31]
    if any(words[0] & 0xc0000fe0 for words in fetches) or len(fetches) != len(sh.vfetch):
        return 0, 0
    if any(kind != "fetch" for kind, _, _ in steps[start:start + len(fetches)]):
        return 0, 0
    ops = [tuple(words) for _, words, _ in steps[:start]]
    reg = (ops[0][2] >> 8) & 255
    if reg in sh.literal_regs:
        return 0, 0
    # SGE, MAD: subtract c[N].x once for the second copy.
    if ops == [(0xc8010005, 0x006c6c00, 0x86000000 | reg << 8),
               (0xc8010000, 0x046c6c6c, 0x6b000500 | reg << 16)]:
        return 0x80000000 | (reg + 1), 0
    # MAD, FLOOR, MUL, ADD: index -= floor(index * c[N].y + c[N].w) * c[N].z.
    # The following MOVA and three constant loads only populate corner data.
    if (ops[:5] == [(0xc8010001, 0x006cb11b, 0x8b000000 | reg << 8 | reg),
                    (0x34100100, 0x0000006c, 0x22000001),
                    (0xc8020000, 0x006cc600, 0x81010000 | reg << 8),
                    (0xc8010000, 0x026cb100, 0xc0000000),
                    (0x5c100100, 0x0000006c, 0x22000001)]
            and all((a & 0xffff003f) in (0xc8020005, 0xc8040005, 0xc8080005)
                    and b >> 24 == 0xe0 and c >> 24 == 2 for a, b, c in ops[5:])):
        return 0x80000000 | (reg + 1), 2
    return 0, 0


def xg_fetch_semantics(c, offsets):
    """Match XGRegisterVertexShader's patch records to the fetches in execution order."""
    data = c["container"]
    if not offsets or data[:3] != b"\x10\x2a\x11":
        return []
    start = struct.unpack_from(">I", data, 24)[0]
    if not start or start + 36 > len(data):
        return []
    prefix, = struct.unpack_from(">I", data, start)
    skip, count = struct.unpack_from(">II", data, start + 24)
    at = start + 4 * (skip + 9)
    if not count or at + 4 * count > len(data):
        return []
    words = struct.unpack_from(f">{count}I", data, at)
    by_offset = {prefix + 12 * (word & 0xfff): (word >> 12) & 0xff for word in words}
    return [by_offset.get(offset, 0x100) for offset in offsets]


def row(c, sh, text_ref, gs, fetch, places, text):
    """One converted shader's row of xb_shader_table, as declared in runtime/xb.h."""
    co, cl, go, gl = places
    semantics = old_fetch_semantics(c, sh.fetch_at)
    width, quotient = old_fetch_grid(c, sh.steps, sh.literal_regs) if semantics else vertex_grid(sh)
    semantics = semantics or xg_fetch_semantics(c, sh.fetch_at)
    sem = ", ".join("0x%xu" % (usage + 1) for usage in semantics) if semantics else "0"
    return "    {0x%08xu, %d, %d, %d, %s, %s, {%s}, 0, %du, %du, %du, %du, 0x%016xull, 1, %d, {%s}, %du, 0x%xu, 0x%08xu, %d, %d, %du}," % (
        c["addr"], c["kind"] == "ps", len(sh.vfetch), sh.n_interp_in, text_ref, gs, fetch, co, cl, go, gl, groups(text),
        vertex_texture_slots(c, sh), sem, width, quotient, shader_extra.ucode_hash(c), sh.uses_mx,
        c["kind"] == "ps" and 16 in sh.samplers, relative_prefix(sh, text))
