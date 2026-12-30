"""Instruction lowering shared by the walk and the emitter."""
from . import decode_x87, lift, lift_bits, lift_ext, lift_mmx, lift_seg, lift_sse, lift_x87
from .decode_bits import atomic


def lift_one(ins):
    if atomic(ins):
        return lift_bits.atomic(ins)
    if lift_mmx.packed(ins):
        return lift_mmx.xmm(ins)
    h = (lift_seg.HANDLERS.get(ins.mn) or lift_ext.HANDLERS.get(ins.mn) or lift_sse.HANDLERS.get(ins.mn) or lift_bits.HANDLERS.get(ins.mn)
         or lift_mmx.HANDLERS.get(ins.mn))
    if h is None and ins.mn in decode_x87.MNEMONICS:
        h = lift_x87.lift
    return h(ins) if h else lift.lift(ins)
