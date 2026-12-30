"""C expressions for x64 integer operands and effective addresses."""
from .decode import K, R, Reg, number, size, MASK


class Refusal(Exception):
    pass


def lit(v):
    return f'0x{v & MASK:x}ull'


def gpr(r):
    if not Reg.is_gpr(r):
        raise Refusal('non-gpr')
    return f'c->r[{number(r)}]'


def high(r):
    return 8 if R.AH <= r <= R.BH else 0


def address(i, lea=False):
    parts = [lit(i.memory_displacement)]
    for r, scale in ((i.memory_base, 1), (i.memory_index, i.memory_index_scale)):
        if r and not Reg.is_ip(r):
            parts.append(f'{gpr(r)}*{scale}')
    result = '('+'+'.join(parts)+')'
    if any(Reg.is_gpr32(r) or r == R.EIP for r in (i.memory_base, i.memory_index)):
        result = f'(u32){result}'
    if not lea and i.memory_segment in (R.GS, R.FS):
        result = ('c->gs_base+' if i.memory_segment == R.GS else 'c->fs_base+') + result
    return '('+result+')'


def read(i, j):
    k = i.op_kind(j)
    if k == K.REGISTER:
        r = i.op_register(j)
        return f'(u64)(u{size(i,j)*8})({gpr(r)} >> {high(r)})'
    if k == K.MEMORY and 0 < size(i, j) <= 8:
        return f'xread(c,{address(i)},{size(i,j)})'
    if K.IMMEDIATE8 <= k <= K.IMMEDIATE32TO64:
        return lit(i.immediate(j))
    if k == K.NEAR_BRANCH64:
        return lit(i.near_branch_target)
    raise Refusal('operand')


def write(i, j, v, addr=None):
    n = size(i, j)
    if i.op_kind(j) == K.MEMORY and 0 < n <= 8:
        return f'xwrite(c,{addr or address(i)},{n},{v});'
    if i.op_kind(j) == K.REGISTER:
        r = i.op_register(j)
        return f'xput(&{gpr(r)},{8*n},{high(r)},{v});'
    raise Refusal('destination')
