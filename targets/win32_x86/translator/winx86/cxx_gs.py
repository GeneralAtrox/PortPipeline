"""Fixed EBP EH3 registrations with VC8+ security cookies.

The stub receives the registration node at [esp+8]. Its checks must use
exactly the cookie locations written by the prologue and the same global.
"""
import re
import struct

INLINE = re.compile(
    rb"\x55(?:\x8b\xec|\x8d(?:\x6c\x24(?P<bp8>.)\x83\xec(?P<sub8>.)|"
    rb"\xac\x24(?P<bp32>....)(?:\x81\xec(?P<sub32>....)|\xb8(?P<probe>....)\xe8....)))"
    rb"\x6a\xff\x68(?P<stub>....)\x64\xa1\0\0\0\0\x50(?:\x83\xec(?P<n8>.)|\x81\xec(?P<n32>....))"
    rb"(?:\x53\x56\x57\xa1(?P<eh>....)\x33\xc5|\xa1(?P<gs>....)\x33\xc5"
    rb"\x89(?:\x45(?P<slot8>.)|\x85(?P<slot32>....))\x53\x56\x57)"
    rb"\x50\x8d\x45\xf4\x64\xa3\0\0\0\0\x89\x65\xf0", re.S)
HELPER = re.compile(
    rb"\x50\x64\xff\x35\0\0\0\0\x8d\x44\x24\x0c\x2b\x64\x24\x0c\x53\x56\x57\x89\x28\x8b\xe8"
    rb"\xa1(....)\x33\xc5\x50\x89\x65\xf0\xff\x75\xfc\xc7\x45\xfc\xff\xff\xff\xff"
    rb"\x8d\x45\xf4\x64\xa3\0\0\0\0\xc3", re.S)
CHECK = re.compile(rb"\x8b(?:\x4a(.)|\x8a(....))\x33\xc8\xe8(....)", re.S)
HEAD = bytes.fromhex("8b5424088d420c")
PROBE = bytes.fromhex("518d4c24042bc81bc0f7d023c88bc42500f0ffff")


def signed(b):
    return int.from_bytes(b, "little", signed=True)


def frame(t, o):
    b = t.buf
    if b[o:o+1] == b"\x6a" and b[o+2:o+3] == b"\xb8" and b[o+7:o+8] == b"\xe8" and o+12 <= len(b):
        helper = o+12+signed(b[o+8:o+12])
        if not t.is_code(t.base+helper) or not (m := HELPER.match(b, helper)):
            return
        stub, cookie, size = t.u32(t.base+o+3), int.from_bytes(m[1], "little"), b[o+1]
        if size >= 128:
            return
        offsets = [-16-size]
    elif m := INLINE.match(b, o):
        bias = m["bp8"] or m["bp32"]
        if bias and signed(bias) != -signed(m["sub8"] or m["sub32"] or m["probe"]):
            return
        if m["probe"]:
            probe = o+18+signed(b[o+14:o+18])
            if not t.is_code(t.base+probe) or not b.startswith(PROBE, probe):
                return
        stub = int.from_bytes(m["stub"], "little")
        cookie = int.from_bytes(m["eh"] or m["gs"], "little")
        size = signed(m["n8"] or m["n32"])
        offsets = [-16-size]
        if m["gs"]:
            offsets.append(12+signed(m["slot8"] or m["slot32"]))
    else:
        return
    if size < 4 or size & 3 or not t.span(cookie, 4) or not t.is_code(stub):
        return
    p = stub-t.base
    if not b.startswith(HEAD, p):
        return
    p += len(HEAD)
    for disp in offsets:
        check = CHECK.match(b, p)
        if not check or signed(check[1] or check[2]) != disp or not disp or disp & 3:
            return
        p = check.end()
        target = p+signed(check[3])
        if (not t.is_code(t.base+target) or not b.startswith(b"\x3b\x0d"+struct.pack("<I", cookie), target)
                or not b.startswith((b"\x75\x02\xf3\xc3", b"\xf2\x75\x02\xf2\xc3"), target+6)):
            return
    return stub, t.base+p, cookie, [x & 0xffffffff for x in offsets]
