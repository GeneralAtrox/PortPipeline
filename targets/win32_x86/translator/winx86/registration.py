"""MSVC x86 fixed-frame SEH3 registration evidence shared by discovery and emission."""
import re
import struct

LOAD = bytes.fromhex("64a100000000")
SAVE = bytes.fromhex("64892500000000")
PROLOG = bytes.fromhex("558bec6aff68")
HELPER = bytes.fromhex("64a100000000508b442410896c24108d6c24102be05356578b45f88965e850"
                       "8b45fcc745fcffffffff8945f88d45f064a300000000c3")
ALIGNED = bytes.fromhex("538bdc515183e4f083c404558b6b04896c24048bec6aff68")
EH4_HELPER = bytes.fromhex("64ff35000000008b442410896c24108d6c24102be0535657a1")
EH4_END = bytes.fromhex("3145fc33c5508965e8ff75f88b45fcc745fcfeffffff8945f88d45f064a300000000c3")
EH4_GS_END = EH4_END[:5] + b"\x89\x45\xe4" + EH4_END[5:]
# MPX-enabled CRT helpers end with BND RET. The frame and cookie are unchanged.
EH4_ENDS = tuple(body[:-1] + ret for body in (EH4_END, EH4_GS_END) for ret in (b"\xc3", b"\xf2\xc3"))
EH4_INLINE = re.compile(rb"\x55\x8b\xec\x6a\xfe\x68....\x68....\x64\xa1....\x50\x83\xec.\x53\x56\x57\xa1"
                        rb"....\x31\x45\xf8\x33\xc5\x50\x8d\x45\xf0\x64\xa3\0\0\0\0\x89\x65\xe8", re.S)
PATTERN = re.compile(rb"(?:" + re.escape(ALIGNED) + rb"....\x68|\x55\x8b\xec\x6a[\xff\xfe]\x68....\x68|\x6a.\x68....\xe8|\x68....\x68....\xe8)", re.S)


def read(buf, base, addr):
    """Return scope push, table, handler and optional verified __SEH_prolog address."""
    o = addr - base
    if o < 0 or o + 12 > len(buf):
        return None
    if buf.startswith(b"\x8b\xff", o):
        o += 2
    if EH4_INLINE.match(buf, o) and buf[o+17:o+21] == bytes(4):
        return base+o+5, struct.unpack_from("<I", buf, o+6)[0], struct.unpack_from("<I", buf, o+11)[0], 0
    if (buf.startswith(ALIGNED, o) and buf[o+28:o+29] == b"\x68"
            and buf.startswith(LOAD+b"\x50"+SAVE, o+33)):
        return base+o+23, struct.unpack_from("<I", buf, o+24)[0], struct.unpack_from("<I", buf, o+29)[0], 0
    early = buf.startswith(LOAD, o)
    if early:
        o += len(LOAD)
    if buf.startswith(PROLOG, o) and buf[o+10:o+11] == b"\x68":
        if not buf.startswith((b"\x50"+SAVE, b"\x50\x33\xc0"+SAVE,
                               b"\x50\x8b\x45\x08"+SAVE, b"\x50\x8b\x4d\x08"+SAVE,
                               b"\x50\x8b\x55\x10"+SAVE) if early else LOAD+b"\x50"+SAVE, o+15):
            return None
        return base+o+5, struct.unpack_from("<I", buf, o+6)[0], struct.unpack_from("<I", buf, o+11)[0], 0
    if early or buf[o] not in (0x6a, 0x68):
        return None
    o += 2 if buf[o] == 0x6a else 5
    if buf[o:o+1] != b"\x68" or buf[o+5:o+6] != b"\xe8" or o+10 > len(buf):
        return None
    table, disp = struct.unpack_from("<Ixi", buf, o+1)
    helper = o+10+disp
    if helper >= 0 and buf.startswith(b"\x68", helper) and (
            buf.startswith(HELPER, helper+5) or
            buf.startswith(EH4_HELPER, helper+5) and buf.startswith(EH4_ENDS, helper+34)):
        return base+o, table, struct.unpack_from("<I", buf, helper+1)[0], base+helper


def cookie(buf, base, site, helper):
    if helper and buf.startswith(EH4_HELPER, helper-base+5):
        return struct.unpack_from("<I", buf, helper-base+30)[0]
    if not helper and EH4_INLINE.match(buf, site-base-5):
        return struct.unpack_from("<I", buf, site-base+24)[0]
    return 0


def index(buf, base, code):
    """A distinct registration terminates the preceding variable-length table,
    even when the second owner is discovered in a later wave."""
    out = {}
    for lo, hi in code:
        for match in PATTERN.finditer(buf, lo-base, hi-base):
            # PATTERN anchors on PUSH EBP, after a scheduled FS load.
            pos = match.start()
            if pos >= lo-base+len(LOAD) and buf.startswith(LOAD+PROLOG, pos-len(LOAD)):
                pos -= len(LOAD)
            result = read(buf, base, base+pos)
            if result:
                site, table, walker, helper = result
                if all(any(l <= a < h for l, h in code) for a in (walker, helper or site)):
                    start = base + pos
                    if pos >= lo-base+2 and buf.startswith(b"\x8b\xff", pos-2):
                        start -= 2
                    out[site] = table, walker, start
    return out
