"""Optional build-time passes over the Xbox 360 port translator's C."""
import pathlib
import re
from concurrent.futures import ThreadPoolExecutor

import xb_nativise_vmx
import xb_vlive
import xb_leaf_abi
import xb_xdk

PASSES = ("direct_call", "stack_local", "vertex_upload", "vector_inline", "vector_carry", "vector_stores", "leaf_abi")
AVAILABLE = PASSES + ("xdk_hle",)
TEXT_PASSES = set(AVAILABLE) - {"vertex_upload"}


def parse_passes(value):
    if value == "off":
        return ()
    if value == "on":
        return PASSES
    selected = value.split(",")
    if set(selected) - set(AVAILABLE) or len(set(selected)) != len(selected):
        raise ValueError("expected off, on or a comma-separated list of " + ", ".join(AVAILABLE))
    return tuple(name for name in AVAILABLE if name in selected)


def with_xdk(passes, option):
    if option is None:
        return passes
    return tuple(p for p in passes if p != "xdk_hle") + (("xdk_hle",) if option == "on" else ())


def built_mode(out):
    """The setting OUT's executable was built with; a folder from before the record, or with no build, is off."""
    path = pathlib.Path(out) / "build-nativise.txt"
    return path.read_text(encoding="utf-8") if path.exists() else "off"


def choose(value, cmd, out):
    """--nativise when it is not given: on for build. run and bringup keep what OUT was built with. A bringup round adds
    functions, which moves the call slots, so with direct_call on every round would compile most of the game again."""
    if value or cmd == "build":
        return value or "on"
    mode = built_mode(out)
    if mode == "building" and cmd == "run":
        raise ValueError("the last build in --out did not finish; build it again")
    return "off" if mode == "building" else mode


# The translator writes its largest functions without optional spaces (emit.compact), so every pattern takes both forms
DIRECT_CALL = re.compile(r"\b(tc_callf?)\(0x([0-9a-f]{8})u,\s*&a\)")
STACK_ACCESS = re.compile(
    r"\b(rd8|rd16|rd32|rd64|rdf32|rdf64|wr8|wr16|wr32|wr64|wrf32d|wrf64)"
    r"\((?:\(u32\)\(\(u64\)sp0\s*([+-])\s*(0x[0-9a-f]+|[0-9]+)ull\)|(sp0))(?=[,)])"
)
STACK_ORIGIN = re.compile(r"\bu32 sp0\s*=\s*tc_sp;\n?")


def stack_local(text):
    """Use a host pointer local for constant offsets from the saved incoming SP."""
    origins = [m.end() for m in STACK_ORIGIN.finditer(text)]
    if len(origins) != 1:
        return text
    start = origins[0]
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


def optimised_sources(sources, out, passes, slots, excluded, ws=None, occupied=()):
    """Produce alternate compile inputs beside gen/. A build off still reads gen/."""
    if not TEXT_PASSES.intersection(passes):
        return sources
    folder = out / "nativised" / ",".join(passes)
    folder.mkdir(parents=True, exist_ok=True)
    work = [s for s in sources if s.name.startswith("fn_") and s.name not in excluded and s.parent.name == "gen"]
    clean, facts, leaves = set(), {}, {}

    xdk = xb_xdk.scan(ws, xb_vlive.safe_slots(slots).difference(occupied)) if "xdk_hle" in passes else {}

    def call(match):
        target = int(match[2], 16)
        return (f"xb_{match[1]}_slot({slots[target]}u, &a)" if target in slots else match[0])

    def one(source):
        """The file to compile for SOURCE, how many reloads vector_carry dropped, and whether vector_inline changed it."""
        original = translated = source.read_text(encoding="utf-8")
        if xdk:
            pc = int(source.stem[3:], 16)
            translated = xb_xdk.apply(original, pc, xdk.get(pc))
        dropped, inlined = 0, False
        if clean and "xv_ldv(" in translated:
            translated, dropped = xb_nativise_vmx.vector_carry(translated, clean, slots)
        stores = 0
        if "vector_stores" in passes and "xv_stv(" in translated:
            translated, stores = xb_vlive.eliminate(translated, facts)
        if "direct_call" in passes or "leaf_abi" in passes:
            translated = DIRECT_CALL.sub(call, translated)
            translated = xb_leaf_abi.apply(translated, leaves)
        if "stack_local" in passes:
            translated = stack_local(translated)
        if "vector_inline" in passes:
            before = translated
            translated = xb_nativise_vmx.vector_inline(translated)
            inlined = translated != before
        dest = folder / source.name
        # A callee changed. If the last optimisation disappeared, refresh the
        # old alternate file too, or its object can be newer than the raw caller.
        if translated == original and not dest.exists():
            return source, 0, False, 0
        translated = '#include "xb_nativise.h"\n' + translated
        if not dest.exists() or dest.read_text(encoding="utf-8") != translated:
            dest.write_text(translated, encoding="utf-8")
        return dest, dropped, inlined, stores

    with ThreadPoolExecutor(16) as pool:
        if {"vector_carry", "vector_stores", "leaf_abi"}.intersection(passes):
            safe = xb_vlive.safe_slots(slots)

            def analyse(s):
                text = s.read_text(encoding="utf-8")
                outline = xb_nativise_vmx.outline(text)
                pc = int(s.stem[3:], 16)
                need = "vector_stores" in passes and pc in safe and ("xv_" in text or outline[1])
                leaf = xb_leaf_abi.signature(pc, text) if "leaf_abi" in passes and pc in safe else None
                return pc, outline, leaf, xb_vlive.graph(text) if need else None

            outlines, graphs = {}, {}
            for pc, outline, leaf, nodes in pool.map(analyse, work):
                if leaf:
                    leaves[slots[pc]] = leaf
                outlines[pc] = outline
                if nodes is not None:
                    graphs[pc] = nodes
            plain = xb_nativise_vmx.without_vectors(outlines, safe)
            if "vector_carry" in passes:
                clean = plain
            if "vector_stores" in passes:
                facts = xb_vlive.summaries(graphs, plain)
            del outlines, graphs
        made = dict(zip(work, pool.map(one, work)))
    counts = [made[s] for s in work]
    print(f"nativise: {','.join(passes)} applied to {sum(d is not s for s, (d, _, _, _) in zip(work, counts))} translated files; "
          f"vector helpers inlined in {sum(c[2] for c in counts)}, {sum(c[1] for c in counts)} vector reloads dropped, "
          f"{sum(c[3] for c in counts)} dead vector stores dropped", flush=True)
    return [made[s][0] if s in made else s for s in sources]
