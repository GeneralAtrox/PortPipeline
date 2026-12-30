"""Run raw x86 at CPL 3 in Unicorn with the Win32 flat selector profile.
Nearest existing: raw_x86_oracle.py previously loaded ring-0 scratch selectors.
"""
import struct

import unicorn as uc
from unicorn import x86_const as x

# Hardware PUSH sreg in 32-bit mode decrements ESP by four but stores
# only the low word. Unicorn overwrites both. Preserve the unwritten word.
PUSH = {bytes.fromhex(h) for h in ("06", "0e", "16", "1e", "0fa0", "0fa8")}


def initialize(u, gdt, fs):
    u.mem_map(gdt, 4096)
    u.reg_write(x.UC_X86_REG_GDTR, (0, gdt, 63, 0))
    for slot, access in ((1, 0x93), (3, 0xfb), (4, 0xf3), (7, 0xf3)):
        base = fs if slot == 7 else 0
        desc = 0x00cf00000000ffff | access << 40 | (base & 0xffffff) << 16 | (base >> 24) << 56
        u.mem_write(gdt + 8*slot, struct.pack("<Q", desc))
    # Loading CS directly does not change CPL. IRET to a synthetic user
    # context before installing execution and write observers.
    u.reg_write(x.UC_X86_REG_SS, 8)
    u.reg_write(x.UC_X86_REG_ESP, gdt + 128)
    u.mem_write(gdt + 128, struct.pack("<5I", gdt+256, 27, 2, gdt+512, 35))
    u.mem_write(gdt + 64, bytes([0xcf]))
    u.emu_start(gdt + 64, gdt + 256)
    u.reg_write(x.UC_X86_REG_DS, 35)
    u.reg_write(x.UC_X86_REG_ES, 35)
    u.reg_write(x.UC_X86_REG_FS, 59)
    u.mem_protect(gdt, 4096, uc.UC_PROT_READ)


def environment(oracle, r, buf):
    """Use the 32-bit probe's real FRSTOR and FNSAVE. The flat model has
    no last-IP or operand pointer and writes zero for reserved fields."""
    short = 0x66 in r.prefix
    ptr = oracle.address(r, r.operands[0].mem)
    size, stride = (94, 2) if short else (108, 4)
    save = r.mnemonic == "fnsave"
    if not save:
        buf[:size] = oracle.u.mem_read(ptr, size)
    struct.pack_into("<H", buf, 118, (0xdd30 if save else 0xdd20) + int(not short))
    out = oracle.request(buf)
    if save:
        data = bytearray(out[:size])
        for k in range(7):
            start = k*stride + (2 if k < 3 else 0)
            data[start:(k+1)*stride] = bytes((k+1)*stride-start)
        oracle.u.mem_write(ptr, bytes(data))
        oracle.store(oracle.u, None, ptr, size, None, None)
        # FNINIT leaves physical payloads intact.
        struct.pack_into("<H", buf, 118, 0xdbe3)
        out = oracle.request(buf)
    return out
