"""Construct private descriptors and a script whose unity setting performs no writes.
Nearest existing: extract_design - validates existing descriptors but never infers callbacks.
"""
import json
from pathlib import Path

MOTION_DELTA = ("position",)
COMBAT_DELTA = ("damage", "hp", "lives", "score", "meter")
DELTA = MOTION_DELTA + COMBAT_DELTA
TITLES = {"position": "Movement", "velocity": "Speed", "score": "Reward",
          "meter": "Resource use", "hp": "Health loss", "max": "Maximum health",
          "damage": "Damage", "lives": "Lives used", "invulnerability": "Invulnerability"}
# label: (slider title, min, max, step). Combat sliders only scale the loss or the gain, never healing or spending.
COMBAT = {"damage_taken": ("Damage Taken (%)", 0, 200, 10), "hp": ("Damage Taken (%)", 0, 200, 10),
          "lives": ("Life Loss (%)", 0, 200, 100), "score_xp_currency": ("Score Multiplier (%)", 50, 200, 10),
          "damage_dealt": ("Damage Dealt (%)", 50, 200, 10)}
SCALE_I = "local function scale_i(d, p) return d < 0 and -((-d) * p // 100) or (d * p // 100) end"


def key(c):
    """The setting's name: a group's own, else its field's."""
    return c.get("slider_key") or fkey(c)


def fkey(c):
    return c["label"]+"_"+c["address"][2:]


def members(candidates):
    """Every field, in address order so that a shared base slot starts at the lowest one, with its slider key."""
    return sorted(((m, key(c)) for c in candidates for m in c.get("axes") or [c]), key=lambda t: int(t[0]["address"], 16))


def bind(event, b):
    """(slot, field offset): fields of one event share a base (within 64 KiB above it) or a pointer slot."""
    for slot, e in event["bindings"].items():
        if e["kind"] != b["kind"]:
            continue
        if b["kind"] == "pointer" and e["address"] == b["address"]:
            return int(slot), b["offset"]
        if b["kind"] == "base" and 0 <= int(b["address"], 16)-int(e["address"], 16) < 65536:
            return int(slot), int(b["address"], 16)-int(e["address"], 16)
    slot = len(event["bindings"])
    event["bindings"][str(slot)] = dict(kind=b["kind"], address=b["address"])
    return slot, b["offset"]


def field(c, **kw):
    typ = c["type"]
    width = int(typ[1])*8
    sign = typ.startswith("s")
    return dict(type=("s" if sign else "u")+str(width), min=-(1 << (width-1)) if sign else 0,
                max=(1 << (width-sign))-1, **kw)


def slider(c, k, used):
    title, low, high, step = COMBAT.get(c["label"]) or (c.get("slider_label") or TITLES[c["label"].split("_")[0]]+" (%)", 50, 200, 5)
    n = 1
    while title in used:  # two settings never share a label
        n += 1
        title = title.replace(" (%)", f" ({n}) (%)") if n == 2 else title
        if n > 2:
            title += "'"
    used.add(title)
    return dict(key=k, label=title, min=low, max=high, step=step, default=100)


def lua(m, k, ev):
    """One field's callback: scaled displacement, or only the loss or gain for a combat field; none at 100%."""
    f, old = fkey(m), "ctx.old_"+fkey(m)
    out = [f"    local p = settings.{k} or 100", "    if p ~= 100 then"]
    if m["label"] in COMBAT:
        sign = "<" if m["label"] in ("damage_taken", "hp", "lives") else ">"
        step = f"scale_i(d, p)" if m["type"] != "f4" else "d * p / 100"
        low = " v = v < 0 and 0 or v" if sign == "<" else ""
        out += [f"        local d = ctx.{f} - {old}", f"        if d {sign} 0 then", f"            local v = {old} + {step}",
                f"           {low.strip() or ''}".rstrip(), f"            ctx.{f} = v", "        end"]
        out = [ln for ln in out if ln.strip()]
    else:
        delta = "old_"+f in ev["fields"]
        base = old if delta else "0"
        expr = (f"Mod.scale_f32(ctx.{f}, p"+(f", {base}" if delta else "")+")" if m["type"] == "f4"
                else f"{base} + ((ctx.{f} - {base}) * p // 100)")
        out.append(f"        ctx.{f} = {expr}")
    return out + ["    end"]


def generate(spec, candidates):
    events, sliders, lines, used = {}, [], ["-- Percentages supplied by the launcher. Retail is always 100%.",
                                             "local settings = Balance or {}", ""], set()
    uses = []
    for c in candidates:
        if key(c) not in {s["key"] for s in sliders}:
            sliders.append(slider(c, key(c), used))
    for m, k in members(candidates):
        pc, f = m["writer"]["guest_pc"], fkey(m)
        event = events.setdefault("update_"+pc[2:], dict(phase="post", address=pc, fields={}, bindings={}))
        b = m["binding"]
        slot, offset = bind(event, b)
        delta = m["label"].startswith(DELTA)
        if len(event["bindings"]) + delta > 8:
            raise ValueError("too many fields per writer")
        event["fields"][f] = field(m, arg=slot, offset=offset, write=True)
        if delta:
            prev = len(event["bindings"])
            event["bindings"][str(prev)] = dict(kind="previous", address=b["address"], offset=b["offset"],
                                                direct=b["kind"] == "base", width=int(m["type"][1]))
            event["fields"]["old_"+f] = field(m, arg=prev)
        uses.append((event, m, k))
    if any(m["label"] in COMBAT and m["type"] != "f4" for _, m, _ in uses):
        lines.insert(2, SCALE_I)
    for name, ev in events.items():
        lines.append(f'Hooks.on("{name}", function(ctx)')
        for event, m, k in uses:
            if event is ev:
                lines += lua(m, k, ev)
        lines += ["end)", ""]
    return dict(spec, balance=sliders, events=events), "\n".join(lines)


def emit(folder, spec, candidates):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    mapping, script = generate(spec, candidates)
    (folder/"design_map.json").write_text(json.dumps(mapping, indent=2)+"\n", encoding="utf-8")
    (folder/"mod.lua").write_text(script, newline="\n", encoding="utf-8")
    return mapping, script
