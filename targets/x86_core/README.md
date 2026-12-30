# Shared x86-32 core

What the original Xbox target and the Win32 target have in common: x86-32 machine code to C, and the judge for it. It is not
a target itself (no target.json). A console folder adds what only it has.

| Here | What it is |
|---|---|
| `translator/x86core/` | decoder, lifter, function walk, jump tables, boundaries |
| `xbref/` | our own reference interpreter, and the vectors |
| `runtime/` | what the C calls (`xb_rt.h`, SSE, MMX, x87) and the judge's runner. The `xb_` names are historical |
| `tools/`, `xb_prepare.py`, `xb_check.py`, `xb_lint.py`, `xb_readable.py` | the slice judge, the kit's prepare and check, planted faults |
| `forward.py` | keeps the console folders in step with this one |

**After any edit under `translator/x86core` or `runtime`, run `python targets/x86_core/forward.py`.** It rewrites the
one-line files in each console's `runtime/` and its `core_rev.py`, so port builds and cached C are made again. Importing a
console's translator stops with a message when this was forgotten.

Only in `targets/xbox_x86`: the XBE reader, kernel exports and their stubs, linker map, XDK, disc and kernel tools, the
Ghidra answer key, and `port/`.
