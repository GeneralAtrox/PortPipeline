"""Admission and alias handling for SSE/VEX register regions."""
from collections import Counter
import re

from iced_x86 import EncodingKind
from .decode import K, Reg, name, number
from .packed import BINARY, UNARY

MOVES = set('movss movsd movups movaps movdqu movdqa movupd movapd movq movd'.split())
PURE = MOVES | BINARY.keys() | UNARY.keys() | set((
    'movhlps movlhps movddup movshdup movsldup shufps shufpd permps permd '
    'pslldq psrldq pslld psllw psllq psrlw psrld psrlq psraw psrad '
    'inserti128 insertf128 extracti128 extractf128').split())
FP = {op+suffix for suffix in ('ss','sd','ps','pd')
      for op in ('add','sub','mul','div','sqrt','min','max','cmp','round')}
FP.update(op+order+suffix for op in ('fmadd','fmsub','fnmadd','fnmsub','fmaddsub','fmsubadd')
          for order in ('132','213','231') for suffix in ('ss','sd','ps','pd'))


def vector_op(i, *, checked=False):
    """Only explicit destinations. Exclude MMX, strings, masks and sparse maps.
    Checked regions also guard against unmasked guest floating exceptions.
    """
    if not (Reg.is_xmm(i.op0_register) or Reg.is_ymm(i.op0_register)):
        return False
    if i.encoding not in (EncodingKind.LEGACY, EncodingKind.VEX) or i.has_lock_prefix:
        return False
    op = name(i).removeprefix('v')
    if op not in PURE and not (checked and op in FP):
        return False
    return (not i.rflags_read and not i.rflags_modified and
            all(i.op_kind(j) in (K.REGISTER, K.IMMEDIATE8) for j in range(i.op_count)))


SLOT = re.compile(r'c->ymm\[(\d+)\]')
FIELD = re.compile(r'c->ymm\[(\d+)\]\.(\w+(?:\[\d+\])?)(=?)')


def promote(init, body, flush, loop):
    """Single-width locals avoid MSVC union spills. For mixed widths and
    partial writes keep the whole aliased object and canonical lane updates.
    """
    text = '\n'.join(body)
    counts = Counter(SLOT.findall(text))
    hot = {r for r,n in counts.items() if loop or n>1}
    if not hot:
        return init, body, flush
    fields = {r:set() for r in hot}
    dirty = set()
    for r,member,assign in FIELD.findall(text):
        if r in hot:
            fields[r].add(member)
            if assign or member=='d':
                dirty.add(r)
    for r in counts:
        if r not in hot:
            continue
        src, local = f'c->ymm[{r}]', f'vx{r}'
        uses = fields[r]-{'b'}
        if uses in ({'xmm'}, {'wide'}, {'xmm','q[0]'}) and src+'.q[0]=' not in text:
            width = 32 if 'wide' in uses else 16
            dest = src+('.wide' if width==32 else '.xmm')
            init.append(f'__m{width*8}i {local}={dest};')
            text = text.replace(dest,local).replace(src+'.q[0]',f'(u64)_mm_cvtsi128_si64({local})')
            if r in dirty:
                flush.append(f'{dest}={local};')
            # Every path through a region executes the same writes. No
            # intervening read can see the cleared bytes in this case.
            clear = f'memset({src}.b+{width},0,{64-width});'
            if clear in text:
                text = text.replace(clear,'')
                flush.append(clear)
        else:
            init.append(f'X64Vector {local}={src};')
            text = text.replace(src,local)
            if r in dirty:
                flush.append(f'{src}={local};')
    return init, text.split('\n'), flush

def packed_prefix(seq, loop):
    """Batch disjoint in-place dword XORs. Leave at least one scalar
    iteration to produce the exact final XMM lanes, pointer and flags.
    """
    if len(seq)!=5 or name(loop)!='jne' or [name(i) for i in seq]!=[
            'movss','xorps','movss','add','cmp']:
        return []
    load,op,store,step,test = seq
    ptr,limit = load.memory_base,test.op1_register
    if (load.op1_kind!=K.MEMORY or store.op0_kind!=K.MEMORY or load.memory_index
            or load.memory_displacement!=store.memory_displacement
            or load.op0_register!=op.op0_register or op.op0_register!=store.op1_register
            or op.op1_kind!=K.REGISTER or op.op1_register==op.op0_register
            or step.op0_register!=ptr or step.op1_kind==K.REGISTER or step.immediate(1)!=4
            or test.op0_register!=ptr or not Reg.is_gpr64(limit) or limit==ptr):
        return []
    # window() already proved equal 64-bit addressing, no tick/map observers
    # and space for the first access. Validate the complete run before batching.
    base = f'g{number(ptr)}'
    return [f'u64 remaining=g{number(limit)}-{base};',
            'if(!view.dirty && remaining>=20 && !(remaining&3) && remaining<=view.length-off){',
            'u64 bulk=(remaining-4)&~15ull;',
            f'__m128i mask=_mm_shuffle_epi32(vx{Reg.number(op.op1_register)},0);',
            'for(u64 j=0;j<bulk;j+=16){',
            '__m128i data=_mm_loadu_si128((const __m128i*)(ram+off+j));',
            '_mm_storeu_si128((__m128i*)(ram+off+j),_mm_xor_si128(data,mask));',
            '}',f'{base}+=bulk; off+=bulk;', '}']
