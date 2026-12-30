"""Store a single without the register conversion, for gc_nativise.py's single_store pass.

stfs selects bits of the register (wrf32d), with a shift for a value too small for a normal single. Where the stored
expression is a single by itself, the word is the single's own:

- a word just loaded by lfs keeps every bit, signalling NaNs included, so it is copied as an integer;
- a result rounded to single is never a signalling NaN, so it is stored as it is.

A variable keeps wrf32d, even one that only holds singles: its conversion is shared between the stores of the same value.
"""
import re

STORE = re.compile(r"\bwrf32d\(")
LOAD = "ppc_px_lfs(rdf32("
ROUND = "(f64)(f32)"
CASTS = re.compile(r"(?:\([fsu]\d+\))*")
FUSED = re.compile(r"ppc_(?:fn?m(?:add|sub)s|fres|lo\(ppc_ps_(?:add|sub|mul|div|muls[01]|sum0|n?m(?:add|sub)|madds[01]))\(")


def _end(text, start):
    """The index after the parenthesis that closes the one opened just before start."""
    depth = 1
    while depth:
        start += 1
        depth += (text[start - 1] == "(") - (text[start - 1] == ")")
    return start


def _call(text):
    """Whether text is one call: the parenthesis it opens first closes at its end."""
    return bool(re.match(r"\w+\(", text)) and _end(text, text.index("(") + 1) == len(text)


def _rounded(value):
    if value.startswith(ROUND):  # a cast binds one operand: a name or a call, not a sum
        operand = value[CASTS.match(value).end():].removeprefix("-")
        return operand.isidentifier() or _call(operand)
    return bool(FUSED.match(value)) and _call(value)


def _store(inner):
    """The store for the arguments of a wrf32d call, or None to leave it."""
    depth = comma = 0
    for i, c in enumerate(inner):
        depth += (c == "(") - (c == ")")
        if c == "," and not depth:
            comma = i
    address, value = inner[:comma], inner[comma + 1:].lstrip()
    if value.startswith(LOAD) and _call(value):
        return f"wr32({address}, rd32({value[len(LOAD):-2]}))"
    if _rounded(value):
        return f"wrf32({address}, {value.removeprefix('(f64)') if value.startswith(ROUND) else '(f32)' + value})"
    return None


def lower(text):
    out, at = [], 0
    for match in STORE.finditer(text):
        end = _end(text, match.end())
        new = _store(text[match.end():end - 1])
        if new:
            out += [text[at:match.start()], new]
            at = end
    return "".join(out) + text[at:]
