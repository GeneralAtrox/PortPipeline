"""A title's tick rate setting (game.json "tick_rate") as C data for the generated tables.c.

The kit has one double-tick mechanism (runtime/xbp_rate_toggle.h); a title supplies only facts, in its own game.json:

    "tick_rate": {
      "default": "double",          # "double": doubled in a play run unless the player turns it off; "original": offered, off
      "hz": 60,                     # the doubled rate in ticks a second (the title's own rate times two)
      "pokes": [{"fn": "0x370b0", "at": "arg", "arg": 4, "off": "0x13", "size": 1, "value": 0, "why": "..."}],
      "ms_carry": [{"fn": "0x1f280", "step": "0x3645f8", "total": "0x364608", "why": "..."}],
      "hold": [{"fn": "0x10a330", "word": "0x364608", "why": "..."}]
    }

- pokes: guest bytes the title's own code reads to choose its frame lock, written at the entry of fn while doubled
  ("at": "abs" an address in off, "arg" the stack argument arg plus off, "ecx" this plus off).
- ms_carry: after fn, [step] becomes the change of [total] since the last call while doubled (a whole-ms step made by
  truncation would otherwise lose the fraction every tick).
- hold: while doubled, inside fn the word reads as it stood at the last tick of the original rate's grid, so a test that
  rounds up to the next tick (a weapon's may-fire test) keeps the original cadence.
No "tick_rate": the tables are empty, the menu has no Tick rate entry and the kit does nothing at all.

Nearest existing: gen_xbox_x86.py's own game.json reads (xdk_signatures, native_lib) - one value each; this is a table
with its own schema and checks, kept out of the generator, which is at its size limit.
"""

AT = {"abs": 0, "arg": 1, "ecx": 2}


def _n(v):
    return int(v, 0) if isinstance(v, str) else int(v)


def _cstr(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def c_lines(gj):
    """C definitions for tables.c: xbp_rate_* always; the console's Tick rate option only for a title with the setting."""
    tr = gj.get("tick_rate") or {}
    if tr and tr.get("default", "double") not in ("double", "original"):
        raise SystemExit(f"game.json tick_rate.default: {tr.get('default')!r} is not 'double' or 'original'")
    hz = _n(tr.get("hz", 0)) if tr else 0
    if tr and hz not in (60, 120):
        raise SystemExit(f"game.json tick_rate.hz: {hz} (the kit doubles a 30 or 60 tick title: 60 or 120)")
    pokes = [(_n(p["fn"]), AT[p.get("at", "abs")], _n(p.get("arg", 0)), _n(p.get("off", 0)), _n(p.get("size", 1)),
              _n(p.get("value", 0)), p.get("why", "")) for p in tr.get("pokes", [])]
    carry = [(_n(p["fn"]), _n(p["step"]), _n(p["total"]), p.get("why", "")) for p in tr.get("ms_carry", [])]
    hold = [(_n(p["fn"]), _n(p["word"]), 0, p.get("why", "")) for p in tr.get("hold", [])]
    if any(s not in (1, 4) for *_, s, _v, _w in pokes):
        raise SystemExit("game.json tick_rate.pokes: size is 1 or 4")
    out = ['#include "xbp_rate.h"', f"const u32 xbp_rate_hz = {hz}u, xbp_rate_default = {int(tr.get('default', 'double') == 'double') if tr else 0}u;"]
    rows = [f"{{0x{f:08x}u, {a}u, {g}u, 0x{o:x}u, {s}u, 0x{v:x}u, {_cstr(w)}}}" for f, a, g, o, s, v, w in pokes]
    out += ["const XbpRatePoke xbp_rate_pokes[] = {" + ", ".join(rows + ["{0}"]) + "};", f"const u32 xbp_rate_pokes_n = {len(rows)}u;"]
    for name, tab in (("carry", carry), ("holds", hold)):
        rows = [f"{{0x{f:08x}u, 0x{a:08x}u, 0x{b:08x}u, {_cstr(w)}}}" for f, a, b, w in tab]
        out += [f"const XbpRateWord xbp_rate_{name}[] = {{" + ", ".join(rows + ["{0}"]) + "};",
                f"const u32 xbp_rate_{name}_n = {len(rows)}u;"]
    # the base's options table (console.h): Display > GPU vertex path (live, saved) for every title; Game > Tick rate (saved,
    # applied at the next pad read, recorded) for a title with the setting
    out += ['#include "console.h"',
            'static const PortOption k_kit_options[] = {',
            '    {"gpu-vertex", "Display", "&GPU vertex path (faster; C switches it live)", PORT_MENU_CHECK, 0, 0, 0u, '
            'XBOX_GPU_VERTEX_DEFAULT, 0u, 0u, 0},']
    if tr:
        out += ['    {"tick-rate", "Game", "&Tick rate (%u or %u a second, F7)", PORT_MENU_CHOICE, k_rate_choices, k_rate_values, 2u, %du, 0u, '
                'PORT_OPTION_NOTE | PORT_OPTION_AT_ONCE, 0},' % (hz // 2, hz, int(tr.get("default", "double") == "double"))]
        out.insert(-2 - 1, 'static const char *const k_rate_choices[2] = {"&Original", "&Double"}, *const k_rate_values[2] = {"original", "double"};')
    out += ["};", f"const PortOptions port_console_options = {{k_kit_options, {2 if tr else 1}u}};"]
    return out + [""]
