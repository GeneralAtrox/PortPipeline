"""Standalone x64 slice interpreter. Only the selected instructions enter
Unicorn's virtual CPU. There is no PE loader, guest syscall or native execution.
"""
from dataclasses import dataclass
from random import Random
from struct import pack, pack_into
from unicorn import Uc, UcError, UC_ARCH_X86, UC_MODE_64, UC_PROT_READ, UC_PROT_EXEC
from unicorn import x86_const as reg
from x64.decode import Reg, name, size, K
import vexref
from vexref import nds, evaluate

REGS = [getattr(reg, 'UC_X86_REG_'+n) for n in
        'RAX RCX RDX RBX RSP RBP RSI RDI R8 R9 R10 R11 R12 R13 R14 R15 RIP EFLAGS MXCSR'.split()]
XMM = [reg.UC_X86_REG_XMM0+i for i in range(16)]
ARENA = 0x700000000
STOP = 0x720000000
SP = ARENA+0x3c08
PAGE = 4096


@dataclass
class State:
    regs: list
    xmm: list
    pages: dict
    trap: int = 0

    def dump(self):
        return pack('<20Q', *self.regs, self.trap)+b''.join(x.to_bytes(32, 'little') for x in self.xmm)


def vector(start, seed, data):
    """Win64 entry alignment, home area, positional GP/FP args and stack args."""
    rng = Random(start*100+seed)
    regs = [rng.getrandbits(64) for _ in range(16)]+[start, 0x202, 0x1f80]
    regs[4] = SP
    args = [ARENA+0x800, ARENA+0x1800, ARENA+0x2800, ARENA+0x2900]
    if seed % 3:
        args[1:] = [seed % 9, (seed+1) % 7, seed & 1]
    if seed % 4 == 3:
        args[0] = seed & 7
    for j, a in zip((1, 2, 8, 9), args):
        regs[j] = a
    xmm = [int.from_bytes(pack('<4f', *(rng.uniform(-4, 4) for _ in range(4))), 'little')
           for _ in range(16)]
    pages = data.copy()
    for n in range(4):
        page = bytearray(PAGE)
        for a in range(0x600, 0xa00, 4):
            pack_into('<i', page, a, rng.randint(-10, 10))
        if n == 3:
            pack_into('<Q', page, SP % PAGE, STOP)
            pack_into('<6Q', page, SP % PAGE+40, *args, seed, 0)
        pages[ARENA+n*PAGE] = bytes(page)
    return State(regs, xmm, pages)


class Interpreter:
    def __init__(self, code, data, *, readonly=()):
        self.vm = vm = Uc(UC_ARCH_X86, UC_MODE_64)
        vm.ctl_set_cpu_model(reg.UC_CPU_X86_HASWELL)
        vexref.initialize(vm)
        vm.reg_write(reg.UC_X86_REG_CR4, 0x40600)
        if vm.reg_read(reg.UC_X86_REG_CR4) != 0x40600:
            raise RuntimeError("Unicorn failed to enable OSXSAVE and SSE")
        self.readonly = {a:bytes(data[a]) for a in readonly}
        self.selected = frozenset(code)
        mapped = set()
        for pc, raw in code.items():
            for page in {pc & -PAGE, (pc+len(raw)-1) & -PAGE} - mapped:
                vm.mem_map(page, PAGE, UC_PROT_EXEC | UC_PROT_READ)
                vm.mem_write(page, self.readonly.get(page, b'\xcc'*PAGE))
                mapped.add(page)
            vm.mem_write(pc, raw)
        for page in data:
            if page in self.readonly:
                if page in mapped:
                    if vm.mem_read(page, PAGE) != self.readonly[page]:
                        raise ValueError('instruction differs from snapshot')
                else:
                    vm.mem_map(page, PAGE, UC_PROT_READ)
                    vm.mem_write(page, self.readonly[page])
                continue
            if page in mapped:
                raise ValueError('code/data alias')
            vm.mem_map(page, PAGE)
        vm.mem_map(ARENA, 4*PAGE)
        vm.mem_map(STOP, PAGE)

    def load(self, state):
        vm = self.vm
        for page, raw in state.pages.items():
            if page in self.readonly:
                if raw != self.readonly[page]:
                    raise ValueError('modified executable page')
                continue
            vm.mem_write(page, raw)
        for r, value in zip(REGS+XMM, state.regs+state.xmm):
            vm.reg_write(r, value & ((1 << 128)-1))

    def run(self, state, instructions=None):
        self.load(state)
        vm = self.vm
        try:
            if instructions is None and not self.readonly:
                vm.emu_start(state.regs[16], STOP, count=2048)
            else:
                for _ in range(2048):
                    pc = vm.reg_read(REGS[16])
                    if pc == STOP:
                        break
                    # A data snapshot can contain valid code outside this slice.
                    if ((self.readonly and pc not in self.selected) or
                            (instructions is not None and pc not in instructions)):
                        raise ValueError('external transfer')
                    if instructions is not None and nds(instructions[pc]):
                        evaluate(instructions[pc],vm,REGS,XMM)
                    else:
                        vm.emu_start(pc,STOP,count=1)
        except UcError as e:
            raise ValueError(str(e)) from e
        if vm.reg_read(REGS[16]) != STOP or vm.reg_read(REGS[4]) != SP+8:
            raise ValueError('no ABI return')
        return self.save(state)

    def save(self, state):
        vm = self.vm
        out = [vm.reg_read(r) for r in REGS]
        # Unicorn 2.1.4 can return uninitialized YMM high halves after legacy
        # unpack instructions. Legacy writes leave these halves untouched.
        high = ~((1 << 128)-1)
        return State(out, [vm.reg_read(r) | (v & high) for r, v in zip(XMM, state.xmm)],
                     {a: bytes(vm.mem_read(a, PAGE)) for a in state.pages})


def reference(f, pe, count):
    data, code, readonly = {}, {}, set()
    for va, i in f.code.items():
        if name(i) in ('cpuid', 'xgetbv', 'bzhi', 'blsi'):
            raise ValueError('requires virtual or BMI reference')
        if any(Reg.is_ymm(i.op_register(j)) for j in range(i.op_count)):
            raise ValueError('requires wide reference')
        code[va] = pe.buf[va-pe.base:i.next_ip-pe.base]
        if i.is_ip_rel_memory_operand:
            addr = i.memory_displacement
            width = next((size(i,j) for j in range(i.op_count) if i.op_kind(j)==K.MEMORY), 1)
            for page in range(addr & -PAGE, addr+max(1,width), PAGE):
                offset = page-pe.base
                if 0 <= offset <= len(pe.buf)-PAGE:
                    data[page] = bytes(pe.buf[offset:offset+PAGE])
                    if pe.executable(page):
                        readonly.add(page)
    vm = Interpreter(code, data, readonly=readonly)
    instructions = f.code if any(map(nds, f.code.values())) else None
    for seed in range(count):
        state = vector(f.start, seed, data)
        yield state, vm.run(state, instructions)
