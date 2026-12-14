"""Simulate the handoff after IPL3 copies the first MiB of the main segment."""
from .cpu import CPU


def boot(rom, info):
    pc = info["entry"]
    seed = {6101: 0x3f, 6102: 0x3f, 6103: 0x78, 6105: 0x91, 6106: 0x85}[info["cic"]]
    cpu = CPU(pc)
    cpu.r[20] = 0 if info["id"][-1] in "PDFISXUY" else 1
    cpu.r[22] = seed
    cpu.r[29] = 0xffffffffa4001ff0
    cpu.r[31] = 0xffffffffa4001550
    cpu.image = rom[4096:4096 + (1 << 20)]
    cpu.base = pc & 0x1fffffff
    cpu.cp[12] = 0x34000000
    cpu.cp[15] = 0xb22
    cpu.store(0x800003f0 if info["cic"] == 6105 else 0x80000318, 4, 0x800000)
    return cpu
