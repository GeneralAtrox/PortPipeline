"""Lane-local shuffles and vector-wide permutations, before masking the result."""
from .decode import K

SHUFFLES = {
    m:w for w,ms in [
        (4,'vunpcklps vunpckhps vpunpckldq vshufps vmovshdup vpermi2ps vpermi2d vpermd vpermps vpunpckhdq vshufi32x4'),
        (8,'vunpcklpd vunpckhpd vshufpd vshuff64x2 vshufi64x2 vpermpd vpermq vpermi2pd vpermt2pd vpunpcklqdq vpunpckhqdq vmovddup')
    ] for m in ms.split()
}


def shuffle(i,m,lhs,rhs,dst,count,imm):
    w = SHUFFLES[m]
    field = 'd' if w==4 else 'q'

    def left(idx):
        return f'{lhs}.{field}[{idx}]'

    def right(idx):
        return f'{rhs}.{field}[{0 if i.is_broadcast else idx}]'

    if 'unpck' in m:
        lanes = 16//w
        start = lanes//2 if 'unpckh' in m else 0
        idx = f'(j&~{lanes-1}u)+{start}+((j%{lanes})>>1)'
        return f'(j&1)?{right(idx)}:{left(idx)}'
    if m=='vmovshdup':
        return right('j|1')
    if m=='vshufps':
        idx = f'(j&~3u)+(({imm}u>>(2*(j&3)))&3)'
        return f'(j&2)?{right(idx)}:{left(idx)}'
    if m=='vshufpd':
        idx = f'(j&~1u)+(({imm}u>>j)&1)'
        return f'(j&1)?{right(idx)}:{left(idx)}'
    if m in ('vshuff64x2','vshufi64x2','vshufi32x4'):
        lanes = 16//w
        blocks = count//lanes
        bits = 1 if blocks==2 else 2
        idx = f'((({imm}u>>({bits}*(j/{lanes})))&{blocks-1})*{lanes})+(j&{lanes-1})'
        return f'j>={count//2}?{right(idx)}:{left(idx)}'
    if m=='vmovddup':
        return right('j&~1u')
    if m in ('vpermpd','vpermq','vpermd','vpermps'):
        if i.op2_kind==K.IMMEDIATE8:
            return right(f'(j&~3u)+(({imm}u>>(2*(j&3)))&3)')
        return right(f'{left("j")}&{count-1}')
    if m.startswith(('vpermi2','vpermt2')):
        if m.startswith('vpermt2'):
            dst,lhs = lhs,dst
        key = f'{dst}.{field}[j]'
        pos = f'{key}&{count-1}'
        return f'({key}&{count})?{right(pos)}:{left(pos)}'
    raise AssertionError(m)
