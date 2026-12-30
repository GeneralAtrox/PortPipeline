"""Indirect call/jump C emission, including proved switch destinations."""
from . import checked, lift, wide
from .dispatch import emit_switch


def indirect_kind(ws, ins):
    op = ins.ops[0]
    what = "call" if ins.mn == "call" else "jmp"
    if op[0] == "r":
        return what + " reg"
    absolute = op[1] is None and op[2] is None
    if absolute and ws.is_import_slot(op[4]):
        return what + " [%s]" % ws.IMPORT
    if what == "jmp" and op[1] is None and op[2] is not None and op[3] == 4:
        return "jmp [jump table]"
    return what + (" [absolute slot]" if absolute else " [reg+disp]")


def indirect(ws, w, res, ins):
    a, mn = ins.addr, ins.mn
    push = "wr32(esp - 4u, 0x%xu); esp -= 4u; " % (a + ins.size) if mn == "call" else ""
    tail = "XB_LOAD(c); }" if mn == "call" else "return; }"
    if a in w.checked:
        return checked.emit(ins, w.checked[a])
    if ins.table is not None:  # the value read decides, as on the console; a value not in the table stops
        text = emit_switch(w, ins)
    elif a in w.kernel:
        res.sites[a] = w.kernel[a][2]
        res.fdeltas["S", a] = 0
        text = "{ %sXB_SAVE(c); %s %s" % (push, ws.import_call(w.kernel[a], ins.ops[0][4], a), tail)
    else:
        res.sites[a] = None
        text = "{ u32 t = %s; %sXB_SAVE(c); xb_calli(c, t, 0x%xu); %s" % (lift.rd(ins.ops[0]), push, a, tail)
    return text


def direct(ins, t):
    a, mn = ins.addr, ins.mn
    if mn == "call" and t in wide.setjmps():  # port form: the call site a longjmp comes back to (xbp_sj.c)
        text = ("{ wr32(esp - 4u, 0x%xu); esp -= 4u; XB_SAVE(c); if (!setjmp(*xb_sj_host(c))) { xb_call(c, 0x%xu); "
                "xb_sj_mark(c); } else xb_sj_landed(c); XB_LOAD(c); }" % (a + ins.size, t))
    elif mn == "call":
        text = ("{ wr32(esp - 4u, 0x%xu); esp -= 4u; XB_SAVE(c); xb_call(c, 0x%xu); XB_LOAD(c); }"
                % (a + ins.size, t))
    else:
        text = "XB_SAVE(c); xb_call(c, 0x%xu); return;" % t
    return text
