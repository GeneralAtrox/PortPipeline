"""Independent Capstone oracle for the reachable instruction set."""
from collections import Counter
from capstone import Cs, CS_ARCH_X86, CS_MODE_64, CS_OP_MEM
from iced_x86 import MemorySizeExt
from .decode import K, MASK, name, memory, size


def mnemonic(i, c):
    m = c.mnemonic.split()[-1]
    if m == 'movabs':
        return 'mov'
    if name(i) in ('cmpps', 'cmpss', 'cmppd', 'cmpsd') and m.startswith('cmp') and m.endswith(name(i)[-2:]):
        return name(i)
    return m


def compare(i, c, normalized=None):
    if c is None:
        return 'capstone-invalid'
    if i.len != c.size:
        return 'length'
    if name(i) != mnemonic(i, c):
        return 'mnemonic'
    actual = [o for o in c.operands if o.type == CS_OP_MEM]
    if any(K.MEMORY_SEG_SI <= i.op_kind(j) < K.MEMORY for j in range(i.op_count)):
        return implicit(i, c, actual)
    expected = [j for j in range(i.op_count) if i.op_kind(j) == K.MEMORY]
    if len(actual) != len(expected):
        return 'memory-count'
    if expected != [j for j, o in enumerate(c.operands) if o.type == CS_OP_MEM]:
        return 'memory-position'
    for j, op in zip(expected, actual):
        m = op.mem
        seg = c.reg_name(m.segment)
        idx = c.reg_name(m.index)
        if idx in ('riz', 'eiz'):
            idx = None
        addr = (seg if seg in ('fs', 'gs') else None, c.reg_name(m.base),
                idx, m.scale if idx else 1, m.disp & MASK)
        if memory(i) != addr:
            return 'address'
        # Capstone 5 prints COMISD m64 as xmmword (66 0f 2f /r).
        width = 8 if name(i) == 'comisd' and op.size == 16 else op.size
        if width != op.size and normalized is not None:
            normalized['comisd m64'] += 1
        if name(i) not in ('lea', 'nop') and size(i, j) and size(i, j) != width:
            return 'width'
    return None


def implicit(i, c, ops):
    bases = ['si', 'esi', 'rsi', 'di', 'edi', 'rdi', 'di', 'edi', 'rdi']
    want = [bases[i.op_kind(j)-K.MEMORY_SEG_SI] for j in range(i.op_count)
            if K.MEMORY_SEG_SI <= i.op_kind(j) < K.MEMORY]
    if want != [c.reg_name(o.mem.base) for o in ops]:
        return 'implicit-address'
    for o in ops:
        if o.mem.index or o.mem.disp or o.size != MemorySizeExt.size(i.memory_size):
            return 'implicit-width'


def sweep(buf, base, instructions, normalized=None):
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    issues = Counter()
    examples = {}
    for va, ins in instructions.items():
        pos = va-base
        other = next(md.disasm(buf[pos:pos+15], va, 1), None)
        error = compare(ins, other, normalized)
        if error:
            key = (error, name(ins), other.mnemonic if other else '-')
            issues[key] += 1
            examples.setdefault(key, (hex(va), str(ins), str(other)))
    return issues, examples
