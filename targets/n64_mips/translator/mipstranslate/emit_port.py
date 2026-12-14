"""Emit directly linked functions. Indirect calls stay with the host dispatcher."""
from .emit_judge import emit


def emit_unit(functions):
    def call(target):
        if target.startswith("0x"):
            addr = int(target[:-1],16)
            if addr in functions:
                return f"fn_{addr:08x}(c);"
        return f"dispatch(c,{target});"
    lines = ['#include "tc_rt.h"', "extern void dispatch(Cpu *, u32);"]
    lines.extend(f"void fn_{pc:08x}(Cpu *);" for pc in functions)
    lines.extend(emit(nodes,f"fn_{pc:08x}",call) for pc,nodes in functions.items())
    return "\n".join(lines)
