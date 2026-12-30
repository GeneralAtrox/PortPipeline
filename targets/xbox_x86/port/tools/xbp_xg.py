"""Whole XG maths bodies shared by XGRAPHC and D3DX8. No symbols or addresses are trusted.

The XDK 4361/4627/5344/5849 xgmath.obj bodies agree at these entries.
Only COFF DIR32 and REL32 fields are masked. Check every constant and recursively
verify every callee, including the two distinct vector division implementations.
"""
import hashlib

# length, SHA-256 with relocation bytes set to aa, loads, calls (allowed bodies)
BODIES = {
    "rotx": (122, "9808def0eb4f60435326f7c87e8b91f5f4c9ad93a4c53269f85d709e181fec07", {}, {}),
    "roty": (123, "9dc7353347bd5d82e8ca57d0fcf8e4f6e08e73f2b0a7c61ccf0f51d503416ab8", {}, {}),
    "rotz": (124, "f8ecc9f5caf20f6894abdd4b398cb81be7503013b66365040ba808b61dfb5e52", {}, {}),
    "transpose": (75, "350095b0ec1e94736abf655b3ff45926ced224470adc68c3abeda901db19a43d", {}, {}),
    "inverse": (909, "e939bd9adcb32587070fc4bf1e223c56784e85f2dd46019d52d5af16ff7d31a6",
                {}, {756: ("finite",)}),
    "finite": (21, "9add724ed7f5f9721025cf171315be5021f305b27ef39fa3bba3d763cfc8bc47", {}, {}),
    "multiply": (254, "7395a3806b15970418bf5c9a447b4d5714a6ea92f5af4371b1c72825fb51118e", {}, {}),
    "epsilon": (48, "57d7b611545e55fbc5e5c0d932e7e5922c43bd008e172e5d7c2a6500736c7908",
                {10: ("low", 0xb727c5ac), 25: ("high", 0x3727c5ac)}, {}),
    "coord": (126, "0e03cff3e56b01b870145a9112cbc0391cc6668df657c4fb8528c514d955faf5",
              {}, {96: ("epsilon",), 115: ("scale", "scale_local")}),
    "scale": (31, "823c0e5e7ad63013568242915ecbe8da92caf447aa8361c6b055010ada995c52", {}, {}),
    "scale_local": (73, "72a788b9a6cda63d3a9324ddc77732fc7bf2d10174004b0b572a2303c97978d0",
                    {11: ("one", 0x3f800000)}, {}),
    "normalize": (123, "c3fbbb33269f13821bc7355d562a16bc2f8d500a83898492b30ca84480e6cf2d",
                  {62: ("tiny", 0x2edbe6fe)}, {13: ("length",), 35: ("epsilon",), 89: ("divide", "divide_local")}),
    "length": (50, "279d22e2282a452657e36a550546e7f19e3fde3109238675da0468c6ea32ff51", {}, {}),
    "divide": (40, "e82728a83da6cbf07a4e5f1ade5d2ca132c72db93810201bec47201c16d080fe", {}, {}),
    "divide_local": (76, "fd82246aee5da26adc9e083d1fd645983e2fd9c5370a7ced359b12b1727f1769",
                     {11: ("one", 0x3f800000)}, {63: ("ctor",)}),
    "ctor": (25, "5a1c1e642ccbb451e77be74e8557ff13af0d6b3be6316903fc3bee7fd5e687f5", {}, {}),
}

SPECS = {
    "ctor": ("D3DXVECTOR3", "thiscall(x, y, z), ret 12, eax = this"),
    **{"rot" + axis: ("D3DXMatrixRotation" + axis.upper(), "stdcall(out, angle), ret 8, eax = out")
       for axis in "xyz"},
    "transpose": ("XGMatrixTranspose", "stdcall(out, matrix), ret 8, eax = out"),
    "inverse": ("XGMatrixInverse", "stdcall(out, det, matrix), ret 12, eax = out or null"),
    "multiply": ("XGMatrixMultiply", "stdcall(out, a, b), ret 12, eax = out"),
    "epsilon": ("WithinEpsilon", "stdcall(a, b), ret 8, eax = bool"),
    "normalize": ("XGVec3Normalize", "stdcall(out, vec3), ret 8, eax = out"),
    "coord": ("XGVec3TransformCoord", "stdcall(out, vec3, matrix), ret 12, eax = out"),
}
ROUTINES = {"xbox.xg." + k: dict(xg=k, symbol="xbp_xg_run", shared=name, calling_conv=conv, bodies={})
            for k, (name, conv) in SPECS.items()}


def complete(units, a, length, split, ret_size):
    """A rejected interior start can still truncate a caller's translation.
    Check the final return in the actual unit, even if the catalogue is stale."""
    text = units[a].read_text(encoding="utf-8")
    marker = "falls into the next function"
    if split:
        if marker not in text or f"0x{split:x}u" not in text:
            return False
        text = units[split].read_text(encoding="utf-8")
    return marker not in text and f"/* {a + length - ret_size:08x} ret */" in text


def match(kind, image, info, addr, reserved=(), available=None):
    base, size = info["base"], min(len(image), info["image_size"])

    def verify(key, a):
        n, digest, loads, calls = BODIES[key]
        p = a - base
        if not 0 <= p <= size - n or a in reserved or (available is not None and a not in available):
            return None
        code = bytearray(image[p:p+n])
        fields = {o: int.from_bytes(code[o:o+4], "little") for o in loads.keys() | calls.keys()}
        for o in fields:
            code[o:o+4] = b"\xaa" * 4
        if hashlib.sha256(code).hexdigest() != digest:
            return None
        result = {key: a}
        if any(a < t < a+n for t in reserved):
            return None
        if available is not None:
            inside = [t for t in range(a+1, a+n) if t in available]
            if key == "ctor" and inside == [a+8]:
                result["tail"] = a+8
            elif inside:
                return None
            if isinstance(available, dict) and not complete(available, a, n, result.get("tail"),
                                                            1 if key == "finite" else 3):
                return None
        for o, (name, value) in loads.items():
            q = fields[o] - base
            if not 0 <= q <= size - 4 or image[q:q+4] != value.to_bytes(4, "little"):
                return None
            result[name] = fields[o]
        for o, variants in calls.items():
            target = (a + o + 4 + fields[o]) & 0xffffffff
            hits = [v for sub in variants if (v := verify(sub, target))]
            if len(hits) != 1:
                return None
            result.update(hits[0])
        return result

    return verify(kind, addr)


def discover(image, info, available, reserved):
    # Prefix is only an index. The full body and its dependency tree decide.
    prefixes = {b"\x55\x8b\xec": ("inverse", "coord", "normalize", "rotx", "roty", "rotz"),
                b"\x8b\xc1\x8b": ("ctor",), b"\x8b\x44\x24": ("multiply",),
                b"\x8b\x4c\x24": ("transpose",), b"\xd9\x44\x24": ("epsilon",)}
    for a in sorted(set(available).difference(reserved)):
        p = a - info["base"]
        kinds = prefixes.get(image[p:p+3], ())
        hits = [k for k in kinds if match(k, image, info, a, reserved, available)]
        if len(hits) == 1:
            yield a, {"routine": "xbox.xg." + hits[0]}


def helper(a, kind, values):
    keys = ("low", "high", "tiny", "one", "length", "epsilon", "scale", "scale_local",
            "divide", "divide_local", "ctor", "tail", "finite")
    data = ", ".join(f"0x{values.get(k, 0):x}u" for k in keys)
    name = f"xg_{a}"
    return name, (f'#include "xbp_xg.h"\n'
                  f'static XbpXgCalls {name}_calls;\n'
                  f'static const XbpXg {name}_cfg = {{XG_{kind.upper()}, 0x{a}u, {data}, &{name}_calls}};\n'
                  f'static int {name}_run(XbCpu *c) {{ return xbp_xg_run(c, &{name}_cfg, 1); }}\n'
                  f'static int {name}_check(XbCpu *c) {{ return xbp_xg_run(c, &{name}_cfg, 0); }}\n'
                  f'static const XbpMathRoutine {name} = '
                  f'{{{name}_run, xbp_xg_{kind}_writes, {name}_check}};\n')
