"""Caller-visible Win32 x86 comparison and native record decoding.

Nearest existing: slice_compare compares whole CPU state. A native compiler
may choose another frame, argument preparation order and scratch registers.
Use explicit callee signatures because a C line's eight words include stale
stack slots and a zero purge says nothing about cdecl arity.
"""
from functools import lru_cache

REGISTERS = {"cdecl": 0, "stdcall": 0, "thiscall": 1, "fastcall": 2}
RETURNS = {"void": (), "eax": (0,), "edx:eax": (0, 2), "st(0)": ()}
SAVED = {3: "ebx", 5: "ebp", 6: "esi", 7: "edi"}


def convention(name):
    name = name.removeprefix("__")
    if name not in REGISTERS:
        raise ValueError(f"unsupported convention {name}")
    return name


def signature(spec):
    cc = convention(spec["cconv"])
    words = spec["words"]
    n = spec.get("registers", REGISTERS[cc])
    if not 0 <= words <= 8 or not 0 <= n <= REGISTERS[cc] or cc == "thiscall" and n != 1:
        raise ValueError("call arguments exceed xbref C record or ABI")
    return n, words, 0 if cc == "cdecl" else words * 4


def st0(y):
    if y:
        top = (int(y[1], 16) >> 11) & 7
        if not int(y[2], 16) & (1 << top):
            return y[3 + top]
    return None


def call_key(row, specs):
    target = int(row[0], 16)
    if target not in specs:
        raise ValueError(f"missing callee ABI for {target:08x}")
    spec = specs[target]
    n, words, _ = signature(spec)
    if len(row) < 10 + words:
        raise ValueError("truncated call")
    key = [target, *row[2:2 + n], *row[10:10 + words]]
    if spec.get("delta") == -1:
        if len(row) < 20 or row[18] != "Y" or row[19] == "-":
            raise ValueError("missing x87 argument")
        key.append(row[19])
    return key


def caller_visible_x86(cconv, ret_kind):
    """Return a comparator for slice_compare records, yielding None or a diagnostic.

    xbref records ESP after ret, including the return word. Both records must
    satisfy (ESP - 4) == entry + purge, independently of the reference.
    """
    cc = convention(cconv)
    returns = RETURNS[ret_kind]

    def diff(ref, got, *, entry, purge, initial, specs):
        if not ref["ok"] or not got["ok"]:
            return "fault"
        if purge < 0 or purge % 4 or cc == "cdecl" and purge:
            return "invalid ABI purge"
        expected = ref["regs"]
        actual = got["regs"]
        for r, name in SAVED.items():
            start = initial[r if r < 4 else r - 1]
            if int(expected[r], 16) != start or int(actual[r], 16) != start:
                return f"{name} not preserved"
        if any(int(record[4], 16) - 4 != entry + purge for record in (expected, actual)):
            return "esp purge"
        for i in returns:
            if actual[i] != expected[i]:
                return ("eax" if i == 0 else "edx") + " return"
        if ret_kind == "st(0)":
            value = st0(ref.get("y"))
            if not value or value != got.get("st0"):
                return "st(0) return"
        if len(ref["calls"]) != len(got["calls"]):
            return "call count"
        for i, (a, b) in enumerate(zip(ref["calls"], got["calls"])):
            if call_key(a, specs) != call_key(b, specs):
                return f"call {i} target or arguments"

        def visible(record):
            return {a: b for a, b in record["w"].items() if not entry - 0x3000 <= a < entry}

        a, b = visible(ref), visible(got)
        if a != b:
            first = min(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))
            return f"write {first:08x}: expected {a.get(first)}, got {b.get(first)}"
        return None

    return diff


@lru_cache(maxsize=4096)
def store_width(code):
    """Width of the faulting store, including bytes that kept their value."""
    import capstone
    from capstone.x86 import X86_OP_MEM
    decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    decoder.detail = True
    ins = next(decoder.disasm(bytes.fromhex(code), 0, count=1), None)
    if ins:
        writes = [op.size for op in ins.operands if op.type == X86_OP_MEM
                  and (op.access & capstone.CS_AC_WRITE or ins.mnemonic in {"fst", "fstp", "fist", "fistp", "fisttp"})]
        if len(writes) == 1 and 1 <= writes[0] <= 16:
            return writes[0]
    raise ValueError(f"unknown store width for {code}")


def fp80(raw):
    return bytes.fromhex(raw)[::-1].hex()


def records(text):
    """Reconstruct slice_compare's register, C and W shapes from the native log."""
    current = None
    for line in text.splitlines():
        tag, *row = line.split()
        if tag == "V" and current is None and len(row) in (9, 10):
            index = int(row[0])
            current = dict(ok=True, regs=row[1:9], st0=fp80(row[9]) if len(row) == 10 else None,
                           calls=[], w={})
        elif tag == "C" and current is not None and len(row) == 12:
            current["calls"].append([row[0], "", *row[1:3], *([""] * 6), *row[3:11], "Y", fp80(row[11])])
        elif tag == "W" and current is not None:
            addr, code, data = row
            raw = bytes.fromhex(data)
            size = store_width(code)
            if size > len(raw):
                raise ValueError("write crosses guest memory boundary")
            current["w"].update(enumerate(raw[:size], int(addr, 16)))
        elif tag == "END" and current is not None:
            yield index, current
            current = None
        else:
            raise ValueError(f"unexpected runner output {line!r}")
    if current is not None:
        raise ValueError("truncated runner output")
