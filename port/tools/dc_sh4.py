"""SH-4 dataflow recovery for judged port-form IR (--sh4-idioms).

Nearest existing: tx_spin_poll handles pure spin loops. These are service
loops with calls, and call boundaries where dead-code elimination dropped
a register or flag used by the next callee. Never mutate the judged file.
"""
import hashlib
import json
from pathlib import Path
import re
import struct

import tx_shard
from tx_text import COMMENT, DYNAMIC, MARGIN, R15
from tx_sqfast import INCLUDE

CALL = re.compile(r"(?m)^([ \t]*)r0 = tc_call\((0x[0-9a-f]+u|r\d+), &a\);")
CASE = re.compile(r"\bcase (0x[0-9a-f]+)u:")
SERVICE = re.compile(r"for\s*\(;;\)\s*\{\s*(?P<reg>r\d+) = (?P<addr>0x[08a]c[0-9a-f]{6}u);\s*"
                     r"(?P<dst>r\d+) = (?P<read>rd32\((?P=addr)\));\s*"
                     r"if \((?P=dst) (?:!=|==) 0x[0-9a-f]+u\) \{(?P<a>[^{}]+)\} else \{(?P<b>[^{}]+)\}\s*\}")


def stack_floor(text):
    """Keep the original dynamic bound. For large, literal prologues
    reserve the saved registers, locals and guard, aligned to 16 bytes.
    Outgoing argument pushes are included in the conservative sum."""
    size, large = 0, False
    for op, rhs in R15.findall(COMMENT.sub(" ", text)):
        rhs = rhs.strip()
        if op not in ("-", "+") or not re.fullmatch(r"(0x[0-9a-f]+|\d+)u", rhs):
            continue
        n = int(rhs[:-1], 0)
        delta = n if op == "-" else (1 << 32) - n if n >= 0x80000000 else 0
        size += delta
        large |= delta > DYNAMIC
    if not large:
        return 0
    if size > 0xffffffff - MARGIN - 15:
        raise ValueError("SH-4 frame exceeds address space")
    return (size + MARGIN + 15) & ~15


def service_poll(text):
    code = COMMENT.sub(lambda m: " " * len(m[0]), text)
    original = text
    for m in reversed(list(SERVICE.finditer(code))):
        # Both arms service the request and branch to the read again.
        if any("tc_call(" not in m[k] or re.search(r"\b(?:break|return|goto)\b", m[k]) for k in ("a", "b")):
            continue
        start, end = m.span("read")
        text = text[:start] + f'port_tx_spin_poll({m["reg"]}, rd32({m["reg"]}), 4u)' + text[end:]
    if text != original and "unsigned int port_tx_spin_poll(" not in text:
        text = "unsigned int port_tx_spin_poll(unsigned int, unsigned int, unsigned int);\n" + text
    return text


def forwarded(text):
    """A scratch-backed call publishes r4..r7 even when unchanged.
    Reload those passed straight through to the next call without a write."""
    if "scratch registers use runtime state" not in text:
        return text
    calls = list(CALL.finditer(text))
    for m, nxt in reversed(list(zip(calls, calls[1:]))):
        between = COMMENT.sub(" ", text[m.end():nxt.start()])
        for i in range(4):
            reg = f"r{i+4}"
            if f"a.r[{i}] = {reg};" not in between:
                continue
            # A write, including an existing reload, kills the stale value.
            if re.search(rf"\b{reg}\s*(?:[-+*/|^&]?=(?!=)|\+\+|--|<<=|>>=)", between):
                continue
            text = text[:m.end()] + f" {reg} = sh4_r({i+4});" + text[m.end():]
    return text


def incoming_t(text):
    """BT/BF before any producer consumes caller T. No T constant or
    function-specific vertex count can establish it at the receiving end."""
    test = re.search(r"/\* [0-9a-f]{8}  b[tf](?:/s)? .*?\*/[^{}]*?\bif \(!?t\)", text)
    if not test or "tc_call(" in text[:test.start()]:
        return text
    init = re.search(r"\bt = 0\b", text)
    if not init or re.search(r"\bt\s*=(?!=)", text[init.end():test.end()]):
        return text
    return text[:init.start()] + "t = sh4_t()" + text[init.end():]


def decode_calls(data, pc):
    """A straight-line block of CLRT/SETT, MOV #imm,Rn, BSR + delay
    slot, ending at BRA/NOP. Reject every unmodelled control or T effect."""
    if len(data) % 2:
        return ()
    words = struct.unpack(f"<{len(data)//2}H", data)
    calls, flag, delay = [], None, False
    for i, op in enumerate(words):
        if op == 9 or op >> 12 == 14:
            delay = False
        elif delay:
            return ()
        elif op in (8, 24):
            flag = op >> 4
        elif op >> 12 == 11 and flag is not None:
            dest = pc + 2*i + 4 + 2 * (((op & 4095) ^ 2048) - 2048)
            calls.append((dest, flag))
            flag, delay = None, True
        elif op >> 12 == 10 and words[i+1:] == (9,):
            return tuple(calls)
        else:
            return ()
    return ()


def switch_flags(text, blocks, image, base):
    """Some structured switches lack instruction comments. Recover flags
    only for a unique sequence of direct targets bounded by a case/exit."""
    candidates = {}
    for lo, hi in blocks:
        pc, end = int(lo, 16), int(hi, 16) + 1
        if not base <= pc < end <= base + len(image):
            continue
        calls = decode_calls(image[pc-base:end-base], pc)
        if len(calls) >= 2:
            candidates.setdefault(tuple(d for d, _ in calls), set()).add(tuple(t for _, t in calls))
    if not candidates:
        return text
    # The shared tail can be emitted after the closing switch.
    cuts = [m.start() for m in CASE.finditer(text)] + [len(text)]
    ops = []
    for start, end in zip(cuts, cuts[1:]):
        calls = list(CALL.finditer(text, start, end))
        if not calls or any(not m[2].startswith("0x") for m in calls):
            continue
        flags = candidates.get(tuple(int(m[2][:-1], 16) for m in calls), ())
        if len(flags) == 1:
            ops.extend(zip(calls, next(iter(flags))))
    for m, flag in reversed(ops):
        text = text[:m.start()] + m[1] + f"sh4_set_t({flag}u);\n" + text[m.start():]
    return text


def recover(cfg, wrappers, out, write):
    image = None
    changed = 0
    decomp = Path(cfg["decomp"])
    for addr, wrapper in wrappers.items():
        inc = INCLUDE.search(wrapper)
        if not inc or addr in (cfg.get("tx_edits") or {}).get("edits", {}):
            continue  # never combine two policies for the same body
        path = Path(inc[1])
        text = path.read_text(encoding="utf-8")
        floor = stack_floor(text)
        if floor:
            wrapper = re.sub(r"port_tx_enter\((\d+)u,", lambda m: f"port_tx_enter({max(floor, int(m[1]))}u,", wrapper)
        new = timer(forwarded(incoming_t(service_poll(text))))
        if "switch (sw_)" in new and "tc_call(" in new and "sh4_set_t(" not in new:
            if image is None:
                project = json.loads((decomp / "project.json").read_text(encoding="utf-8"))
                image = (decomp / project["binary"]).read_bytes()
                if hashlib.sha256(image).hexdigest() != project["binary_sha256"].lower():
                    raise SystemExit("SH-4 call recovery: wrong executable")
            meta = decomp / "harness" / addr / "meta.json"
            if meta.exists():
                blocks = json.loads(meta.read_text(encoding="utf-8")).get("blocks", ())
                new = switch_flags(new, blocks, image, int(cfg["image_base"], 16))
        if new != text:
            dest = out / "tx_sh4" / path.name
            dest.parent.mkdir(exist_ok=True)
            write(dest, new)
            wrapper = wrapper.replace(inc[1], dest.as_posix())
        changed += wrapper != wrappers[addr]
        wrappers[addr] = wrapper
    tx_shard.rewritten(wrappers, out)
    print(f"SH-4 dataflow: {changed} translated units")

TMU_WRITE = re.compile(r"(?m)^([ \t]*)wr(8|16|32)\((0xffd800(?:04|14|18|1c)u), ([^;\n]+)\);$")


def timer(text):
    """Lower constant TMU1 register accesses. Evaluate a write's RHS once."""
    if "0xffd800" not in text:
        return text

    def before(m):
        indent, width, addr, value = m.groups()
        return (f"{indent}{{ u{width} dc_value = {value}; port_tx_tmu1_before({addr}, dc_value); "
                f"wr{width}({addr}, dc_value); }}")

    new = TMU_WRITE.sub(before, text.replace("rd32(0xffd80018u)", "port_tx_tmu1()"))
    if new == text:
        return text
    return ("unsigned int port_tx_tmu1(void);\n"
            "void port_tx_tmu1_before(unsigned int, unsigned int);\n" + new)
