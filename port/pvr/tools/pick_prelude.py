"""Write the Scrubber's pick prelude (the C string scrub_pick_hlsl_prelude) as an HLSL file for fxc to include.

    python pick_prelude.py <out.hlsli>

port/CMakeLists.txt and build_pvr_replay.py run it before fxc builds pvr.hlsl's ps_pick. The C text in
port/base/scrub_pick_hlsl.h stays the only copy, as the consoles that compile their pick shaders at run time use it. (One
text shared through macros does not work: fxc stops with an internal error once a macro folds it into one line.)
Nearest existing: build_pvr_replay.py - builds the shaders, but has no HLSL of its own to read out of C.
"""

import ast
from pathlib import Path
import re
import sys

HEADER = Path(__file__).resolve().parents[2] / "base/scrub_pick_hlsl.h"


def prelude(header=HEADER):
    """The string's text. Comments between its lines are dropped."""
    text = header.read_text(encoding="utf-8")
    m = re.search(r'scrub_pick_hlsl_prelude\[\] =\n((?:\s*(?:"(?:[^"\\]|\\.)*"|/\*.*?\*/))+);', text, re.S)
    if not m:
        raise SystemExit(f"{header}: no scrub_pick_hlsl_prelude string")
    parts = re.findall(r'/\*.*?\*/|("(?:[^"\\]|\\.)*")', m.group(1), re.S)
    return "".join(ast.literal_eval(p) for p in parts if p)


def write(out):
    Path(out).write_text(prelude(), encoding="ascii", newline="\n")


if __name__ == "__main__":
    write(sys.argv[1])
