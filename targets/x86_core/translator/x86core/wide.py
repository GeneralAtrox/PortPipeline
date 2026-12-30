"""Instructions a workspace may take although no reference models them (Workspace.wide): the original Xbox judge refuses them
and only its port build translates them (decode_bits.py, decode_x87.py PORT); the Win32 judge takes them this way:
  - rdtsc: record a scripted timestamp without changing the stack or flags;
  - int3: the program stops there (after a call that does not return, a failed check). A judged run that reaches it is no
    test; the function's other paths are judged;
  - the x87's transcendental instructions ("ftrans"): the judge mocks each like a callee. It
    records the whole x87 stack and the instruction, and puts scripted numbers in place of the results, the same on both
    sides. So the code around it is judged and the instruction's own result is not: that is xb_x87_trans.c's accuracy.
wide also turns on the jump table proofs of dispatch.py, jtable.inline_dispatch and ranges.py."""
import os

from .decode import REG32
from .decode_x87 import OTHER, TRANS

SELF_MOVES = {f"{r} = {r};" for r in REG32}


def meaning(ws, ins):
    """Gives an instruction the decoder only named its wide meaning, in place."""
    if ins.why == "rdtsc" and ins.size == 2:
        ins.mn, ins.ops, ins.why = "rdtsc", ("record",), None
    elif (ins.ops and (ins.why or "").startswith("sse2 ")) or (ins.why or "").startswith("avx "):
        ins.mn, ins.why = ins.why.split()[1], None
    elif ins.ops and ins.why in ("fldenv", "fnstenv", "fisttp"):
        ins.mn, ins.why = ins.why, None
    elif ins.why in ("cvtdq2ps", "cvtps2dq", "femms", "xgetbv"):
        ins.mn, ins.why = ins.why, None
    elif ins.why in ("int3", "ud2"):
        ins.mn, ins.ops, ins.why = ins.why, (), None
    elif ins.size == 2 and ws.buf[ins.addr - ws.base] == 0xD9:
        b = ws.buf[ins.addr - ws.base + 1]
        if b in OTHER:  # Single operand selects exact helpers, as in the port decoder.
            ins.mn, ins.ops, ins.why = "ftrans", (b,), None
        elif b in TRANS:
            ins.mn, ins.ops, ins.why = "ftrans", (b, "record"), None


def setjmps():
    """The port's setjmp functions (XBX86_SETJMP, hex addresses from the port kit): none for the judge."""
    return {int(x, 16) for x in os.environ.get("XBX86_SETJMP", "").split(",") if x}
