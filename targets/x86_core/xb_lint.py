"""The original Xbox judge's lint (xb_check.run_check uses it): core/lint's rules (R2-R6: one header, no globals, no
static locals, no lookup tables, no inline asm, extern or volatile), worded for this target. Every other console's
judge runs them; they stop a translation keeping state from one test vector to the next.
Nearest existing: targets/xbox360_ppc/x360_lint.py - the same wrapper, but for tc_rt.h; this target's C includes xb_rt.h.
"""
from core.lint import TOO_BIG, lint as core_lint

MAX_C = 2_000_000  # work.c cap, as on Xbox 360: core/lint's cap is an agent-readability limit, and the translator's C
#                    of the largest original Xbox functions is past it (Deathrow 00035510, over 240 KB)
HEADER = '#include "xb_rt.h"'
RUNTIME = {f'#include "{h}"' for h in ("xb_sse.h", "xb_mmx.h", "xb_x87.h", "../../x86_core/runtime/xb_simd.h")}  # the runtime's own headers, which the
#                    translator's C includes beside xb_rt.h (runtime/): not other code, so R2 does not count them


def lint(src, addr, meta):
    """Errors of the translator's C for xb_fn_ADDR (meta: the harness's meta.json, for the signature)."""
    lines = [ln for ln in src.splitlines() if ln.strip() not in RUNTIME]
    mine = [i for i, ln in enumerate(lines) if ln.strip() == HEADER]
    if len(mine) == 1:  # core/lint's R2 allows exactly one #include "tc_rt.h": this target's one header stands for it
        lines[mine[0]] = '#include "tc_rt.h"'
    errors = core_lint("\n".join(lines), {"name": f"xb_fn_{addr}", "signature": meta["signature"]})
    out = []
    for e in errors:
        if e == TOO_BIG:
            if len(src) > MAX_C:
                out.append(f"work.c is larger than {MAX_C // 1000} KB")
            continue
        out.append(e.replace('"tc_rt.h"', '"xb_rt.h"').replace("double precision (use f32 only)", "double"))
    return out
