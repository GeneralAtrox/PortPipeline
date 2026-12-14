"""Opt-in passes over the GameCube translator's port form.

Nearest existing: gc_port_form.py adapts the judge output to the port ABI. These passes run after that adaptation and
leave the plain translator C and its judge untouched.
"""
import argparse
import re

PASSES = ("inline_mem", "direct_call")
MEM = re.compile(r"\b(rd(?:8|16|32|64|f32|f64)|wr(?:8|16|32|64|f32d?|f64))(?=\()")
CALL = re.compile(r"\btc_call(f?)\(0x([0-9a-f]{8})u, ")


def parse(value):
    if value == "off":
        return ()
    names = set(value.split(","))
    if not names.issubset(PASSES):
        raise argparse.ArgumentTypeError("expected off or a comma-separated list of inline_mem,direct_call")
    return tuple(name for name in PASSES if name in names)


def apply(text, passes, targets):
    if "inline_mem" in passes:
        text, sites = MEM.subn(r"gc_inline_\1", text)
        if sites:
            text = '#include "gc_inline_mem.h"\n' + text
    if "direct_call" in passes:
        wrappers = {}

        def direct(match):
            kind, hexaddr = match.groups()
            index = targets.get(int(hexaddr, 16))
            if index is None:
                return match[0]
            name = f"gc_direct{kind}_{hexaddr}"
            ctype, result = ("f64", "gc_direct_return_f1") if kind else ("u32", "gc_direct_return_r3")
            wrappers[name] = f"GC_DIRECT_CALL({name}, {ctype}, {result}, {index}u, gx_{hexaddr}, 0x{hexaddr}u)"
            return f"{name}("

        text = CALL.sub(direct, text)
        if wrappers:
            text = '#include "gc_direct_call.h"\n' + "\n".join(wrappers.values()) + "\n" + text
    return text
