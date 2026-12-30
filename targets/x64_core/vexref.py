"""Independent Unicorn lane oracle for VEX.NDS.

Unicorn 2.1.4 decodes vmulss xmm1,xmm0,xmm0 as xmm1 *= xmm0. A second
VM evaluates the corresponding two-input SSE operation on snapshots.
Original guest instructions and memory remain unchanged.
"""
from functools import lru_cache
from iced_x86 import Code, Encoder, EncodingKind, Instruction, Register as R
from unicorn import Uc, UC_ARCH_X86, UC_MODE_64, UC_QUERY_PAGE_SIZE, x86_const as reg
from x64.decode import name, K, Reg, number, size, MASK

CODES = {v:k for k,v in vars(Code).items() if k.startswith('VEX_V')}
BASE = 0x1000


# On Windows Unicorn 2.1.4 reserves its TCG buffer and commits the first
# pages in code_gen_buffer_handler on first use. Let pytest isolate just
# this lazy initialization, before any guest operation or register access.
def initialize(vm):
    if vm.query(UC_QUERY_PAGE_SIZE) != 4096:
        raise RuntimeError("unexpected x86 page size")


def nds(i):
    return (i.encoding == EncodingKind.VEX and i.op_count >= 3 and Reg.is_xmm(i.op0_register)
            and Reg.is_xmm(i.op1_register) and i.op2_kind != K.IMMEDIATE8)


@lru_cache(maxsize=256)
def scratch(code, immediate):
    key = CODES[code][5:].replace('_XMM_XMM_', '_XMM_',1)
    if key.startswith(('MOVSS_', 'MOVSD_')):
        key = key[:5]+'_XMM_XMMM'+('32' if key.startswith('MOVSS') else '64')
    if key.startswith(('BLENDVPS','BLENDVPD','PBLENDVB')):
        key = key.removesuffix('_XMM')
    if not hasattr(Code,key):
        raise ValueError('no SSE reference '+key)
    op = getattr(Code,key)
    src = R.EAX if key.endswith('_RM32') else R.RAX if key.endswith('_RM64') else R.XMM2
    if key.endswith('_IMM8'):
        inst = Instruction.create_reg_reg_i32(op,R.XMM1,src,immediate)
    else:
        inst = Instruction.create_reg_reg(op,R.XMM1,src)
    encoder = Encoder(64)
    length = encoder.encode(inst,BASE)
    cpu = Uc(UC_ARCH_X86,UC_MODE_64)
    initialize(cpu)
    cpu.mem_map(BASE,4096)
    cpu.mem_write(BASE,encoder.take_buffer())
    return cpu,length,src


def evaluate(i, vm, regs, xmm):
    if name(i).startswith(('vfm','vfnm','vcmp','vperm','vpinsr')):
        raise ValueError('requires dedicated reference')
    imm = i.immediate8 if i.op_kind(i.op_count-1)==K.IMMEDIATE8 else 0
    cpu,length,src = scratch(i.code,imm)

    def get(k):
        r = i.op_register(k)
        if i.op_kind(k)==K.MEMORY:
            if i.memory_segment in (R.GS,R.FS):
                raise ValueError('segmented vector')
            a = i.memory_displacement
            for r,scale in ((i.memory_base,1),(i.memory_index,i.memory_index_scale)):
                if r and not Reg.is_ip(r):
                    a += vm.reg_read(regs[number(r)])*scale
            return int.from_bytes(vm.mem_read(a & MASK,size(i,k)),'little')
        if Reg.is_xmm(r):
            return vm.reg_read(xmm[Reg.number(r)])
        return vm.reg_read(regs[number(r)])

    cpu.reg_write(reg.UC_X86_REG_MXCSR,vm.reg_read(regs[18]))
    cpu.reg_write(reg.UC_X86_REG_XMM1,get(1))
    cpu.reg_write(reg.UC_X86_REG_XMM2 if src==R.XMM2 else reg.UC_X86_REG_RAX,get(2))
    if i.op_count==4 and i.op3_kind==K.REGISTER:
        cpu.reg_write(reg.UC_X86_REG_XMM0,get(3))
    cpu.emu_start(BASE,BASE+length,count=1)
    vm.reg_write(xmm[Reg.number(i.op0_register)],cpu.reg_read(reg.UC_X86_REG_XMM1))
    vm.reg_write(regs[18],cpu.reg_read(reg.UC_X86_REG_MXCSR))
    vm.reg_write(regs[16],i.next_ip)
