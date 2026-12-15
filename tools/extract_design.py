"""Decode a reviewed design map and a local binary, DOL or ISO into mods/reference/design_vanilla.lua.

Nearest existing: targets/gamecube_ppc/tools/gc_disc.py - inventories disc files without decoding design fields.
The same validation emits private C descriptors for the port build. Only those descriptors can name guest memory.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

RESERVED = set("and break do else elseif end false for function goto if in local nil not or repeat return then true until while".split())


def integer(value, low=0, high=0xffffffff):
    if isinstance(value, str):
        value = int(value, 0)
    if type(value) is not int or not low <= value <= high:
        raise ValueError(f"out of range: {value!r}")
    return value


def name(value):
    if not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]{0,47}", value) or value in RESERVED:
        raise ValueError(f"invalid name: {value}")
    return value


def bounds(field):
    kind = field["type"]
    if kind not in ("u8", "u16", "u32", "s8", "s16", "s32"):
        raise ValueError(f"unsupported type: {kind}")
    bits = int(kind[1:])
    signed = kind[0] == "s"
    limit = 1 << (bits - signed)
    lo = integer(field["min"], -limit if signed else 0, limit - 1)
    hi = integer(field["max"], lo, limit - 1)
    return bits // 8, signed, lo, hi


def sections(spec, binary):
    """Read only initialized DOL sections, never BSS or file padding as table bytes."""
    order = spec["endian"]
    if order not in ("little", "big"):
        raise ValueError("bad endian")
    with binary.open("rb") as stream:
        if spec["format"] == "flat":
            data = stream.read()
            spans = [(integer(spec["base"]), len(data), 0, False)]
        elif spec["format"] == "dol" and order == "big":
            base = 0
            if stream.read(0x20)[0x1c:] == b"\xc2\x33\x9f\x3d":
                stream.seek(0x420)
                base = int.from_bytes(stream.read(4), "big")
            stream.seek(base)
            h = struct.unpack(">54I", stream.read(216))
            spans = [(h[i+18], h[i+36], h[i], i < 7) for i in range(18) if h[i+36]]
            size = max(offset + length for _, length, offset, _ in spans)
            if size > 64 << 20 or any(offset < 256 for _, _, offset, _ in spans):
                raise ValueError("invalid DOL extents")
            stream.seek(base)
            data = stream.read(size)
            if len(data) != size:
                raise ValueError("truncated DOL")
        else:
            if __package__:
                from . import design_formats
            else:
                import design_formats
            data = stream.read()
            spans = design_formats.spans(spec, data, integer)
    if "sha256" in spec and hashlib.sha256(data).hexdigest() != spec["sha256"]:
        raise ValueError("wrong binary revision")
    return data, spans


def location(spans, addr, width, code=False):
    offsets = [off + addr - start for start, size, off, executable in spans
               if start <= addr and addr + width <= start + size and (executable is None or executable == code)]
    if len(offsets) != 1:
        raise ValueError(f"unmapped or ambiguous address: {addr:#x}")
    return offsets[0]


def comment(field):
    text = field.get("comment", "")
    if not text.isprintable() and text:
        raise ValueError("invalid comment")
    return f"{field['type']} clamped {field['min']}..{field['max']}  {text}".rstrip()


def generate(spec, binary):
    data, spans = sections(spec, binary)
    order = spec["endian"]
    lua = ["-- Extracted from your local image. Copy individual assignments to mod.lua.",
           "-- Array indices start at 1. Event callbacks receive a copy of the named fields."]
    patches, events, params = [], [], []
    used, functions = set(), set()
    for group, table in spec.get("tables", {}).items():
        name(group)
        base = integer(table["address"])
        count = integer(table.get("count", 1), 1, 1024)
        stride = integer(table.get("stride", 0), int(count > 1))
        for key, field in table["fields"].items():
            width, signed, lo, hi = bounds(field)
            addr = base + integer(field["offset"])
            values = []
            for i in range(count):
                at = integer(addr + i * stride)
                offset = location(spans, at, width)
                cells = set(range(at, at + width))
                if cells & used or len(patches) >= 1024:
                    raise ValueError("overlapping or excessive table fields")
                used |= cells
                value = int.from_bytes(data[offset:offset+width], order, signed=signed)
                integer(value, lo, hi)
                values.append(str(value))
                patches.append(f'    {{"{group}", "{name(key)}", {at}u, {i}, {count}, '
                               f'{width}, {int(signed)}, {lo}, {hi}, {value}}},')
            literal = values[0] if count == 1 else "{" + ", ".join(values) + "}"
            lua.append(f"Design.{group}.{key} = {literal}  -- {comment(field)}")
    for index, (event, hook) in enumerate(spec.get("events", {}).items()):
        address = integer(hook["address"])
        if spec["format"] == "n64_rom":
            # Overlays can execute anywhere in RDRAM. They have no stable ROM offset.
            if address & 3 or not 0x80000000 <= address < 0x80800000:
                raise ValueError("invalid N64 hook address")
        else:
            location(spans, address, 1 if spec["format"] == "xbe" else 4, spec["format"] != "flat")
        phase = hook["phase"]
        if phase not in ("pre", "post", "around") or address in functions or index >= 64:
            raise ValueError("invalid phase, duplicate or excessive hook")
        functions.add(address)
        fields = hook["fields"]
        if not 1 <= len(fields) <= 16:
            raise ValueError("invalid event size")
        lua.append(f'\n-- Hooks.on("{name(event)}", function(ctx)  -- {phase}')
        params.append(f"static const ModParam params_{index}[] = {{")
        for key, field in fields.items():
            width, signed, lo, hi = bounds(field)
            write = field.get("write", False)
            result = field.get("result", False)
            indirect = "offset" in field
            if type(write) is not bool or type(result) is not bool:
                raise ValueError("expected boolean")
            if result:
                if phase != "post" or indirect or "arg" in field:
                    raise ValueError("only post events have results")
                slot = 0
            else:
                slot = integer(field["arg"], 0, 7)
                if write and not indirect and phase != "around":
                    raise ValueError("argument changes require around")
            offset = integer(field.get("offset", 0), 0, 65535)
            kind = "MOD_RESULT" if result else "MOD_MEMORY" if indirect else "MOD_ARGUMENT"
            params.append(f'    {{"{name(key)}", {kind}, {slot}, {offset}, {width}, '
                          f'{int(signed)}, {int(write)}, {lo}, {hi}}},')
            lua.append(f"--     ctx.{key}  -- {'editable' if write else 'read-only'} {comment(field)}")
        lua.append("-- end)")
        params.append("};")
        events.append(f'    {{"{event}", {address}u, MOD_{phase.upper()}, params_{index}, {len(fields)}}},')
    if not patches and not events:
        raise ValueError("empty design map")
    header = [*params, "static const ModPatch patches[] = {", *patches, "    {0}", "};",
              "static const ModEvent events[] = {", *events, "    {0}", "};",
              f"const ModMap mod_map = {{patches, {len(patches)}, events, {len(events)}, {int(order == 'big')}}};"]
    return "\n".join(lua) + "\n", "\n".join(header) + "\n"


def unique(pairs):
    if len(pairs) != len(dict(pairs)):
        raise ValueError("duplicate JSON key")
    return dict(pairs)


def extract(mapping, binary, output, header=None):
    spec = json.loads(mapping.read_text(encoding="utf-8"), object_pairs_hook=unique)
    lua, metadata = generate(spec, binary)
    for path, text in ((output, lua), (header, metadata)):
        if path and (not path.exists() or path.read_text(encoding="utf-8") != text):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("map", type=Path)
    parser.add_argument("binary", type=Path)
    parser.add_argument("-o", "--output", type=Path, default=Path("mods/reference/design_vanilla.lua"))
    args = parser.parse_args()
    try:
        extract(args.map, args.binary, args.output)
    except (ValueError, KeyError, TypeError, OSError, struct.error) as error:
        parser.error(str(error))
