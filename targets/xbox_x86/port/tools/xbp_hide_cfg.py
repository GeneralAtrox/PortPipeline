"""A title's hidden menu items (game.json "hidden_menu_items") as C data for the generated tables.c.

A title ships a menu entry the port cannot serve (a Game Demos entry that starts another image from the disc).
The kit hides it without touching the disc: after the named function returns, it walks the page's control chain and
clears the item's flag word, and the flag words of the controls that follow it in the chain (its label and bar), so the
game neither draws nor selects them. The remaining items keep their order, wrap-around and focus. The title supplies only
facts, in its own game.json:

    "hidden_menu_items": [{
      "fn": "0xa3af0", "form": "0x50", "first": "0x2c", "next": "0x40",
      "class": "0x2f1cf8", "id_off": "0x68", "id": 3, "flags_off": "0x70",
      "follow": 2, "parent": "0x14", "why": "Game Demos"
    }]

One row per page method (this in ECX). The first control is at [[this + form] + first].
Follow next until the vtable and id match. Each following child must point back to
the item at offset parent. Without the key there are no hooks.

Nearest existing: xbp_rate_cfg.py generates a separate table for the tick-rate hooks.
"""
import json


def _word(item, key):
    value = item.get(key)
    try:
        v = int(value, 0) if isinstance(value, str) else value
    except ValueError:
        v = None
    if type(v) is not int or not 0 <= v <= 0xffffffff:
        raise SystemExit(f"game.json hidden_menu_items: missing or invalid {key}")
    return v


def c_lines(gj):
    """C definitions for tables.c, including an empty table for unconfigured titles."""
    rows, methods = [], set()
    items = gj.get("hidden_menu_items", [])
    if not isinstance(items, list) or any(not isinstance(h, dict) for h in items):
        raise SystemExit("game.json hidden_menu_items must be a list of objects")
    for h in items:
        vals = [_word(h, k) for k in ("fn", "form", "first", "next", "class", "id_off", "id", "flags_off")]
        if not vals[0] or vals[0] in methods or not vals[4] or not vals[7]:
            raise SystemExit("game.json hidden_menu_items: need a unique method, class and nonzero flags_off")
        methods.add(vals[0])
        follow = _word(h, "follow") if "follow" in h else 0
        if follow > 16:  # XBP_HIDE_MAX_CHILDREN
            raise SystemExit("game.json hidden_menu_items: at most 16 children")
        vals.extend([follow, _word(h, "parent") if follow else 0])
        why = json.dumps(str(h.get("why", "")), ensure_ascii=False)
        rows.append("{" + ", ".join(f"0x{v:x}u" for v in vals) + ", " + why + "}")
    return ['#include "xbp_menu_hide.h"', "const XbpHiddenItem xbp_hidden_items[] = {" + ", ".join(rows + ["{0}"]) + "};",
            f"const u32 xbp_hidden_items_n = {len(rows)}u;", ""]
