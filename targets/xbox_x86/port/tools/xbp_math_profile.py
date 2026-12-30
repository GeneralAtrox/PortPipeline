"""A game's native maths profile: which of its functions the shared maths library answers (game.json "native_math").

Nearest existing: xbp_native_math.py - finds 4x4 products by shape in every function; xbp_native_lib.py - answers matched
XDK routines one x87 instruction at a time. This one binds a listed function to one whole routine (docs/MATHS_LIBRARY.md).

Optional game.json allowlist. With the plain on/check switch, use the verified catalogue:

    "native_math": {
        "mode": "on",
        "functions": {
            "0023a6b9": {
                "routine": "xbox.d3dx.mat4_mul",
                "calling_conv": "stdcall(out, m1, m2), ret 12, eax = out",
                "why": "0.81 ms a tick",
                "proof": "check build and replay: where the results are"
            }
        }
    }

mode is on (the default), check or off; --native-math overrides it. Only the listed functions change. Every entry needs
its four fields: calling_conv must be the routine's own, so whoever adds the entry has looked at the callee, and proof
says what was run ("none yet" is an honest answer). "native_math": "on" (a plain string) is the older form: every
verified SDK body and every 4x4 product the recogniser finds in any function.

A name binds nothing on trust. A whole routine is accepted only where the game's bytes are a body that routine was
written from, with the constants it assumes; a recognised stretch only where the recogniser finds one."""
import hashlib
import json
import re

import xbp_native_lib
import xbp_xdk_bodies
import xbp_xg

FIELDS = ("routine", "calling_conv", "why", "proof")
MODES = ("off", "on", "check")
STRETCH = "xbox.x87.mat4_mul"

# bodies: xbp_native_lib.body_hash of the code -> its length; code: dwords the hash masks because they look like image
# addresses (offset: value); loads: what the constants the code loads must hold (offset of the address: value).
ROUTINES = {
    **xbp_xdk_bodies.ROUTINES,
    **xbp_xg.ROUTINES,
    "xbox.d3dx.mat4_mul": {
        "symbol": "xbp_math_d3dx_mat4_mul", "shared": "port_mat4_mul",
        "calling_conv": "stdcall(out, m1, m2), ret 12, eax = out",
        "bodies": {"8dfb57c07d7978543d32f314fbec91f7cfeb4ab9ef12fa376ae7875a7af0f359":
                   {"length": 227, "code": {223: 0x000cc2c9}, "loads": {}}}},
    "xbox.d3dx.mat4_from_quat": {
        "symbol": "xbp_math_d3dx_mat4_from_quat", "shared": "port_mat4_from_quat",
        "calling_conv": "stdcall(out, quat), ret 8, eax = out",
        "bodies": {"230bae7ca09372e84a62ab90b416cd854986130265083ff86697739555b9c022":
                   {"length": 226, "code": {222: 0x0008c2c9}, "loads": {11: 0x40000000}}}},
    STRETCH: {"symbol": None, "shared": "ml_mat4_mul_pc53", "calling_conv": "inline", "bodies": {}},
}


def fail(why):
    raise SystemExit("game.json native_math: " + why)


def load(override, game_json):
    """(mode, {address: entry} or None). None: no profile, the older form."""
    value = game_json.get("native_math", "off")
    if isinstance(value, str):
        if value not in MODES:
            fail(f"{value!r} is not {', '.join(MODES)} or a profile")
        return override or value, None
    if not isinstance(value, dict) or not isinstance(value.get("functions"), dict):
        fail('a profile is {"mode": ..., "functions": {address: entry}}')
    if extra := sorted(set(value) - {"mode", "functions"}):
        fail(f"unknown key {extra[0]!r}")
    mode = value.get("mode", "on")
    if mode not in MODES:
        fail(f"mode {mode!r} is not {', '.join(MODES)}")
    functions = {}
    for name, entry in value["functions"].items():
        if not re.fullmatch("[0-9a-f]{8}", name):
            fail(f"{name!r} is not a function address (eight lower-case hex digits)")
        functions[int(name, 16)] = check_entry(name, entry)
    return override or mode, functions


def check_entry(name, entry):
    if not isinstance(entry, dict):
        fail(f"{name}: an entry holds {', '.join(FIELDS)}")
    for field in FIELDS:
        if not isinstance(entry.get(field), str) or not entry[field].strip():
            fail(f"{name}: {field} is missing or empty")
    if extra := sorted(set(entry) - set(FIELDS)):
        fail(f"{name}: unknown field {extra[0]!r}")
    routine = ROUTINES.get(entry["routine"])
    if not routine:
        fail(f"{name}: no routine is called {entry['routine']!r}; there are: {', '.join(sorted(ROUTINES))}")
    if entry["calling_conv"] != routine["calling_conv"]:
        fail(f"{name}: {entry['routine']} is {routine['calling_conv']!r}, not {entry['calling_conv']!r}")
    return entry


def is_body(routine, image, info, addr, reserved=()):
    """The game's code at addr is a body the routine was written from, constants included."""
    if "xg" in routine:
        return xbp_xg.match(routine["xg"], image, info, addr, reserved) is not None
    base, at = info["base"], addr - info["base"]

    def dword(o):
        return int.from_bytes(image[o:o + 4], "little")

    def linked(offset, size, expected):
        pos = at + offset
        target = pos + 4 + int.from_bytes(image[pos:pos+4], "little", signed=True)
        return (0 <= target <= limit - size and base + target not in reserved and
                hashlib.sha256(image[target:target+size]).hexdigest() == expected)

    # The generic learner's sliding window also masks instruction bytes in
    # larger images. Only mask the known fields, checking every masked word.
    limit = min(len(image), info["image_size"])
    for digest, body in routine["bodies"].items():
        if not 0 <= at <= limit - body["length"]:
            continue
        code = bytearray(image[at:at + body["length"]])
        if any(dword(at + o) != v for o, v in body["code"].items()):
            continue
        loads = [(dword(at + o) - base, v) for o, v in body["loads"].items()]
        if any(not 0 <= pos <= limit - 4 or dword(pos) != v for pos, v in loads):
            continue
        # Relative calls outside the fingerprint must reach the verified
        # helper. A relocated or replaced callee invalidates the whole body.
        if not all(linked(*link) for link in body.get("links", ())):
            continue
        if "ci" in routine and addr + (34 if routine["ci"] == 0xf1 else 29) in reserved:
            continue
        for offset in body["code"].keys() | body["loads"].keys():
            code[offset:offset + 4] = b"\xaa" * 4
        if hashlib.sha256(code).hexdigest() == digest:
            return True
    return False


CRT = {"xbox.crt.ftol2": (117, b"\x55\x8b\xec"), "xbox.crt.math_exit": (42, b"\x66\x8b\x04")}


def complete_crt(key, paths, a, reserved):
    length, _ = CRT[key]
    return (not any(t in paths or t in reserved for t in range(a+1, a+length)) and
            xbp_xg.complete(paths, a, length, None, 1))


def discover(wsdir, game, units, reserved):
    """Select only unique verified bodies present in the translated set."""
    if not game:
        return {}
    info = json.loads((wsdir / "image.json").read_text(encoding="utf-8"))
    image = (wsdir / "image.bin").read_bytes()
    paths = {int(s.stem, 16): s for s in units}
    available = paths.keys()
    found = dict(xbp_xg.discover(image, info, paths, reserved))
    # The CRT fast branches have no external dependencies. Require all
    # bytes, including the original error path, even without an SDK map.
    for a in sorted(available - reserved - found.keys()):
        off = a - info["base"]
        for key, (_, prefix) in CRT.items():
            if image[off:off+3] == prefix and is_body(ROUTINES[key], image, info, a, reserved):
                if complete_crt(key, paths, a, reserved):
                    found[a] = {"routine": key}
    if not (game / "lib/xdk_functions.tsv").is_file():
        return found
    for row in xbp_native_lib.rows(game / "lib/xdk_functions.tsv"):
        a = row["addr"]
        if a not in available or a in reserved or row["library"] not in xbp_native_lib.FAMILIES:
            continue
        hits = [k for k, rule in ROUTINES.items()
                if k not in CRT and any(b["length"] == row["length"] for b in rule["bodies"].values())
                and is_body(rule, image, info, a, reserved)]
        if len(hits) == 1:
            found[a] = {"routine": hits[0]}
    # This complete D3DX leaf has no public symbol in some link maps.
    # Only existing function entries qualify, never an interior byte hit.
    key = "xbox.crt.atan2f"
    for a in sorted(available - reserved - found.keys()):
        if image[a-info["base"]:a-info["base"]+2] == b"\xd9\x44" and is_body(ROUTINES[key], image, info, a):
            found[a] = {"routine": key}
    return found


def unit_text(text, addr, entry, mode, flag=None):
    """The unit with its function renamed and the wrapper that chooses between it and the routine."""
    a = f"{addr:08x}"
    text, n = re.subn(rf"^void xb_fn_{a}\(XbCpu \*c\)$", f"static void xb_tx_{a}(XbCpu *c)", text, flags=re.M)
    if n != 1 or xbp_native_lib.FUNC.search(text):
        fail(f"{a}: its unit does not hold that one function")
    rule = ROUTINES[entry["routine"]]
    symbol = rule["symbol"]
    helper = ""
    if "xg" in rule:
        symbol, helper = xbp_xg.helper(a, rule["xg"], flag)
    if symbol == "xbp_math_exit":
        helper = ("static const XbpMathRoutine xbp_math_exit = "
                  "{xbp_exit_body, xbp_exit_writes, xbp_exit_body};\n")
    if "ci" in rule:
        symbol = f"xb_ci_{a}"
        helper = ('#include "xbp_direct_call.h"\n'
                  f"static int ci_{a}(XbCpu *c) {{ return !xbp_call_slow_mask && !xbp_hook_count && "
                  f"xbp_math_ci(c, {rule['ci']}u, 0x{a}u, {flag}u); }}\n"
                  f"static const XbpMathRoutine {symbol} = {{ci_{a}, xbp_math_ci_writes, NULL}};\n")
    return (f'#include "xbp_math.h"\n{text.rstrip()}\n\n{helper}'
            f"/* {a}: answered whole by the shared maths library (xbp_math_profile.py) */\n"
            f"void xb_fn_{a}(XbCpu *c)\n{{\n"
            f'    static XbpNmStat s = {{.s = {{.addr = 0x{a}u, .name = "{entry["routine"]}"}}}};\n'
            f"    xbp_math_call(&s, c, &{symbol}, xb_tx_{a}, "
            f"{xbp_native_lib.MODES[mode]});\n}}\n")


def sources(tx_c, wsdir, functions, out, mode, reserved=()):
    """The listed whole functions' units, rewritten under out; and the units left. ([], tx_c) when none is listed."""
    whole = {a: e for a, e in (functions or {}).items() if ROUTINES[e["routine"]]["symbol"]}
    keep = set()
    if whole and mode != "off":
        info = json.loads((wsdir / "image.json").read_text(encoding="utf-8"))
        image = (wsdir / "image.bin").read_bytes()
        units = {s.stem: s for s in tx_c}
        available = {int(k, 16): path for k, path in units.items()}
        out.mkdir(parents=True, exist_ok=True)
        for addr, entry in sorted(whole.items()):
            unit = units.get(f"{addr:08x}")
            if not unit:
                fail(f"{addr:08x}: the game has no translated function there")
            if not is_body(ROUTINES[entry["routine"]], image, info, addr, reserved):
                fail(f"{addr:08x}: its code is not a body of {entry['routine']} (see ROUTINES in xbp_math_profile.py)")
            if entry["routine"] in CRT and not complete_crt(entry["routine"], available, addr, reserved):
                fail(f"{addr:08x}: incomplete CRT translation or conflicting entry")
            off = addr - info["base"] + ROUTINES[entry["routine"]].get("flag", 0)
            flag = int.from_bytes(image[off:off+4], "little")
            if kind := ROUTINES[entry["routine"]].get("xg"):
                flag = xbp_xg.match(kind, image, info, addr, reserved, available)
                if not flag:
                    fail(f"{addr:08x}: incomplete XG translation or conflicting entry")
            path, text = out / unit.name, unit_text(unit.read_text(encoding="utf-8"), addr, entry, mode, flag)
            if not path.exists() or path.read_text(encoding="utf-8") != text:
                path.write_text(text, encoding="utf-8")
            keep.add(path)
        print(f"native maths: {len(keep)} whole functions answered by the shared library: "
              + ", ".join(f"{a:08x} {e['routine']}" for a, e in sorted(whole.items())))
    names = {p.name for p in keep}
    return sorted(keep), [s for s in tx_c if s.name not in names]


def stretches(functions):
    """The functions the recogniser may touch: None for all of them (no profile)."""
    if functions is None:
        return None
    return frozenset(a for a, e in functions.items() if e["routine"] == STRETCH)
