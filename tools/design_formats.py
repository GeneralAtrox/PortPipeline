"""Map initialized bytes in local images to guest virtual addresses.
Nearest existing: extract_design.sections - DOL-only reader with no cartridge or PE mapping.
"""
import struct

FORMATS = {
    "dc_bin": ("little", 0x8c010000), "saturn_sh2": ("big", 0x06004000),
    "n64_rom": ("big", 0x80000400), "xbe": ("little", 0x10000),
    "xex_pe": ("big", 0x82000000), "dol": ("big", 0x80000000)
}


def spans(spec, data, integer):
    fmt = spec["format"]
    if fmt not in FORMATS or spec["endian"] != FORMATS[fmt][0]:
        raise ValueError("invalid format or endian")
    base = integer(spec.get("base", spec.get("load_address", FORMATS[fmt][1])))
    u32 = lambda off: struct.unpack_from("<I", data, off)[0]
    out = []
    if spec.get("layout") == "mapped":
        out = [(base, len(data), 0, None)]
    elif fmt == "xbe" and data.startswith(b"XBEH"):
        start = u32(0x100)
        table = u32(0x120) - start
        if table < 0 or u32(0x11c) > 4096:
            raise ValueError("invalid XBE sections")
        for i in range(u32(0x11c)):
            flags, addr, size, off, length = struct.unpack_from("<5I", data, table + i * 56)
            out.append((addr, min(length, size), off, bool(flags & 4)))
    elif fmt == "xex_pe" and data.startswith(b"MZ"):
        pe = u32(60)
        if data[pe:pe+4] != b"PE\0\0":
            raise ValueError("invalid PE header")
        count = struct.unpack_from("<H", data, pe+6)[0]
        table = pe + 24 + struct.unpack_from("<H", data, pe+20)[0]
        for i in range(count):
            p = table + i * 40
            out.append((u32(pe+52) + u32(p+12), min(u32(p+8), u32(p+16)),
                        u32(p+20), bool(u32(p+36) & 0x20000000)))
    elif fmt == "n64_rom":
        if data[:4] != b"\x80\x37\x12\x40":
            raise ValueError("use a big-endian z64 ROM")
        entry = int.from_bytes(data[8:12], "big")
        off = integer(spec.get("rom_offset", 0x1000))
        out = [(integer(spec.get("base", entry)), min(len(data)-off, 1 << 20), off, None)]
    elif fmt in ("dc_bin", "saturn_sh2") or "base" in spec or "load_address" in spec:
        if data.startswith(b"XEX2"):
            raise ValueError("supply the unpacked PE or mapped image")
        out = [(base, len(data), 0, None)]
    if not out or any(n <= 0 or a+n > 1 << 32 or o+n > len(data) for a, n, o, _ in out):
        raise ValueError("missing or truncated sections")
    return out
