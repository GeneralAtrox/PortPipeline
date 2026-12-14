"""Build the MSVC single-step runner and a deterministic structured fixture.

Nearest existing: differential.py uses Musashi. These are mathematical
vectors, not hardware captures. The DIVU strata keep the divisor below
0x8000, so no trial has a shift carry. Division cases have defined NZVC.
Run in an empty scratch directory. Reuse the packed file and DLLs with
m68k_sst_check.exe vectors.bin off.dll on.dll after a build.
"""
from pathlib import Path
import random
import struct
import subprocess
import time

from build import build, CartInsn

KIT = Path(__file__).resolve().parent
OPS = {
    'move.b': 0x1000, 'move.w': 0x3000, 'move.l': 0x2000,
    'store.b': 0x1080, 'store.w': 0x3080, 'store.l': 0x2080,
    'load.b': 0x1010, 'load.w': 0x3010, 'load.l': 0x2010,
    'and.w': 0xc040, 'and.l': 0xc080, 'or.w': 0x8040, 'or.l': 0x8080,
    'add.w': 0xd040, 'add.l': 0xd080, 'sub.w': 0x9040, 'sub.l': 0x9080,
    'cmp.w': 0xb040, 'cmp.l': 0xb080, 'mulu': 0xc0c0, 'muls': 0xc1c0,
    'divu': 0x80c0, 'divs': 0x81c0,
}
SAMPLES = 128
MASK = 0xffffffff


def signed(n, bits):
    return ((n + (1 << (bits-1))) % (1 << bits)) - (1 << (bits-1))


def vector(rng, pc, op, name, source, dest, i):
    d = [rng.getrandbits(32) for _ in range(8)]
    a = [0xff8000+8*j for j in range(8)]
    sp = rng.getrandbits(32) & ~1
    sr = (0x2000 if i & 32 else 0) | (i & 31)
    value = final = rng.getrandbits(32)
    fn, _, size = name.partition('.')
    bits = {'b': 8, 'w': 16}.get(size, 32)
    mask = (1 << bits)-1
    addr = a[dest if fn == 'store' else source] & 65535
    if i < 8:
        d[source] = [0, 1, 0x7fff, 0x8000, 0xffff, 0x5555, 0xaaaaaaaa, MASK][i]
    if fn.startswith('div'):
        den = rng.randrange(1, 32768)
        q = rng.randrange(32768 if fn == 'divs' else 65536)
        num = den*q + rng.randrange(den)
        d[source] = (-den if fn == 'divs' and i & 1 else den) & MASK
        d[dest] = (-num if fn == 'divs' and i & 2 else num) & MASK

    def state(status, cycles=0):
        return struct.pack('<19IHH', *d, *a, pc+(2 if cycles else 0), sp, cycles, status, 0)

    before = state(sr)
    flags = sr & ~15
    x, y = d[source] & mask, d[dest] & mask
    result = x
    cycles = 4
    if fn == 'load':
        result = value >> (32-bits)
    if fn == 'store':
        final = (x << (32-bits)) | (value & (MASK >> bits))
    if fn in ('load', 'store'):
        cycles = 12 if bits == 32 else 8
    if fn in ('and', 'or'):
        result = x & y if fn == 'and' else x | y
        cycles = 8 if bits == 32 else 4
    if fn in ('add', 'sub', 'cmp'):
        diff = fn != 'add'
        result = y-x if diff else y+x
        carry = int(not 0 <= result <= mask)
        overflow = (y ^ result) & ((y ^ x) if diff else ~(y ^ x)) & (1 << (bits-1))
        if fn != 'cmp':
            flags = (flags & ~16) | (carry << 4)
        flags |= carry | (2 if overflow else 0)
        cycles = (6 if fn == 'cmp' else 8) if bits == 32 else 4
    if fn == 'mulu':
        result = (x & 65535)*(y & 65535)
        cycles = 38 + 2*(x & 65535).bit_count()
    if fn == 'muls':
        result = signed(x, 16)*signed(y, 16)
        sequence = f'{x & 65535:016b}0'
        cycles = 38 + 2*sum(a != b for a, b in zip(sequence, sequence[1:]))
    if fn in ('divu', 'divs'):
        if fn == 'divu':
            cycles = 136 - 2*(q >> 1).bit_count()
        else:
            base = {(False, False): 120, (False, True): 122,
                    (True, False): 126, (True, True): 124}
            cycles = base[y >= 2**31, x >= 2**31] + 2*(15-(q >> 1).bit_count())
            num, den = signed(y, 32), signed(x, 16)
            if (num < 0) != (den < 0):
                q = -q
        result = ((num-q*den) << 16) | (q & 65535)
        bits = 16  # NZ is based on quotient only
    result &= mask
    if fn not in ('store', 'cmp'):
        d[dest] = (d[dest] & ~mask) | result
    flags |= 8 if signed(result, bits) < 0 else 4 if not result % (1 << bits) else 0
    return before + state(flags, cycles) + struct.pack('<4I', op, addr, value, final)


def main():
    rng = random.Random(68000)
    ops = [(base | dest << 9 | src, name, src, dest)
           for name, base in OPS.items() for src in range(8) for dest in range(8)
           if not (name.startswith('div') and src == dest)]
    cases = []
    with Path('vectors.bin').open('wb') as f:
        f.write(struct.pack('<4sII', b'SST1', len(ops), SAMPLES))
        for j, (op, name, src, dest) in enumerate(ops):
            pc = 0x1000 + 8*j
            cases.append(CartInsn(bytes(pc)+op.to_bytes(2, 'big'), pc))
            for i in range(SAMPLES):
                f.write(vector(rng, pc, op, name, src, dest, i))
    for mode in ('off', 'on'):
        build(cases, mode+'.dll', True, nativise=mode)
    subprocess.run(['cl', '/nologo', '/O2', '/MT', '/W4', '/WX', '/std:c11',
                    '/D_CRT_SECURE_NO_WARNINGS', KIT/'m68k_sst_check.c'], check=True)
    start = time.perf_counter()
    subprocess.run([Path('m68k_sst_check.exe').resolve(), 'vectors.bin', 'off.dll', 'on.dll'],
                   check=True)
    print(f'fixture time {time.perf_counter()-start:.3f}s')


if __name__ == '__main__':
    main()
