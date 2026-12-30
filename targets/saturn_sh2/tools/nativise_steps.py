"""The nativiser's steps_block pass: a straight run of overlay code counts its tc_steps points once (nativise.py runs it;
port/sat_steps_block.h says why the two copies are the same to the game).

A run is taken line by line: register assignments with at most one bus access, and count points. Anything else ends it: a
label, a branch, a call, a constant address outside work RAM. Each run starts and ends at a count point.

Nearest existing: nativise.py's inline_mem - one access at a time, with the time points between them left alone."""

import re

import nativiser_wait

MIN_POINTS = 3  # each run is written twice: two points saved is the least that pays for it
COMMENT = re.compile(r"/\*.*?\*/")
POINT = re.compile(r"tc_steps\((\d+), \d+\);")
ACCESS = re.compile(r"\b(rd|sx|wr)(8|16|32)\(")
IDENT = re.compile(r"[A-Za-z_]\w*")
REGISTER = r"(?:r\d+|a[0-3]|pr|t|mach|macl)"
TARGET = re.compile(REGISTER + r"\s*(?:[-+*&|^]|<<|>>)?=(?!=)")
NAMES = re.compile(REGISTER + r"|[us](?:8|16|32|64)|0[xX]?\w*")
IN_BRACES = {"c_", "d_", "q_", "o_", "if", "else"}  # rotcl's and div1's one-line groups
STACK = re.compile(r"r15\b(?!.*\b(?:r\d+|a[0-3])\b)", re.S)


def bank(address, width):
    """The accessor family for an address as the source gives it ("high_", "low_", "" for either), None: not work RAM."""
    if not re.fullmatch(r"0x[0-9a-f]+u", address):
        return "high_" if STACK.match(address) else ""  # the stack; another pointer: either bank
    value = int(address[:-1], 16)
    if value % width or not any(lo <= value <= hi - width for lo, hi in nativiser_wait.RAM["saturn"]):
        return None
    return "low_" if value < 0x06000000 else "high_"


def names_ok(text, extra=()):
    bare = re.sub(r"\b0x[0-9a-f]+u?\b|\b\d+u?\b", " ", text)
    return all(NAMES.fullmatch(name) or name in extra for name in IDENT.findall(bare))


def split_access(text):
    """(before, op, size, address, value, after) of the text's only access, or None when it has none; ValueError: several."""
    found = list(ACCESS.finditer(text))
    if not found:
        return None
    if len(found) > 1:
        raise ValueError("several accesses")
    depth, comma, at = 1, None, found[0].end()
    while depth:
        depth += {"(": 1, ")": -1}.get(text[at], 0)
        if text[at] == "," and depth == 1:
            comma = at
        at += 1
    op, size = found[0][1], int(found[0][2])
    if (op == "wr") != (comma is not None):
        raise ValueError("not the bus's own access")
    end = at - 1
    return (text[: found[0].start()], op, size, text[found[0].end() : end if comma is None else comma].strip(),
            None if comma is None else text[comma + 1 : end].strip(), text[at:])


def statements(line):
    """A line's statements for a run, or None when it ends one. "" for a comment or an empty line."""
    code = COMMENT.sub(" ", line).strip()
    if not code or POINT.fullmatch(code):
        return [code] if code else []
    if "//" in code or '"' in code or "'" in code:
        return None
    if code.startswith("{") and code.endswith("}") and not ACCESS.search(code):
        return [code] if names_ok(code, IN_BRACES) else None
    if not code.endswith(";") or "{" in code or "}" in code:
        return None
    parts = [part.strip() + ";" for part in code[:-1].split(";")]
    for part in parts:
        try:
            access = split_access(part)
        except (ValueError, IndexError):
            return None
        rest = part
        if access:
            before, op, size, address, value, after = access
            rest = f"{before} {address} {value or ''} {after}"
            if bank(address, size // 8) is None or (op == "wr" and (before.strip() or after != ";")):
                return None
        if not names_ok(rest) or not (TARGET.match(part) or (access and access[1] == "wr")):
            return None
        if re.search(r"\w\s*\(|\)\s*\(\s*\*|\+\+|--|\?", re.sub(r"\((?:[us]\d+)\)", " ", rest)):
            return None  # a call, a pointer, a second effect
    return parts


def fast(part, left, label):
    """(a statement of the first copy, whether it can leave for the second)"""
    access = split_access(part)
    if not access:
        return part, False
    before, op, size, address, value, after = access
    width, family = size // 8, bank(address, size // 8)
    leave = f"SAT_BLOCK_LEAVE({left}u, {label});"
    if op == "wr":
        put = f"SAT_BLOCK_PUT{size}(%s, {value});"
        got = f"sat_inline_{family}write({address}, {width}u)"
        if address.startswith("0x"):
            return put % got, False  # always work RAM
        return f"if ((sat_w = {got}) == NULL) {leave} {put % 'sat_w'}", True
    cast = f"(u32)(s32)(s{size})" if op == "sx" else ""
    return (f"if ((sat_p = sat_inline_{family}read({address}, {width}u)) == NULL) {leave} "
            f"{before}{cast}SAT_BLOCK_{size}(sat_p){after}"), True


def emit(rows, number):
    """rows: [(the line, its statements)] of one run."""
    indent = re.match(r"\s*", rows[0][0])[0]
    points = [int(m[1]) for _, parts in rows for part in parts if (m := POINT.fullmatch(part))]
    total, done = sum(points), 0
    first, second = [], []
    for at, (line, parts) in enumerate(rows):
        exact = ACCESS.sub(r"sat_bus_\1\2(", line)
        labels = []
        for n, part in enumerate(parts):
            point = POINT.fullmatch(part)
            if point:
                done += int(point[1])
                continue
            label = f"sat_run{number}_{at}_{n}"
            text, leaves = fast(part, total - done, label)
            first.append(f"{indent}    {text}")
            labels.append(label if leaves else None)
        if any(labels):
            exact = indent + " ".join((f"{label}: " if label else "") + ACCESS.sub(r"sat_bus_\1\2(", part)
                                      for label, part in zip(labels, parts))
        second.append("    " + exact)
    text = "\n".join(first)
    declare = [f"{indent}    {kind}{name};" for kind, name in (("const u8 *", "sat_p"), ("u8 *", "sat_w")) if f"({name} = " in text]
    return [f"{indent}if (sat_steps_room({total}u)) {{", *declare, *first, f"{indent}}} else {{", *second, f"{indent}}}"]


def steps_block(text, counts):
    if "tc_steps(" not in text:
        return text
    out, rows, previous = [], [], "{"
    guarded = False  # the run's first line is the one statement of an if, else or do

    def close():
        at = [i for i, (_, parts) in enumerate(rows) if any(POINT.fullmatch(p) for p in parts)]
        if len(at) < MIN_POINTS or guarded:
            out.extend(line for line, _ in rows)
        else:
            out.extend(line for line, _ in rows[: at[0]])
            out.extend(emit(rows[at[0] : at[-1] + 1], counts["steps_block"]))
            out.extend(line for line, _ in rows[at[-1] + 1 :])
            counts["steps_block"] += 1
        rows.clear()

    for line in text.split("\n"):
        parts = None if "/*" in COMMENT.sub("", line) or "*/" in COMMENT.sub("", line) else statements(line)
        if parts is None:
            close()
            out.append(line)
        else:
            if not rows:
                guarded = not re.search(r"[;{}:]\s*$", previous)
            rows.append((line, parts))
        code = COMMENT.sub("", line).strip()
        previous = code or previous
    close()
    return "\n".join(out)
