"""The junk-RAM pass ignores the SH4's caller-saved scratch float registers (fr0..fr11): they are dead after a call
and at a return, so what the original and the C leave in them differs legitimately once the junk pass fills the
unset state (a compare of them at the exit, "fq", and fr0..fr3 at each call, the fpu_state listing). fr12..fr15 are
callee-saved and stay judged (compare_state "fh", XR). Call arguments fr4..fr11 stay judged where a callee takes them.

Nearest existing: core/junk_ram.py - it runs the pass; this is the one filter it applies to a parsed result, split out
to keep that file under the 400-line limit."""

SCRATCH_FR = 12                 # fr0..fr11 are caller-saved (the SH4 ABI); fr12..fr15 are not
CALL_FR0 = 36                   # compare.REG_INDEX: fr0..fr3 at a call (fpu_state) are call-row words 36..39
CALL_FR_COUNT = 4


def without_scratch(res):
    """A copy of a parsed vector result with the scratch float registers made equal on both sides (zeroed), or res
    itself when it is None or holds none."""
    if not res or ("fq" not in res and not res.get("calls")):
        return res
    out = dict(res)
    if "fq" in out:
        out["fq"] = [0] * SCRATCH_FR + list(out["fq"][SCRATCH_FR:])
    calls = []
    for row in out.get("calls") or []:
        row = list(row)
        for i in range(CALL_FR0, min(CALL_FR0 + CALL_FR_COUNT, len(row))):
            row[i] = 0
        calls.append(row)
    if "calls" in out:
        out["calls"] = calls
    return out
