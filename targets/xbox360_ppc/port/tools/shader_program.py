"""Lower a decoded Xenos program to the body of an HLSL shader."""
import os
import struct
import shader_extra
from shader_decode import (EXEC_END, EXEC_OPS, FETCH, MADE, PRED_SCA, PRED_VEC, SCA, Unsupported, VEC,
                           alu_fields, bits, ctab, fetch_fields, pred_vec, walk_program)
from shader_expr import (COMP, KILL_SCA, KILL_VEC, MAXA_VEC, MOVA_SCA, SCA_EXPR, VEC_EXPR,
                         const_rel, operand, sw_text, swz_comps)


class ShaderProgram:
    def __init__(self, c):
        self.c = c
        self.kind = c["kind"]
        self.slots = []
        self.steps, self.nslots = walk_program(c["ucode"], self.slots)
        self.nlit = len(c["prefix"]) // 16
        self.lit = [struct.unpack(">4f", c["prefix"][16 * k:16 * k + 16]) for k in range(self.nlit)]
        self.literal_regs = shader_extra.literal_registers(c, self.lit)
        self.ctab = ctab(c["container"])
        self.loops = shader_extra.loop_constants(c["container"])   # the loop constants the compiler baked in

    def const(self, n, rel=False):
        if rel:   # c[a0 + n]: the cbuffer only; out of range reads 0 as the console's constant file does not wrap
            self.uses_a0 = True
            return "xb_crel(xb_a0 + %d)" % n
        if n in self.literal_regs:
            return shader_extra.float4(self.literal_regs[n])
        return "c[%d]" % n
    def convert(self):
        kind = self.kind
        body, regs = [], set()
        written = set()
        vfetch, samplers, outs, self.fetch_at = [], [], set(), []
        max_read_ps = -1
        self.uses_p0 = self.uses_end = self.uses_a0 = self.uses_mx = self.vs_fetch = False
        self.vertex_misc = 0
        alu_steps = (alu_fields(words) for step, words, _ in self.steps if step == "alu")
        memory_export = kind == "vs" and any(a["export"] and 32 <= a["vdest"] <= 37 for a in alu_steps)
        loops, mx_pending = [], False   # open loops (shader_extra.loop_lines); memory-export writes not yet flushed
        self.tex_kind = {}   # fetch constant: "2d" or "cube", as the fetches sample it
        blk = [None, None, False]   # the exec whose instructions are being written, the registers written before its guard opened, a conditional end seen
        jumps = []   # forward COND_JMPs: (target control-flow index, the bool that says it was taken)

        def flow_guard(d):
            return (["!xb_end"] if blk[2] else []) + ["!" + v for target, v in jumps if d["idx"] < target]

        def flow_condition(d, predicated):
            self.uses_p0 |= predicated
            term = "p0" if predicated else "xb_bool(%du)" % d["bool_addr"]
            return term if d["cond"] else "!" + term

        def close_block():
            if blk[1] is not None:
                if blk[0]["op"] in EXEC_END:
                    body.append("    xb_end = true;")
                    self.uses_end = blk[2] = True
                body.append("    }")
                written.intersection_update(blk[1])   # a guarded write may not happen: an interpolator read after it still needs the input
            blk[0] = blk[1] = None

        def guarded(start, snap, pred, cond):
            """Wraps the lines from body[start] in the instruction's predicate test."""
            if pred:
                self.uses_p0 = True
                body.insert(start, "    if (%sp0) {" % ("" if cond else "!"))
                body.append("    }")
                written.intersection_update(snap)

        def note_read(reg, comps):
            nonlocal max_read_ps
            regs.add(reg)
            if kind == "ps" and any((reg, c) not in written for c in comps):
                max_read_ps = max(max_read_ps, reg)

        for si, (kind_s, x, d) in enumerate(self.steps):
            if kind_s == "cf" and d["op"] == 11:
                if d["back"] or d["target"] <= d["idx"]:
                    raise Unsupported("control flow COND_JMP backward")
                close_block()
                test = flow_guard(d)
                if not d["uncond"]:
                    test.append(flow_condition(d, bool(d["pred"])))
                jumps.append((d["target"], "xb_j%d" % len(jumps)))
                body.append("    bool %s = %s;" % (jumps[-1][1], " && ".join(test) or "true"))
                continue
            if kind_s == "cf" and d["op"] in (7, 8):   # LOOP_START, LOOP_END: a for loop on the container's loop constant
                close_block()
                if any(d["idx"] < t for t, _ in jumps):
                    raise Unsupported("a jump across a loop")
                body.extend(shader_extra.loop_lines(self, d, loops, written))
                continue
            if kind_s == "cf" and d["op"] not in EXEC_OPS:
                if x != "ALLOC":
                    raise Unsupported("control flow %s" % x)
                if mx_pending:   # an allocation ends a memory-export block: its eM writes go to memory now
                    close_block()
                    body.append(shader_extra.MX_FLUSH)
                    mx_pending = False
                continue
            if d is not blk[0]:
                close_block()
                guard = flow_guard(d)
                if d["op"] not in (1, 2):
                    guard.append(flow_condition(d, d["op"] in (5, 6)))
                blk[0] = d
                if guard:
                    body.append("    if (%s) {" % " && ".join(guard))
                    blk[1] = set(written)
            if kind_s == "cf":
                continue
            start, snap = len(body), set(written)
            if kind_s == "fetch":
                f = fetch_fields(x)
                if f["op"] == 0:
                    k = len(vfetch)
                    vfetch.append((f["dst"], f["dst_swz"]))
                    self.fetch_at.append(self.c["ucode_addr"] - self.c["addr"] - self.c["size"] + 12 * self.slots[si])
                    regs.add(f["dst"])
                    body.append("    // VFETCH #%d into r%d (swizzle %03x)" % (k, f["dst"], f["dst_swz"]))
                    for i in range(4):
                        sw = (f["dst_swz"] >> (3 * i)) & 7
                        if sw == 7:
                            continue
                        val = {0: "v.a%d.x" % k, 1: "v.a%d.y" % k, 2: "v.a%d.z" % k, 3: "v.a%d.w" % k, 4: "0.0", 5: "1.0"}.get(sw)
                        if self.c["addr"] >= MADE and self.c["container"][:3] != b"\x10\x2a\x0e":   # later XDK: the draw applies the patched selects
                            val = "v.a%d.%s" % (k, COMP[i])
                        elif sw < 4 and f["exp_adjust"]:
                            val += " * %r" % (2.0 ** f["exp_adjust"])
                        if val is None:
                            raise Unsupported("vertex fetch destination swizzle %d" % sw)
                        body.append("    r%d.%s = %s;" % (f["dst"], COMP[i], val))
                        written.add((f["dst"], i))
                elif (f["op"] == 1 and kind == "vs" and (memory_export or f["const"] < 16)
                      and self.c["container"][:3] != b"\x10\x2a\x0e"):
                    expr, cs = shader_extra.vs_fetch(self, f, COMP)
                    note_read(f["src"], cs)
                    regs.add(f["dst"])
                    if f["const"] not in samplers:
                        samplers.append(f["const"])
                    if not memory_export:
                        expr = "xb_tg(%s, %du)" % (expr, f["const"])
                    body.append("    { float4 t = %s; %s }" % (expr, shader_extra.dst_parts(f, written, COMP)))
                elif f["op"] == 1:
                    if kind == "vs" and (f["const"] != 16 or f["dim"] != 1 or f["denorm"] or bits(x[1], 28, 2)):
                        raise Unsupported("vertex texture fetch")
                    cx, cy, cz = f["src_swz"] & 3, (f["src_swz"] >> 2) & 3, (f["src_swz"] >> 4) & 3      # two bits per coordinate, absolute
                    cube, vol = f["dim"] == 3, f["dim"] == 2   # dimension 2: a 3D texture (runtime xb_d3d_tex3d.h), sampled with x, y and z
                    if cube and (f["off"][0] or f["off"][1]):
                        raise Unsupported("cube fetch with a texel offset")
                    if cube and f["denorm"]:
                        raise Unsupported("cube fetch with unnormalised coordinates")
                    tk = "cube" if cube else "3d" if vol else "2d"
                    if self.tex_kind.setdefault(f["const"], tk) != tk:
                        raise Unsupported("one fetch constant sampled as 2D and as a cube")
                    note_read(f["src"], (cx, cy, cz) if cube or vol else (cx, cy))
                    if f["const"] not in samplers:
                        samplers.append(f["const"])
                    regs.add(f["dst"])
                    coord = "r%d.%s%s" % (f["src"], COMP[cx], COMP[cy])
                    # A 2D fetch's texel offset, in signed halves of a texel.
                    if vol:
                        coord = "r%d.%s%s%s" % (f["src"], COMP[cx], COMP[cy], COMP[cz])
                        if any(f["off"]) and os.environ.get("XB_CONV_TEXOFF", "1") != "0":
                            coord = "(%s + float3(%r, %r, %r) / xb_tsz3(tex%d))" % (coord, f["off"][0] * 0.5, f["off"][1] * 0.5, f["off"][2] * 0.5, f["const"])
                    elif not cube and (f["off"][0] or f["off"][1]) and os.environ.get("XB_CONV_TEXOFF", "1") != "0":
                        coord = "(%s + float2(%r, %r) / xb_tsz(tex%d))" % (coord, f["off"][0] * 0.5, f["off"][1] * 0.5, f["const"])
                    if cube:
                        coord = "xb_cube_dir(float3(r%d.%s, r%d.%s, r%d.%s%s))" % (f["src"], COMP[cx], f["src"], COMP[cy], f["src"], COMP[cz],
                                                                                 " + %.1f" % (f["off"][2] * 0.5) if f["off"][2] else "")
                    # Explicit LOD uses the register plus the fetch's signed bias.
                    if kind == "vs":   # no computed or register LOD: sample level zero
                        smp = "SampleLevel(smp16, %s, 0.0)" % coord
                    elif f["const"] == 16:
                        if tk != "2d" or f["denorm"]:
                            raise Unsupported("texture 16 requires a normalised 2D fetch")
                        smp = "xb_sample16(%s)" % coord
                    else:
                        lod = "xb_lod" if self._setlod and f["register_lod"] else ""
                        if f["lod_bias"]:
                            lod = (lod + " + " if lod else "") + repr(f["lod_bias"])
                        if not f["computed_lod"]:
                            smp = "SampleLevel(smp%d, %s, %s)" % (f["const"], coord, lod or "0.0")
                        elif lod:
                            smp = "SampleBias(smp%d, %s, %s)" % (f["const"], coord, lod)
                        else:
                            smp = "Sample(smp%d, %s)" % (f["const"], coord)
                    sample = smp if smp.startswith("xb_sample16(") else "tex%d.%s" % (f["const"], smp)
                    parts = shader_extra.dst_parts(f, written, COMP)
                    body.append("    { float4 t = xb_tg(%s, %du); %s }" % (sample, f["const"], parts))
                elif f["op"] == 18 and self.kind == "ps":
                    # Renegade Ops f0a21a8d. Read both source lanes before any write, even for dst == src.
                    cx, cy = f["src_swz"] & 3, (f["src_swz"] >> 2) & 3
                    note_read(f["src"], (cx, cy))
                    regs.add(f["dst"])
                    uv = f"r{f['src']}.{COMP[cx]}{COMP[cy]}"
                    grad = f"float4(ddx_coarse({uv}), ddy_coarse({uv})).xzyw"
                    body.append("    { float4 t = %s; %s }" % (grad, shader_extra.dst_parts(f, written, COMP)))
                elif f["op"] == 17 and self.c["kind"] == "ps" and f["dim"] != 3 and f["const"] < 16 and os.environ.get("XB_CONV_COMPLOD", "1") != "0":
                    # getCompTexLOD (fetch 17): the level of detail a fetch at these coordinates would take, into x (Xenia's translator gives the
                    # unclamped LOD the same way). Too Human's f8b7f8b3 uses it; refused before, so its draws were skipped. XB_CONV_COMPLOD=0 refuses it again
                    cx, cy = f["src_swz"] & 3, (f["src_swz"] >> 2) & 3
                    if self.tex_kind.setdefault(f["const"], "2d") != "2d":
                        raise Unsupported("one fetch constant sampled as 2D and as a cube")
                    note_read(f["src"], (cx, cy))
                    if f["const"] not in samplers:
                        samplers.append(f["const"])
                    regs.add(f["dst"])
                    parts = []
                    for i in range(4):
                        sw = (f["dst_swz"] >> (3 * i)) & 7
                        if sw == 7:
                            continue
                        parts.append("r%d.%s = %s;" % (f["dst"], COMP[i], {0: "t.x", 1: "t.y", 2: "t.z", 3: "t.w", 4: "0.0", 5: "1.0"}.get(sw, "0.0")))
                        written.add((f["dst"], i))
                    body.append("    { float4 t = float4(tex%d.CalculateLevelOfDetailUnclamped(smp%d, r%d.%s%s), 0.0, 0.0, 0.0); %s }" % (
                        f["const"], f["const"], f["src"], COMP[cx], COMP[cy], " ".join(parts)))
                elif f["op"] == 19 and self.c["kind"] == "ps" and f["dim"] != 3 and os.environ.get("XB_CONV_WEIGHTS", "1") != "0":
                    # getTextureWeights (fetch 19): the bilinear weights a linear fetch at these coordinates takes, x and y the fractions of the
                    # coordinates in texels less a half (with the fetch's offset), z the fraction of the level, w 0; a point filter in the
                    # instruction (mag and min 0) gives 0 (Xenia: GetTextureWeights). XB_CONV_WEIGHTS=0 refuses it again
                    cx, cy = f["src_swz"] & 3, (f["src_swz"] >> 2) & 3
                    if self.tex_kind.setdefault(f["const"], "2d") != "2d":
                        raise Unsupported("one fetch constant sampled as 2D and as a cube")
                    note_read(f["src"], (cx, cy))
                    if f["const"] not in samplers:
                        samplers.append(f["const"])
                    regs.add(f["dst"])
                    uv = "r%d.%s%s" % (f["src"], COMP[cx], COMP[cy])
                    px = "%s - 0.5" % uv if f["denorm"] else "%s * xb_tsz(tex%d) - 0.5" % (uv, f["const"])
                    px += " + float2(%r, %r)" % (f["off"][0] * 0.5, f["off"][1] * 0.5) if f["off"][0] or f["off"][1] else ""
                    lod = "xb_lod" if getattr(self, "_setlod", False) and bits(x[1], 29, 1) else                         "tex%d.CalculateLevelOfDetailUnclamped(smp%d, %s)" % (f["const"], f["const"], uv)
                    point = bits(x[1], 12, 2) == 0 and bits(x[1], 14, 2) == 0
                    parts = []
                    for i in range(4):
                        sw = (f["dst_swz"] >> (3 * i)) & 7
                        if sw == 7:
                            continue
                        parts.append("r%d.%s = %s;" % (f["dst"], COMP[i], {0: "t.x", 1: "t.y", 2: "t.z", 3: "t.w", 4: "0.0", 5: "1.0"}.get(sw, "0.0")))
                        written.add((f["dst"], i))
                    body.append("    { float4 t = %s; %s }" % ("float4(0, 0, 0, 0)" if point else "float4(frac(%s), frac(%s), 0.0)" % (px, lod), " ".join(parts)))
                elif f["op"] == 24 and self.c["kind"] == "ps" and os.environ.get("XB_CONV_SETLOD", "1") != "0":
                    # setTextureLOD (fetch 24): the source's x into the level-of-detail register that later fetches with use_register_lod read
                    # (Xenia: SetTextureLod). Too Human's f8b7f8b3 uses it; refused before, so its draws were skipped. XB_CONV_SETLOD=0 refuses it again
                    cx = f["src_swz"] & 3
                    note_read(f["src"], (cx,))
                    self._setlod = True
                    body.append("    xb_lod = r%d.%s;" % (f["src"], COMP[cx]))
                else:
                    raise Unsupported("fetch %s" % FETCH.get(f["op"], f["op"]))
                guarded(start, snap, f["predicated"], f["pred_cond"])
                continue
            a = alu_fields(x)
            vpred = a["vop"] in PRED_VEC
            if a["vdest_rel"] or (a["sdest_rel"] and not a["export"]):
                raise Unsupported("relative destination")
            if a["vmask"] and a["vop"] not in VEC_EXPR and a["vop"] not in KILL_VEC and not vpred and a["vop"] != MAXA_VEC:
                raise Unsupported(VEC.get(a["vop"], "vector op %d" % a["vop"]))
            if a["sop"] not in SCA_EXPR and a["sop"] not in PRED_SCA:
                raise Unsupported(SCA.get(a["sop"], "scalar op %d" % a["sop"]))
            reads = set()
            ops = [operand(a, i, self.const, reads) for i in range(3)]
            const_form = 42 <= a["sop"] <= 47
            if const_form:
                reg2 = (a["swz"][2] & 0x3C) | (a["sel"][2] << 1) | (a["sop"] & 1)
                reads.add((reg2, swz_comps(a["swz"][2])[0]))
            for reg in {r for r, _ in reads}:
                note_read(reg, [c for r, c in reads if r == reg])
            lines, tail = [], []
            if vpred:
                st, expr = pred_vec(a["vop"], sw_text(ops[0]), sw_text(ops[1]))
                if a["vclamp"]:
                    expr = "saturate(%s)" % expr
                lines += [st, "float4 vr = %s;" % expr]
                tail.append("p0 = pv;")
            elif a["vop"] == MAXA_VEC:   # a0 loads even with no lanes written
                self.uses_a0 = True
                lines.append("int na = (int)clamp(floor(%s + 0.5), -256.0, 255.0);" % sw_text(ops[0], [swz_comps(a["swz"][0])[3]]))
                tail.append("xb_a0 = na;")
                if a["vmask"]:
                    e = "max(%s, %s)" % (sw_text(ops[0]), sw_text(ops[1]))
                    lines.append("float4 vr = %s;" % ("saturate(%s)" % e if a["vclamp"] else e))
            elif a["vop"] in KILL_VEC:
                op = KILL_VEC[a["vop"]]
                lines.append("float4 vr = any(%s %s %s) ? (float4)1.0 : (float4)0.0;" % (sw_text(ops[0]), op, sw_text(ops[1])))
                if kind == "ps":
                    lines.append("if (xb_gam.z != 0u && vr.x != 0.0) discard;")
            elif a["vmask"]:
                src = sw_text(ops[0])
                if a["vop"] == 18:
                    # Keep CUBE's operands live across its branches even when fxc coalesces a repeated source swizzle.
                    lines.append("precise float4 xb_cube_src = %s;" % src)
                    src = "xb_cube_src"
                expr = VEC_EXPR[a["vop"]].format(a=src, b=sw_text(ops[1]), c=sw_text(ops[2]), mask=a["vmask"])
                if a["vclamp"]:
                    expr = "saturate(%s)" % expr
                lines.append("float4 vr = %s;" % expr)
            if a["sop"] in PRED_SCA:
                sw = swz_comps(a["swz"][2])
                lines.append(PRED_SCA[a["sop"]].format(a=sw_text(ops[2], [sw[3]])))
                if a["sclamp"]:
                    lines.append("s = saturate(s);")
                tail.append("p0 = pn;")
            elif a["sop"] != 50:
                n, expr = SCA_EXPR[a["sop"]]
                sw = swz_comps(a["swz"][2])
                # As Xenia's shader_translator.cc (ParseAluInstruction; see data/NOTICE-xenia.txt): b is the swizzle's first slot, or its third
                # when the vector op takes three sources (MULADD, the CNDs, DOT2ADD). In the constant forms a is always the constant numbered by
                # the third source (its select bit is part of the temporary's number), b the temporary from its first slot, and the absolute bit
                # for constants and the third source's negation apply to both
                first, second = ops[2], ops[2]
                if const_form:
                    if const_rel(a, 2)[0]:
                        raise Unsupported("relative constant addressing in a scalar constant form")
                    wrap = (lambda s: "abs(%s)" % s) if a["abs_const"] else (lambda s: s)
                    first, second = (wrap(self.const(a["reg"][2])), sw, ops[2][2]), (wrap("r%d" % reg2), sw, ops[2][2])
                bslot = 0 if const_form or a["vop"] not in (11, 12, 13, 14, 17) else 2
                e = expr.format(a=sw_text(first, [sw[3]]), b=sw_text(second, [sw[bslot]]))
                if a["sclamp"]:
                    e = "saturate(%s)" % e
                lines.append("float s = %s;" % e)
                if a["sop"] in KILL_SCA and kind == "ps":
                    lines.append("if (xb_gam.z != 0u && s != 0.0) discard;")
                if a["sop"] in MOVA_SCA:
                    self.uses_a0 = True
                    tail.append("xb_a0 = (int)s;")

            def target(idx):
                if a["export"]:
                    if kind == "vs":
                        if idx == 62:
                            outs.add("pos")
                            return "o.pos"
                        if idx == 63:
                            mask = a["vmask"] | a["smask"]
                            if mask & ~5:
                                raise Unsupported("vertex edge-flag export")
                            self.vertex_misc |= mask
                            return "xb_misc"
                        if 32 <= idx <= 37:   # memory export: the address eA, then the data eM0..eM4 (shader_extra.MX_FN)
                            self.uses_mx = True
                            return "xb_eA" if idx == 32 else "xb_eM%d" % (idx - 33)
                        if 0 <= idx <= 15:
                            outs.add(idx)
                            return "o.i%d" % idx
                    elif 0 <= idx <= 3:
                        outs.add(idx)
                        return "oC%d" % idx
                    elif idx == 61:   # the depth export, its x (Xenia: pixel export 61); Too Human's depth copy fc88cedc
                        outs.add("depth")
                        return "oDep"
                    raise Unsupported("export register %d" % idx)
                regs.add(idx)
                return "r%d" % idx

            # Export masks are independent of the scalar opcode, including
            # RETAIN_PREV. A lane in both masks writes one. The relative
            # bit clears unselected lanes (Xenos ALU export encoding).
            both = a["vmask"] & a["smask"] if a["export"] else 0
            zero = 15 & ~(a["vmask"] | a["smask"]) if a["export"] and a["sdest_rel"] else 0
            vmask, smask = a["vmask"] & ~both, a["smask"] & ~both
            if vmask:
                lanes = "".join(COMP[i] for i in range(4) if vmask >> i & 1)
                lines.append("%s.%s = vr.%s;" % (target(a["vdest"]), lanes, lanes))
                if not a["export"]:
                    written.update((a["vdest"], i) for i in range(4) if vmask >> i & 1)
            if smask and (a["sop"] != 50 or a["export"]):
                lanes = "".join(COMP[i] for i in range(4) if smask >> i & 1)
                scalar = "ps" if a["sop"] == 50 else "s"
                lines.append("%s.%s = %s;" % (target(a["vdest"] if a["export"] else a["sdest"]), lanes, scalar))
                if not a["export"]:
                    written.update((a["sdest"], i) for i in range(4) if smask >> i & 1)
            for mask, value in ((both, "1.0"), (zero, "0.0")):
                if mask:
                    lanes = "".join(COMP[i] for i in range(4) if mask >> i & 1)
                    lines.append("%s.%s = %s;" % (target(a["vdest"]), lanes, value))
            if a["sop"] != 50:
                lines.append("ps = s;")
            if a["export"] and kind == "vs" and 33 <= a["vdest"] <= 37 and (vmask or smask or both):
                lines.append("xb_mxw |= %du;" % (1 << (a["vdest"] - 33)))
                mx_pending = True
            if tail:
                self.uses_p0 = True
            body.append("    { %s }" % " ".join(lines + tail))
            guarded(start, snap, a["predicated"], a["pred_cond"])
        close_block()
        if loops:
            raise Unsupported("a loop start with no end")
        if mx_pending:
            body.append(shader_extra.MX_FLUSH)
        if self.vs_fetch and not self.uses_mx and 16 in samplers:
            raise Unsupported("mixed vertex fetches with the fixed vertex texture stage")
        if kind == "ps" and any(slot > 16 for slot in samplers):
            raise Unsupported("pixel texture fetch outside the bound slots")
        self.vfetch, self.samplers, self.outs = vfetch, samplers, outs
        # Only r0..r15 arrive from the vertex stage. Higher registers start at zero.
        self.n_interp_in = min(max_read_ps + 1, 16) if kind == "ps" else 0
        return body, sorted(regs)
