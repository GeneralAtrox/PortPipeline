"""Fast prefixes for matched XAudio1 loops. Accept the two reviewed register allocations only."""
import re


def src(body, stereo):
    if stereo:
        count = "r9"
        fast = """r11 = xb_src_block(r10, &r3, r8, 1, v12.w, v11.w, v0.w, v13.w);
            v28 = v12; v30 = v0; v29 = v13; v27 = v11;"""
    else:
        count = "r10"
        fast = """r9 = xb_src_block(r11, &r3, r8, 0, v0.w, v13.w, NULL, NULL);
            v1 = v0; v31 = v13;"""
    base, vectors = ("r10", (31, 1, 25, 9, 10, 26)) if stereo else ("r11", (2, 3, 29, 10, 11, 30))
    regs = ", ".join(f"v{n}.w" for n in vectors)
    outer = body.index(f"do {{\n        {count} = 8ull;")
    body = body[:outer] + f"xb_src_prefix(&{base}, &r3, r8, &r5, &r6, &r7, {int(stereo)}, {regs});\n    " + body[outer:]
    start = body.index(f"{count} = 8ull;\n        do {{")
    end = body.index(";", body.index(f"}} while ((u32){count} != 0u);", start)) + 1
    return body[:start] + f"""if (!xb_vmx_mode) {{
            {fast}
            {count} = 0;
        }} else {{
            {body[start:end]}
        }}""" + body[end:]


def router(body):
    # Leave the final iteration and the entire outer loop in place. The XDK
    # writes back its gain and retires the voice after the block.
    for add in (False, True):
        lane = "v9" if add else "v8"
        at = body.index(f"{lane} = xv_vor(v0, v0);")
        start = body.rindex("do {", 0, at)
        end = body.index("} while", at)
        loop = body[at:end]
        scratch = re.search(r"r\d+ = (r1 \+ 0x[78]0ull);", loop)[1]
        count = re.search(r"(r\d+) = \1 - 1ull;", loop)[1]
        if add:
            offset = re.search(r"xv_ld\(\(u32\)\((r\d+) \+ r11\)", loop)[1]
            dest, source = "r11", f"({offset} + r11)"
            advance = "r11 += (u64)done * 16u;"
        else:
            source = re.search(r"xv_ld\(\(u32\)(r\d+) &", loop)[1]
            dest = "r3"
            advance = f"{source} += (u64)done * 16u; r3 += (u64)done * 16u;"
        insert = f"""{{ u32 done = xb_router_prefix((u32){source}, (u32){dest}, (u32)({scratch}),
                                     v0.w, v13.w, {int(add)});
            {count} -= done; {advance} }}
        """
        body = body[:start] + insert + body[start:]
    return body


KINDS = {"mix", "src_float", "reverb", "xma", "router", "src_mono", "src_stereo"}


def apply(kind, body):
    if kind == "mix":
        anchor = "do {\n        r8 = r10 - 0x30ull;"
        return body.replace(anchor, """{
        u32 groups = xb_mix_prefix((u32)arg_r3, (u32)arg_r4, v0.w, v12.w, v11.w, v10.w, v13.w);
        r10 += groups*64u; r11 += groups*64u; r9 -= groups;
    }
    """ + anchor)
    if kind == "src_float":
        for anchor, args, update in (
            ("do {\n                    r31 = r10;", "r7+r10, r10, r8, r9", "r10+=n*4u; r8+=n*1024u; r9-=n;"),
            ("do {\n                        r16 = r9;", "r9, r8, r7, r10", "r9+=n*4u; r8+=n*4u; r7+=n*1024u; r10-=n;"),
        ):
            params = ", ".join(f"(u32)({a})" for a in args.split(", "))
            body = body.replace(anchor, f"{{ u32 n=xb_float_channels({params}, v11.w); {update} }}\n" + anchor)
        return body
    if kind == "reverb":
        anchor = "r5=0x20ull;do{"
        body = body.replace(anchor, """r5=0x20ull;
{
    u32 in[] = {(u32)r10,(u32)(r28+r10),(u32)(r3+r11),(u32)(r31+r11),
                (u32)(r25+r10),(u32)(r26+r11),(u32)(r29+r11),(u32)(r30+r10),
                (u32)(r27+r10),(u32)(r4+r11),(u32)r11,(u32)r11-16u};
    u32 out[] = {(u32)r7,(u32)r6,(u32)r7+16u,(u32)r6+16u,
                 (u32)r9,(u32)r9+16u,(u32)r8+16u,(u32)r8};
    u32 n=xb_room_prefix(in,out,v12.w,v13.w,v0.w);
    r5-=n; r10+=n*32u; r11+=n*32u; r7+=n*32u; r6+=n*32u; r8+=n*32u; r9+=n*32u;
}
do{""")
        return body.replace("ppc_fmadds(", "xb_room_madd(")
    if kind == "xma":
        # Reset the channel history without bypassing locks or codec callbacks.
        body = body.replace("r8=0ull;do{r11=r8*0x58ull;", "r8=xb_xma_reset((u32)arg_r3,f31);do{r11=r8*0x58ull;")
        anchor = "ctr=6ull;do{wr32((u32)r10,0u);r10=r10+4ull;ctr=ctr-1ull;\n}while((u32)ctr!=0u);"
        return body.replace(anchor, """if (!((u32)r10 & 7u)) {
    wr64((u32)r10,0); wr64((u32)r10+8,0); wr64((u32)r10+16,0); r10+=24; ctr=0;
} else {""" + anchor + "}")
    if kind == "router":
        return router(body)
    return src(body, kind == "src_stereo")
