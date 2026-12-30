"""Static byte ranges, access evidence and checksum hypotheses for a bounded save slice.

Nearest existing: tools/save_sweep_schema.py - consumes confirmed offsets only.
"""
import ast
import re
from collections import defaultdict

from save_discover_graph import API, node

NUM = r"(?:0[xX][\da-fA-F]+|\d+)"
ACCESS = re.compile(rf"\b(rd|wr)(8|16|32)\s*\(\s*(\w+)(?:\s*\+\s*({NUM})[uUlL]*)?\s*[,)]")
ARRAY = re.compile(rf"\b(\w+)\[({NUM})[uU]?\]\s*(\+\+|--|\|=|&=|\+=|-=|=(?!=))?")
ARG = re.compile(r"a\.r\[(\d+)\]\s*=\s*([^;]+);|tc_callf?\(\s*0x([\da-fA-F]{8})")
DIRECT = re.compile(r"\b(\w+)\s*\(([^;{}()]*)\)")
SIGNATURES = {
    "crc32": r"\bcrc_?32\w*|0x(?:edb88320|04c11db7)",
    "crc16": r"\b(?:crc_?16|crc_hqx)\w*|0x1021\b[uUlL]*|0x1021u|0x8408u?",
    "sum16": r"\b(?:check)?sum_?16\w*",
    "sum32": r"\b(?:check)?sum_?32\w*",
    "xor32": r"\bxor_?32\w*|\^=?\s*rd32\(",
    "xbox_xcalcsig": r"\b_?(?:XCalculateSignature\w*|XcHMAC)\b",
    "custom": r"\w*(?:cipher|encrypt|decrypt|custom_?hash|custom_?digest|seeded_?hash|save_?digest|save_?hash|stream_?xor|compress|scramble)\w*\s*\(",
}


def number(value):
    match = re.fullmatch(rf"\s*({NUM})[uUlL]*\s*", value or "")
    return int(match[1], 0) if match else None


def address(console, value):
    if console == "dreamcast" and 0x0c000000 <= value < 0x0d000000:
        value |= 0x80000000
    return f"0x{value:08x}"


def ordered_helpers(body, key, graph, direction):
    """Return helpers observed before a write or after a read, in source order."""
    calls = []
    pattern = r"tc_callf?\(\s*0x([a-fA-F0-9]{8})|(?:xb_)?fn_([a-fA-F0-9]{8})\s*\)|\b(\w+)\s*\("
    for match in re.finditer(pattern, body):
        target = node(next(x for x in match.groups() if x))
        if target in graph.calls[key]:
            calls.append(target)
    for i, target in enumerate(calls):
        if target not in graph.anchors:
            continue
        for mode, span in (("write", calls[:i]), ("read", calls[i + 1:])):
            if mode in direction[target]:
                for helper in span:
                    if helper not in graph.anchors:
                        yield mode, helper


def arguments(body, graph):
    args = {}
    for m in ARG.finditer(body):
        if m[1]:
            args[int(m[1])] = m[2]
        else:
            yield sorted(graph.anchors.get(node(m[3]), ())), args
            args = {}
    # Original Xbox generated x86 uses right-to-left stdcall pushes.
    pushed = []
    for m in re.finditer(r"push \*/ \{ u32 t = ([^;]+);|XBP_DIRECT_CALL\([^;]*xb_fn_(\w+)\)", body):
        if m[1]:
            pushed.append(m[1])
        else:
            yield sorted(graph.anchors.get(node(m[2]), ())), dict(enumerate(reversed(pushed[-8:])))
            pushed = []
    for m in DIRECT.finditer(body):
        if API.fullmatch(m[1]) or m[1] in ("memcpy", "memmove"):
            yield [m[1]], dict(enumerate(x.strip() for x in m[2].split(",")))


def buffers(body, graph, calls):
    for apis, args in arguments(body, graph):
        for api in apis:
            name = api.lower().strip("_")
            index, size, unit = 1, 2, 1
            if name.startswith(("busave", "buload")):
                index, size, unit = 2, 3, 512
            elif name.startswith("ospfsreadwrite"):
                index, size = 5, 4
            elif name.startswith("oseeprom"):
                index, size = 2, 3
            elif name.startswith("bup_"):
                index, size = 2, -1
            elif not re.match(r"(card)?(read|write)|xcalculatesignatureupdate", name):
                continue
            if index not in args:
                continue
            ptr = args[index]
            n, count = number(ptr), number(args.get(size))
            if name in ("oseepromread", "oseepromwrite"):
                count = 8
            if n or re.fullmatch(r"[a-zA-Z_]\w*", ptr):
                yield dict(api=api, buffer=address(graph.console, n) if n else ptr,
                           size=count * unit if count else None)
        # A translated block-copy invocation with a register-relative side and
        # a fixed guest side is evidence for a RAM <-> serialized span.
        if apis and not set(apis) & {"memcpy", "memmove"}:
            continue
        size = number(args.get(2))
        if not size or size > 0x1000000:
            continue
        for i in (0, 1):
            ptr = number(args.get(i))
            other = re.fullmatch(rf"(\w+)\s*\+\s*({NUM})[uUlL]*", args.get(1-i, ""))
            if ptr and ptr >= 0x10000 and other:
                yield dict(buffer=address(graph.console, ptr), size=size, struct=other[1],
                           offset=int(other[2], 0), direction="serialize" if i else "deserialize")
    # SH-4 BackupFileHeader stores the saveData pointer and length consecutively.
    if graph.console == "dreamcast" and any("MakeBackup" in api for target in calls
                                            for api in graph.anchors.get(target, [])):
        fields = {}
        for reg, off, val in re.findall(rf"wr32\((r\d+) \+ ({NUM})u, ({NUM})u\)", body):
            fields[reg, int(off, 0)] = int(val, 0)
        for (reg, off), val in fields.items():
            size = fields.get((reg, off + 4))
            if size and size <= 102400 and address(graph.console, val).startswith("0x8c"):
                yield dict(buffer=address(graph.console, val), size=size, api="buMakeBackupFileImage")


def access_map(body):
    result = defaultdict(set)
    for line in re.split(r"[;\n]", body):
        if not any(x in line for x in ("rd", "wr", "[")):
            continue
        tags = set()
        if re.search(r"(?i)unlock|progress|chapter|mission|stage|level", line):
            tags.add("progression")
        if re.search(r"(?i)unlock", line):
            tags.add("unlock")
        if re.search(r"[&|^]|<<|>>", line):
            tags.add("bitfield")
        if re.search(r"\+\+|--|[+-]=|[+-]\s*1\b", line):
            tags.add("counter")
        if re.search(r"==|!=|switch\s*\(|[<>]=?", line):
            tags.add("enum")
        for op, width, base, off in ACCESS.findall(line):
            if base in ("sp", "r15", "esp", "tc_spe", "sp0") or number(base) is not None:
                continue
            result[base, int(off or "0", 0), int(width)].update(tags | {"read" if op == "rd" else "write"})
        for base, off, op in ARRAY.findall(line):
            if base in ("r", "s", "f", "rlo", "fr", "gpr", "arg"):
                continue
            item = result[base, int(off, 0), 8]
            item.update(tags)
            if op:
                item.add("write")
            if op != "=":
                item.add("read")
    return [dict(base=b, offset=o, bits=w, access=sorted(v & {"read", "write"}),
                 hints=sorted(v - {"read", "write"})) for (b, o, w), v in sorted(result.items())]


def checks(body, name):
    for alg, pattern in SIGNATURES.items():
        m = re.search(pattern, name + "(\n" + body, re.I)
        if m:
            item = dict(algorithm=alg, evidence=m[0].strip(), mode_c_needed=alg == "custom")
            if alg == "xor32" and (cmp := re.search(rf"rd32\(\w+ \+ ({NUM})u\)\s*==", body)):
                item["candidate_target"] = int(cmp[1], 0)
            yield item
    for typ, var in re.findall(r"\b(?:u|uint)(16|32)(?:_t)?\s+(\w+)\s*=\s*0\b", body):
        if re.search(rf"\b{var}\s*(?:\+=|=\s*{var}\s*\+)\s*(?:rd\d+\(|\w+\[)", body):
            yield dict(algorithm="sum" + typ, evidence=var + " accumulator", mode_c_needed=False)
        if typ == "32" and re.search(rf"\b{var}\s*\^=\s*(?:rd32\(|\w+\[)", body):
            yield dict(algorithm="xor32", evidence=var + " accumulator", mode_c_needed=False)


def contracts(graph):
    """Read optional port-side evidence without importing or executing game code."""
    for p in sorted((graph.game / "src").glob("*/*save_contract.py")):
        tree = ast.parse(p.read_bytes())
        for call in ast.walk(tree):
            if isinstance(call, ast.Call) and isinstance(call.func, ast.Name) and call.func.id == "SaveSection":
                if len(call.args) != 5 or not all(isinstance(a, ast.Constant) for a in call.args):
                    continue
                idx, role, target, start, size = [a.value for a in call.args]
                if type(start) is int and type(size) is int and type(target) is int and target + 4 == start:
                    yield dict(source=p.name, section=idx, role=role, start=start, end=start + size, target=target)
    for p in sorted((graph.game / "port/src").glob("*progress*.c")):
        text = p.read_text(errors="replace")
        size = re.search(r"\bSIZE\s*=\s*(\d+)\b", text)
        stride = re.search(r"\bSTRIDE\s*=\s*(\d+)\b", text)
        ptr = re.search(r"->r\[\d\]\s*[!=]=\s*(0x[0-9a-fA-F]+)", text)
        if size and stride and ptr and int(stride[1]) and not int(size[1]) % int(stride[1]):
            yield dict(source=p.name, buffer=ptr[1], size=int(size[1]), stride=int(stride[1]),
                       slots=int(size[1]) // int(stride[1]))
