"""A game's native maths profile: which of its functions the shared maths library answers (game.json "native_math").

Nearest existing: xbp_native_math.py - finds 4x4 products by shape in every function; xbp_native_lib.py - answers matched
XDK routines one x87 instruction at a time. This one binds a listed function to one whole routine (docs/MATHS_LIBRARY.md).

game.json, all of it opt-in, a game without the key builds exactly as before:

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
4x4 product the recogniser finds in any function.

A name binds nothing on trust. A whole routine is accepted only where the game's bytes are a body that routine was
written from, with the constants it assumes; a recognised stretch only where the recogniser finds one."""
import json
import re

import xbp_native_lib

FIELDS = ("routine", "calling_conv", "why", "proof")
MODES = ("off", "on", "check")
STRETCH = "xbox.x87.mat4_mul"

# bodies: xbp_native_lib.body_hash of the code -> its length; code: dwords the hash masks because they look like image
# addresses (offset: value); loads: what the constants the code loads must hold (offset of the address: value).
ROUTINES = {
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


def is_body(routine, image, info, addr):
    """The game's code at addr is a body the routine was written from, constants included."""
    base, at = info["base"], addr - info["base"]

    def dword(o):
        return int.from_bytes(image[o:o + 4], "little")

    if not 0 <= at < len(image):
        return False
    for digest, body in routine["bodies"].items():
        if (xbp_native_lib.body_hash(image, info, addr, body["length"]) == digest
                and all(dword(at + o) == v for o, v in body["code"].items())
                and all(dword(dword(at + o) - base) == v for o, v in body["loads"].items())):
            return True
    return False


def unit_text(text, addr, entry, mode):
    """The unit with its function renamed and the wrapper that chooses between it and the routine."""
    a = f"{addr:08x}"
    text, n = re.subn(rf"^void xb_fn_{a}\(XbCpu \*c\)$", f"static void xb_tx_{a}(XbCpu *c)", text, flags=re.M)
    if n != 1 or xbp_native_lib.FUNC.search(text):
        fail(f"{a}: its unit does not hold that one function")
    return (f'#include "xbp_math.h"\n{text.rstrip()}\n\n'
            f"/* {a}: answered whole by the shared maths library (xbp_math_profile.py) */\n"
            f"void xb_fn_{a}(XbCpu *c)\n{{\n"
            f'    static XbpNmStat s = {{{{0x{a}u, 0, "{entry["routine"]}"}}}};\n'
            f"    xbp_math_call(&s, c, &{ROUTINES[entry['routine']]['symbol']}, xb_tx_{a}, "
            f"{xbp_native_lib.MODES[mode]});\n}}\n")


def sources(tx_c, wsdir, functions, out, mode):
    """The listed whole functions' units, rewritten under out; and the units left. ([], tx_c) when none is listed."""
    whole = {a: e for a, e in (functions or {}).items() if ROUTINES[e["routine"]]["symbol"]}
    keep = set()
    if whole and mode != "off":
        info = json.loads((wsdir / "image.json").read_text(encoding="utf-8"))
        image = (wsdir / "image.bin").read_bytes()
        units = {s.stem: s for s in tx_c}
        out.mkdir(parents=True, exist_ok=True)
        for addr, entry in sorted(whole.items()):
            unit = units.get(f"{addr:08x}")
            if not unit:
                fail(f"{addr:08x}: the game has no translated function there")
            if not is_body(ROUTINES[entry["routine"]], image, info, addr):
                fail(f"{addr:08x}: its code is not a body of {entry['routine']} (see ROUTINES in xbp_math_profile.py)")
            path, text = out / unit.name, unit_text(unit.read_text(encoding="utf-8"), addr, entry, mode)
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
