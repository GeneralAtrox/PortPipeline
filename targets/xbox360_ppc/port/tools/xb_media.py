"""Specialise the reviewed xmedia blocks. Keep guest context and call sequencing."""
import re


def pack_args(body):
    pattern = r"\s*".join(
        rf"a\.s\[{i}\]\s*=\s*rd64\(\(u32\)\(r1\s*\+\s*0x{80+8*i:x}ull\)\);"
        for i in range(8))
    return re.sub(pattern, "xb_stack_args(a.s, (u32)r1);", body)


def apply(kind, body):
    if kind in ("wmv_decode", "wmv_bitstream"):
        for ptr, count, carry in (("r30", "r29", "r28"), ("r31", "r30", "r29")):
            block = (f"r11=rd64((u32){ptr});r10=(u64)rd32((u32)({ptr}+8ull))-{count};"
                     f"wr32((u32)({ptr}+8ull),(u32)r10);r8=ppc_sld(r11,{count}&0xffffffffull);"
                     f"r9=ppc_srd(r11,(0x40ull-{count})&0xffffffffull);"
                     f"{count}=(u64)(u32)r9+{carry};wr64((u32){ptr},r8);")
            pattern = re.escape(block).replace(";", r";\s*")
            body = re.sub(pattern, f"{count}=xb_read_bits((u32){ptr},{count},{carry},&r11,&r10,&r8,&r9);\n", body)
    elif kind == "wmv_motion":
        first = body.index("do {\n        if ((s32)r5 < 2)")
        last = body.index("} while (0);", first) + len("} while (0);")
        body = body[:first] + "xb_motion_vector((u32)r1, (s32)r5);" + body[last:]
    elif kind == "wmv_check":
        first = body.index("r8 = 0ull;\n    r10 = r31 + 8ull;")
        flag = re.search(r"wr32\((0x\w+u), \(u32\)r8\);", body[first:])[1]
        body = body[:first] + f"xb_check_rows((u32)r31, (u32)r1+0x470u, {flag});\n    return 0ull;\n}}"
    elif kind == "wmv_bidir":
        args = ", ".join(f"(u32)arg_r{i}" for i in range(3, 9))
        body = body.replace("{\n", "{\n    if (!xb_vmx_mode) { xb_bidir(" + args + "); return; }\n", 1)
    elif kind == "wmv_bias":
        body = body.replace("{\n", """{
    if (!xb_vmx_mode) { xb_bias((u32)arg_r3, (u32)arg_r4); return; }
""", 1)
    elif kind == "wmv_residual":
        anchor = "r10 = (u64)((u32)arg_r5 << 1u) + arg_r4;"
        body = body.replace(anchor, """if (!xb_vmx_mode) {
        xb_residual((u32)arg_r3, (u32)arg_r4, (u32)arg_r5, sp0);
        return;
    }
    """ + anchor)
    elif kind == "wmv_scale":
        body = re.sub(r"r5 = \(u64\)\(\(s32\)\(ppc_mullw\(ppc_mullw\(\(u64\)\(s16\)rd16[^\n]*\n"
                      r"(?:[^\n]*\n){3}\s*wr16\(\(u32\)\(r7 - 2ull\), [^\n]+",
                      "xb_scale_five((u32)r11, (u32)r7, (u32)r9 * (u32)r10, &r5, &r4, &r27, &r26);", body)
    elif kind == "wmv_coeff":
        anchor = "do{r10=(u64)rd16((u32)r11);\nr7=r7-1ull;"
        body = body.replace(anchor, """xb_coefficients(&r11,&r8,&r6,&r7,(u32)r3,(u32)r30,(u32)r4,(u32)r5,(u32)r29);
""" + anchor)
    for op in ("sld", "srd", "slw", "mullw"):
        body = body.replace(f"ppc_{op}(", f"xb_{op}(")
    return pack_args(body)
