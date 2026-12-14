"""Optional build-time passes over the Xbox 360 port translator's C."""
import re

PASSES = ("direct_call", "stack_local", "vertex_upload")


def parse_passes(value):
    if value == "off":
        return ()
    if value == "on":
        return PASSES
    selected = value.split(",")
    if set(selected) - set(PASSES) or len(set(selected)) != len(selected):
        raise ValueError("expected off, on or a comma-separated list of " + ", ".join(PASSES))
    return tuple(name for name in PASSES if name in selected)


DIRECT_CALL = re.compile(r"\b(tc_callf?)\(0x([0-9a-f]{8})u, &a\)")
STACK_ACCESS = re.compile(
    r"\b(rd8|rd16|rd32|rd64|rdf32|rdf64|wr8|wr16|wr32|wr64|wrf32d|wrf64)"
    r"\((?:\(u32\)\(\(u64\)sp0 ([+-]) (0x[0-9a-f]+|[0-9]+)ull\)|(sp0))(?=[,)])"
)
STACK_ORIGIN = "    u32 sp0 = tc_sp;\n"


def stack_local(text):
    """Use a host pointer local for constant offsets from the saved incoming SP."""
    if text.count(STACK_ORIGIN) != 1:
        return text
    start = text.index(STACK_ORIGIN) + len(STACK_ORIGIN)
    body = text[start:]
    offsets = []

    def access(match):
        name, sign, magnitude, zero = match.groups()
        offset = 0 if zero else int(magnitude, 16 if magnitude.startswith("0x") else 10)
        if sign == "-":
            offset = -offset
        if not -0x10000 <= offset <= 0x10000:
            return match[0]
        offsets.append(offset)
        return f"xb_stack_{name}(xb_stack, sp0, {offset}"

    body = STACK_ACCESS.sub(access, body)
    if len(offsets) < 2:
        return text
    return (text[:start] +
            f"    u8 *const xb_stack = xb_stack_local(sp0, {min(offsets)}, {max(offsets)});\n" + body)


def optimised_sources(sources, out, passes, slots, excluded):
    """Produce alternate compile inputs beside gen/. A build off still reads gen/."""
    if not {"direct_call", "stack_local"}.intersection(passes):
        return sources
    folder = out / "nativised" / ",".join(passes)
    folder.mkdir(parents=True, exist_ok=True)
    result = []
    changed = 0

    def call(match):
        target = int(match[2], 16)
        return (f"xb_{match[1]}_slot({slots[target]}u, &a)" if target in slots else match[0])

    for source in sources:
        if not source.name.startswith("fn_") or source.name in excluded or source.parent.name != "gen":
            result.append(source)
            continue
        original = source.read_text(encoding="utf-8")
        translated = DIRECT_CALL.sub(call, original) if "direct_call" in passes else original
        if "stack_local" in passes:
            translated = stack_local(translated)
        if translated == original:
            result.append(source)
            continue
        dest = folder / source.name
        translated = '#include "xb_nativise.h"\n' + translated
        if not dest.exists() or dest.read_text(encoding="utf-8") != translated:
            dest.write_text(translated, encoding="utf-8")
        result.append(dest)
        changed += 1
    print(f"nativise: {','.join(passes)} applied to {changed} translated files", flush=True)
    return result
