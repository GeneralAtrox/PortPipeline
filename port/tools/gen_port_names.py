"""The names a game's C sources and SDK modules define, for gen_port.py: a registry function with a definition here has
its logging stub replaced. An `#include "x.inc"` (or `.include "x.inc"`) in a scanned file brings that file's
definitions in too, resolved relative to the including file.

Nearest existing: port/tools/gen_port.py - it is over the 400-line limit; this is the helper group moved out of it."""
import pathlib
import re

import sha_stat

# Platform layer (the chosen sdk/ modules and the game's own sources): a non-static definition at column 0 whose
# name is a registry function replaces that function's logging stub.
DEF = re.compile(r"^(?!static\b)[A-Za-z_][\w \t*]*?\b([A-Za-z_]\w*)\s*\([^;{]*\)\s*(\{.*)?$")
INC = re.compile(r'^\s*[#.]\s*include\s+["<]([^">]+\.inc)[">]')


def _read_lines(path, rec):
    if rec:
        rec.quiet += 1
    try:
        return pathlib.Path(path).read_text(encoding="utf-8").splitlines()
    finally:
        if rec:
            rec.quiet -= 1


def _scan(path, out, seen, rec):
    """Add the names defined in one file, then in the .inc files it includes (each file once: no include cycle)."""
    path = pathlib.Path(path)
    try:
        key = path.resolve()
    except OSError:
        key = path
    if key in seen:
        return
    seen.add(key)
    lines = _read_lines(path, rec)
    for i, ln in enumerate(lines):
        inc = INC.match(ln)
        if inc:
            target = path.parent / inc.group(1)
            if target.is_file():
                _scan(target, out, seen, rec)
            continue
        j = i
        while ln[:1].isalpha() and ln.count("(") > ln.count(")") and j + 1 < len(lines):
            j += 1
            ln += " " + lines[j].strip()
        m = DEF.match(ln)
        if m and m.group(1) not in ("if", "while", "for", "switch", "return"):
            out.add(m.group(1))


def defined_names(files):
    """Names defined (non-static, at column 0) in the given C files and the .inc files they include; a parameter
    list may run over several lines. A recorder that keys these reads by the names alone (gen_whole,
    DP_WHOLE_NAMES) is told so."""
    out, seen, rec = set(), set(), sha_stat.DirStat.recorder
    rec = rec if getattr(rec, "by_names", False) else None
    for f in files:
        _scan(f, out, seen, rec)
    return out
