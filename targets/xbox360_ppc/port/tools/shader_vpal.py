"""shader_vpal.py: GPU bone palettes for made vertex shaders whose fetches read a palette by an earlier fetch's value (Too Human's skinning).

A vertex fetch whose index register lane (src, src_swz) was last written by an earlier vertex fetch, with no ALU write between, reads a
palette row at that value, not the vertex's own element (runtime/xb_d3d_vtx.h vfetch_index_sources does the same at a draw). The draw
converted those rows on the CPU into every vertex (3 to 12 float4 a vertex), so a skinned mesh was never the same twice and was converted
and uploaded again each frame. Here each such shader gets a second HLSL text: the palette fetches leave VSIn (the static mesh keeps its
primary inputs only, renumbered), and each becomes one call of xb_vfetch_pal, which reads the row from Buffer<float4> xb_vpal (t19) by the
index register, with the descriptor in cbuffer VPal (b5): x the row's first float4, y float4s an element, z the live selects (12 bits),
bit 12 round to nearest, bits 16.. the row count staged (lim; index lim is the (0,0,0,1) row an absent element reads).

The original rows of xb_shader_table are untouched (XB_GPU_SKIN=0 is the old path exactly). The variants go to a side table:
vpal_table.c (xb_vpal_table, sorted by address) and vpal_dxbc.obj (xb_vpal_dxbc). Each row records the static write mask of every fetch
(the runtime takes the variant only while the game's patched selects write the same lanes) and, for each palette slot, its fetch, the
fetch its index comes from and that index's component.

gen_xbox.py calls build() for a game whose xb_game.h has XB_VPAL. A shader whose text is not the plain form, or that reads an index out of another palette
row, gets no variant and draws as before.
Nearest existing: shader_convert.py, which makes the texts this one changes.

usage: py -3.12 -I shader_vpal.py <shaders.c> <container folder>[;folder...] <image.bin> <out folder>
"""
import pathlib
import re
import sys

import shader_convert as sc
from shader_bytecode import Bytecode, coff_obj
from shader_decode import alu_fields, fetch_fields

MAX_VPAL = 16
COMP = "xyzw"

HELPER = """cbuffer VPal : register(b5) { uint4 xb_vp[16]; };   // runtime/xb_gpu_vpal.h: one descriptor a palette fetch
Buffer<float4> xb_vpal : register(t19);                     // the frame's bone palettes, unswizzled float4 rows
float xb_vsel(float4 s, uint q) { return q == 0u ? s.x : q == 1u ? s.y : q == 2u ? s.z : q == 3u ? s.w : q == 5u ? 1.0 : 0.0; }
float4 xb_vfetch_pal(uint p, float x)   // the CPU's indexed fetch (xb_vconv.c vc_indexed): round or floor, absent past the rows staged
{
    uint4 d = xb_vp[p];
    uint lim = d.z >> 16;
    if (d.z & 0x1000u) x = x + 0.5;
    uint u = (x >= 0.0 && x < (float)lim) ? (uint)x : lim;
    float4 s = xb_vpal.Load((int)(d.x + u * d.y));
    return float4(xb_vsel(s, d.z & 7u), xb_vsel(s, (d.z >> 3) & 7u), xb_vsel(s, (d.z >> 6) & 7u), xb_vsel(s, (d.z >> 9) & 7u));
}
"""


def classify(sh):
    """[(k, kind, info)] in fetch order: kind "prim", or "pal" with (m, c, src register); None when the shader is not one to vary."""
    writer = {}   # (gpr, lane) -> the vertex fetch that wrote it last, cleared by an ALU write
    out, masks, dsts, k = [], [], [], 0
    for kind_s, x, d in sh.steps:
        if kind_s == "alu":
            a = alu_fields(x)
            if a["vdest_rel"] or a["sdest_rel"]:
                writer.clear()
                continue
            for reg, mask in ((a["vdest"], a["vmask"]), (a["sdest"], a["smask"])):
                for lane in range(4):
                    if mask >> lane & 1:
                        writer.pop((reg, lane), None)
            continue
        if kind_s != "fetch":
            continue
        f = fetch_fields(x)
        if f["op"] != 0:
            if f["dst_am"]:
                writer.clear()
            for lane in range(4):   # a texture fetch writes its destination too
                writer.pop((f["dst"], lane), None)
            continue
        src_lane = x[0] >> 30
        m = None if f["src_am"] else writer.get((f["src"], src_lane))
        sels = [(f["dst_swz"] >> (3 * i)) & 7 for i in range(4)]
        masks.append(sum(1 << i for i in range(4) if sels[i] != 7))
        dsts.append((f["dst"], f["dst_swz"]))
        out.append((k, "pal", (m, src_lane, f["src"])) if m is not None else (k, "prim", None))
        for lane in range(4):
            if sels[lane] != 7:
                writer[(f["dst"], lane)] = k
            elif f["dst_am"]:
                writer.clear()
        k += 1
    if k != len(sh.vfetch):
        return None
    pal = [e for e in out if e[1] == "pal"]
    if not pal or len(pal) > MAX_VPAL:
        return None
    if any(out[m][1] == "pal" for _, _, (m, _, _) in pal):   # an index read from a palette row: its value is not in the static mesh
        return None
    return out, masks, dsts


def variant(text, sh, cls):
    """The HLSL with palette fetches read from xb_vpal: VSIn keeps the primary fetches, renumbered; None if the text is not the plain form."""
    out, _, dsts = cls
    if "#ifdef XB_PATCH_DOMAIN" in text or sh.uses_mx or "xb_patch_rows" in text:
        return None
    newk, slot = {}, {}
    for k, kind, _ in out:
        if kind == "prim":
            newk[k] = len(newk)
        else:
            slot[k] = len(slot)
    lines = text.split("\n")
    try:
        s0 = lines.index("struct VSIn {")
    except ValueError:
        return None
    s1 = lines.index("};", s0)
    if s1 - s0 - 1 != len(out):
        return None
    res = lines[:s0] + HELPER.rstrip("\n").split("\n") + ["struct VSIn {"]
    res += ["    float4 a%d : ATTR%d;" % (j, j) for j in range(len(newk))] + ["};"]
    fetch_hdr = re.compile(r"^    // VFETCH #(\d+) into r(\d+) \(swizzle ([0-9a-f]{3})\)$")
    lane_line = re.compile(r"^    r(\d+)\.([xyzw]) = v\.a(\d+)\.([xyzw]);$")
    i, seen = s1 + 1, 0
    body = lines[s1 + 1:]
    j = 0
    while j < len(body):
        ln = body[j]
        h = fetch_hdr.match(ln)
        if not h:
            if re.search(r"\bv\.a\d+\b", ln):
                return None   # an input read anywhere but a fetch's own lines
            res.append(ln)
            j += 1
            continue
        k, dst = int(h.group(1)), int(h.group(2))
        if k >= len(dsts) or dsts[k] != (dst, int(h.group(3), 16)):
            return None   # the table's text is not this microcode's
        res.append(ln)
        j += 1
        lanes = []
        while j < len(body) and (lm := lane_line.match(body[j])):
            if int(lm.group(1)) != dst or int(lm.group(3)) != k or lm.group(2) != lm.group(4):
                return None
            lanes.append(lm.group(2))
            j += 1
        if k in newk:
            res += ["    r%d.%s = v.a%d.%s;" % (dst, c, newk[k], c) for c in lanes]
        else:
            m, c, src = out[k][2]
            if lanes:
                res.append("    { float4 xb_pf = xb_vfetch_pal(%du, r%d.%s); %s }   // palette slot %d: index fetch #%d's %s" % (
                    slot[k], src, COMP[c], " ".join("r%d.%s = xb_pf.%s;" % (dst, q, q) for q in lanes), slot[k], m, COMP[c]))
        seen += 1
    if seen != len(out):
        return None
    del i
    return "\n".join(res)


def c_text(lit):
    """The text a C literal of shader_convert.c_literal holds."""
    out = []
    for ln in lit.split("\n"):
        body = ln.strip()[1:-1]
        out.append(re.sub(r"\\(.)", lambda m: "\n" if m.group(1) == "n" else m.group(1), body))
    return "".join(out)


def table_rows(text):
    """{addr: (row text, hlsl name)} for the vertex shader rows of shaders.c, and {name: C literal}."""
    rows = {}
    for r in re.findall(r"^    \{0x[0-9a-f]{8}u, 0, .*$", text, re.M):
        mt = re.match(r"^    \{0x([0-9a-f]{8})u, 0, (\d+), (\d+), (sh_\d+|0), ", r)
        if mt and mt.group(4) != "0":
            rows[int(mt.group(1), 16)] = (r, mt.group(4), int(mt.group(2)))
    lits = dict(re.findall(r"static const char (sh_\d+)\[\] =\n(.*?);\n(?=static const char|\nconst XbShader)", text, re.S))
    return rows, lits


def build(table, folders, image, gen, obj, cache, base=0x82000000):
    """Writes gen/vpal_table.c and obj/vpal_dxbc.obj from the build's shaders.c, only when they change. The counts, and the shaders that did not compile."""
    text = pathlib.Path(table).read_text(encoding="utf-8")
    rows, lits = table_rows(text)
    cs = {c["addr"]: c for c in sc.find_containers(pathlib.Path(image).read_bytes(), base) if c and c["kind"] == "vs"}
    for folder in folders:
        for p in sorted(pathlib.Path(folder).glob("*.bin")) if str(folder) else []:
            c = sc.container_at(p.read_bytes(), 0, int(p.stem, 16))
            if c and c["kind"] == "vs":
                cs.setdefault(c["addr"], c)
    stats = dict(vs=len(rows), container=0, same_text=0, palette=0, varied=0, refused=0, n_in_max=0, n_prim_max=0, slots_max=0)
    found = []
    for addr in sorted(rows):
        row, name, n_in = rows[addr]
        c = cs.get(addr)
        if not c:
            continue
        stats["container"] += 1
        sh = sc.Shader(c)
        try:
            t = sh.hlsl()
        except sc.Unsupported:
            continue
        if name not in lits:
            continue
        t0 = c_text(lits[name])
        if sc.c_literal(t0) != lits[name]:
            continue
        stats["same_text"] += t == t0
        t = t0   # the table's own text (an older converter's for some rows): only its fetch lines change
        cls = classify(sh)
        if not cls:
            continue
        stats["palette"] += 1
        v = variant(t, sh, cls)
        if not v:
            stats["refused"] += 1
            continue
        found.append((addr, sh, cls, v, n_in))
    bc = Bytecode(cache)
    bc.run([(v, "vs_5_0") for _, _, _, v, _ in found])
    blob, entries, lit = bytearray(), [], []
    for addr, sh, (cl, masks, _), v, n_in in found:
        data = bc.code.get((v, "vs_5_0"))
        if not data:
            continue
        while len(blob) % 16:
            blob.append(0)
        off = len(blob)
        blob.extend(data)
        prim = [k for k, kind, _ in cl if kind == "prim"]
        pal = [(k, info) for k, kind, info in cl if kind == "pal"]
        name = "vp_%d" % len(lit)
        lit.append("static const char %s[] =\n%s;" % (name, sc.c_literal(v)))
        arr = lambda xs: "{" + ", ".join(str(x) for x in xs) + "}" if xs else "{0}"   # noqa: E731
        entries.append("    {0x%08xu, %d, %d, %d, %s, %s, %s, %s, %s, %s, %du, %du}," % (
            addr, n_in, len(prim), len(pal), arr(prim), arr(k for k, _ in pal), arr(info[0] for _, info in pal),
            arr(info[1] for _, info in pal), arr(masks), name, off, len(data)))
        stats["varied"] += 1
        stats["n_in_max"] = max(stats["n_in_max"], n_in)
        stats["n_prim_max"] = max(stats["n_prim_max"], len(prim))
        stats["slots_max"] = max(stats["slots_max"], len(pal))
    c_out = ["/* generated by tools/shader_vpal.py: GPU bone-palette variants of made vertex shaders; do not edit */", '#include "xb_vpal.h"', ""]
    c_out += lit + ["", "const XbVpalInfo xb_vpal_table[] = {"] + (entries or ["    {0}"]) + ["};",
              "const unsigned xb_vpal_count = %d;" % len(entries), ""]
    for p, data in ((pathlib.Path(gen) / "vpal_table.c", "\n".join(c_out).encode("utf-8")), (pathlib.Path(obj) / "vpal_dxbc.obj", coff_obj(bytes(blob), "xb_vpal_dxbc"))):
        p.parent.mkdir(parents=True, exist_ok=True)
        if not p.exists() or p.read_bytes() != data:
            p.write_bytes(data)
    stats["dxbc_bytes"] = len(blob)
    return stats, sorted("%08x" % addr for addr, _, _, v, _ in found if not bc.code.get((v, "vs_5_0")))


def for_game(kit, blobs, base):
    """gen_xbox.py's call: the objects to link besides the compiled files, none for a game without XB_VPAL."""
    if not re.search(r"^#define XB_VPAL\b", (kit.game / "xb_game.h").read_text(encoding="utf-8", errors="replace"), re.M):
        return []
    stats, bad = build(kit.gen / "shaders.c", blobs, kit.wsdir / "image.bin", kit.gen, kit.obj, kit.out / "shader_cache", base)
    print("bone palettes: %d of %d vertex shaders read them on the GPU, %d left as they are%s" % (
        stats["varied"], stats["vs"], stats["refused"], ", not compiled: " + " ".join(bad) if bad else ""), flush=True)
    return [kit.obj / "vpal_dxbc.obj"]


def main(argv):
    out = pathlib.Path(argv[3])
    stats, bad = build(argv[0], argv[1].split(";"), argv[2], out, out, out / "shader_cache")
    print(" ".join("%s=%s" % kv for kv in stats.items()), "not_compiled=%s" % (",".join(bad) or 0))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
