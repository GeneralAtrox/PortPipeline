"""Meaning of the bit, double-shift, exchange and system instructions beyond decode.py and decode_ext.py: bsf bsr,
bt bts btr btc, shld shrd, cmpxchg xadd, xlatb, loop loope loopne, enter, pushfd popfd and salc. Port builds
(XBX86_PORT=1, set by the port kit) also give a meaning to the console's own instructions: int3 hlt rdtsc cpuid in
out cli sti. The judge never sees those translated: nothing can answer for them but the console. Written from the Intel
opcode map."""
import os

PORT = os.environ.get("XBX86_PORT") == "1"
BT = {0xA3: "bt", 0xAB: "bts", 0xB3: "btr", 0xBB: "btc"}
BT_GROUP = {4: "bt", 5: "bts", 6: "btr", 7: "btc"}
LOOP = {0xE0: "loopne", 0xE1: "loope", 0xE2: "loop"}
ONE = {0x60: "pushad", 0x61: "popad", 0xD7: "xlatb", 0x9C: "pushfd", 0x9D: "popfd", 0xD6: "salc"}
TRAP = {0xCC: "int3", 0xF4: "hlt"}
IRQ = {0xFA: "cli", 0xFB: "sti"}


LOCKED = {"inc", "dec", "xadd", "cmpxchg", "cmpxchg8b", "add", "or", "and", "xchg"}


def atomic(ins):
    return (ins.lock or ins.mn == "xchg") and ins.mn in LOCKED and ins.ops[0][0] == "m"


def meaning(ins, two, op, reg, rm, imm, osz):
    def E(bits):
        return ("r", rm[1], bits) if rm[0] == "r" else rm + (bits,)

    def set_(mn, *ops):
        ins.mn, ins.ops = mn, ops

    w = osz if op & 1 else 8
    if two:
        if op in (0xBC, 0xBD):
            set_("bsf" if op == 0xBC else "bsr", ("r", reg, osz), E(osz))
        elif op in BT:
            set_(BT[op], E(osz), ("r", reg, osz))
        elif op == 0xBA and reg >= 4:
            set_(BT_GROUP[reg], E(osz), ("i", imm & 0xFF, 8))
        elif op in (0xA4, 0xA5, 0xAC, 0xAD):
            cnt = ("i", imm & 0xFF, 8) if op in (0xA4, 0xAC) else ("r", 1, 8)
            set_("shld" if op < 0xA8 else "shrd", E(osz), ("r", reg, osz), cnt)
        elif op in (0xB0, 0xB1, 0xC0, 0xC1):
            set_("cmpxchg" if op < 0xC0 else "xadd", E(w), ("r", reg, w))
        elif op == 0xC7 and reg == 1 and rm[0] == "m":
            set_("cmpxchg8b", E(64))
        elif 0xC8 <= op <= 0xCF:
            set_("bswap", ("r", op - 0xC8, osz))
        elif PORT and op == 0x09:
            # WBINVD has no dirty lines to flush in the coherent guest RAM model.
            set_("nop")
        elif PORT and op == 0x31:
            set_("rdtsc")
        elif PORT and op == 0xA2:
            set_("cpuid")
        return
    if op == 0xC8:
        set_("enter", ("i", imm & 0xffff, osz), ("i", (imm >> 16) & 31, 8))
        return
    if op in (0x9c, 0x9d) and osz == 16:
        set_(ONE[op], ("i", 16, 8))
        return
    if osz != 32 and not (PORT and op in (0xcd, 0xe4, 0xe5, 0xe6, 0xe7, 0xec, 0xed, 0xee, 0xef)):
        return
    if op in ONE:
        set_(ONE[op])
    elif op in LOOP:
        rel = imm - 256 if imm & 0x80 else imm
        set_(LOOP[op], ("j", (ins.addr + ins.size + rel) & 0xFFFFFFFF))
    elif PORT and op == 0xCD and imm == 0x2D:
        set_("int2d")  # kernel debugger service, including OutputDebugStringA
    elif PORT and op == 0xCD:
        ins.stop = True
        set_("int", ("i", imm, 8))
    elif PORT and op in TRAP:
        set_(TRAP[op])
    elif PORT and op in IRQ:
        set_(IRQ[op])
    elif PORT and op in (0xE4, 0xE5, 0xEC, 0xED, 0xE6, 0xE7, 0xEE, 0xEF):
        port = ("i", imm & 0xFF, 8) if op in (0xE4, 0xE5, 0xE6, 0xE7) else ("r", 2, 16)
        set_("in" if op in (0xE4, 0xE5, 0xEC, 0xED) else "out", port, w)
