"""Construct private descriptors and a script whose unity setting performs no writes.
Nearest existing: extract_design - validates existing descriptors but never infers callbacks.
"""
import json
from pathlib import Path

DELTA = ("position", "damage", "score", "meter", "lives", "hp")
TITLES = {"position": "Movement", "velocity": "Speed", "score": "Reward",
          "meter": "Resource use", "hp": "Health loss", "max": "Maximum health",
          "damage": "Damage", "lives": "Lives used", "invulnerability": "Invulnerability"}


def key(c):
    return c["label"]+"_"+c["address"][2:]


def field(c, **kw):
    typ = c["type"]
    width = int(typ[1])*8
    sign = typ.startswith("s")
    return dict(type=("s" if sign else "u")+str(width), min=-(1 << (width-1)) if sign else 0,
                max=(1 << (width-sign))-1, **kw)


def generate(spec, candidates):
    events, sliders, lines = {}, [], ["-- Percentages supplied by the launcher. Retail is always 100%.",
                                       "local settings = Balance or {}", ""]
    for c in candidates:
        pc, k = c["writer"]["guest_pc"], key(c)
        hook = "update_"+pc[2:]
        event = events.setdefault(hook, dict(phase="post", address=pc, fields={}, bindings={}))
        slot = len(event["bindings"])
        delta = c["label"].startswith(DELTA)
        if slot + 1 + delta > 8:
            raise ValueError("too many fields per writer")
        b = c["binding"]
        event["bindings"][str(slot)] = dict(kind=b["kind"], address=b["address"])
        event["fields"][k] = field(c, arg=slot, offset=b["offset"], write=True)
        if delta:
            event["bindings"][str(slot+1)] = dict(kind="previous", address=b["address"], offset=b["offset"],
                                                  direct=b["kind"] == "base", width=int(c["type"][1]))
            event["fields"]["old_"+k] = field(c, arg=slot+1)
        sliders.append(dict(key=k, label=TITLES[c["label"].split("_")[0]]+" (%)", min=50, max=200, step=5, default=100))
    for name, ev in events.items():
        lines.append(f'Hooks.on("{name}", function(ctx)')
        for c in candidates:
            k = key(c)
            if k not in ev["fields"]:
                continue
            lines += [f"    local p = settings.{k} or 100", "    if p ~= 100 then"]
            delta = "old_"+k in ev["fields"]
            old = f"ctx.old_{k}" if delta else "0"
            if c["type"] == "f4":
                expr = f"Mod.scale_f32(ctx.{k}, p"+(f", {old}" if delta else "")+")"
            else:
                expr = f"{old} + ((ctx.{k} - {old}) * p // 100)"
            lines += [f"        ctx.{k} = {expr}", "    end"]
        lines += ["end)", ""]
    return dict(spec, balance=sliders, events=events), "\n".join(lines)


def emit(folder, spec, candidates):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    mapping, script = generate(spec, candidates)
    (folder/"design_map.json").write_text(json.dumps(mapping, indent=2)+"\n", encoding="utf-8")
    (folder/"mod.lua").write_text(script, newline="\n", encoding="utf-8")
    return mapping, script
