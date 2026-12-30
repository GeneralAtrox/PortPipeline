"""32-bit VEX decode. Accept only implemented opcode, pp, L and operand forms.
EVEX is limited to two unmasked VL128 register conversions.
"""
import struct

BINARY = {(1, 1, 0xef): "vpxor", (1, 0, 0x57): "vxorps", (1, 1, 0x74): "vpcmpeqb",
          (1, 1, 0x75): "vpcmpeqw", (2, 1, 0): "vpshufb"}
EVEX = {b"\xf1\xfe\x08\xe6": "vcvtqq2pd", b"\xf1\x7d\x08\x7a": "vcvttps2qq"}


def decode(buf, pos, addr):
    from .decode import Insn, Undecodable, _modrm
    ins = Insn()
    ins.addr, ins.mn, ins.rep, ins.table, ins.fx = addr, None, None, None, None
    ins.addr16 = ins.lock = ins.inline = ins.stop = False
    lead, p = buf[pos], pos+1
    evex = lead == 0x62
    if evex:
        mn = EVEX.get(bytes(buf[p:p+4]))
        if not mn:
            raise Undecodable("unsupported EVEX")
        p += 4
        size, key, src, w = 128, None, 0, 0
    else:
        page = 1
        if lead == 0xc4:
            page = buf[p] & 31
            p += 1
        b, opcode = buf[p], buf[p+1]
        p += 2
        key = page, b & 3, opcode
        src, w = (~b >> 3) & 15, b >> 7 if lead == 0xc4 else 0
        size = 256 if b & 4 else 128
        mn = BINARY.get(key)
        if src > 7 or (src and not mn and key not in ((3, 1, 0x18), (3, 1, 0x22))):
            raise Undecodable("invalid VEX.vvvv")
    if key == (1, 0, 0x77) and size == 128:
        mn, ops = "vzeroupper", ()
    else:
        try:
            p, reg, rm, _ = _modrm(buf, p, False)
        except struct.error as e:
            raise Undecodable("truncated VEX address") from e
        mem = rm[0] == "m"
        d, a = ("x", reg, size), ("x", src, size)
        b = rm+(size,) if mem else ("x", rm[1], size)
        if evex and not mem:
            ops = d, b
        elif key in BINARY:
            ops = d, a, b
        elif key in ((1, 2, 0x6f), (1, 2, 0x7f)):
            mn, ops = "vmovdqu", (d, b) if opcode == 0x6f else (b, d)
        elif key == (1, 1, 0xe7) and mem:
            mn, ops = "vmovntdq", (b, d)
        elif key in ((1, 1, 0x6e), (1, 1, 0x7e)) and size == 128 and not w:
            mn, ops = "vmovd", (d, rm+(32,)) if opcode == 0x6e else (rm+(32,), d)
        elif key == (1, 1, 0xd7) and not mem:
            mn, ops = "vpmovmskb", (("r", reg, 32), b)
        elif key == (2, 1, 0x18) and not w:
            mn, ops = "vbroadcastss", (d, rm+(32,) if mem else ("x", rm[1], 128))
        elif key == (3, 1, 0x18) and size == 256 and not w:
            mn = "vinsertf128"
            ops = d, a, b[:-1]+(128,), ("i", buf[p], 8)
            p += 1
        elif key in ((3, 1, 0x16), (3, 1, 0x22)) and size == 128 and not w:
            imm = ("i", buf[p], 8)
            p += 1
            if opcode == 0x16:
                mn, ops = "vpextrd", (rm+(32,), d, imm)
            else:
                mn, ops = "vpinsrd", (d, a, rm+(32,), imm)
        else:
            raise Undecodable("unsupported VEX form")
    if p > len(buf):
        raise Undecodable("truncated VEX")
    ins.size, ins.ops, ins.why = p-pos, ops, "avx " + mn
    return ins
