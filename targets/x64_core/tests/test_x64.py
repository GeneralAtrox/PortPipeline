"""Check long-mode decoding, independent oracles and compiled C state transitions."""
from pathlib import Path
import sys
import subprocess

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE/'translator'), str(CORE.parent/'win64_x64')]
from x64.decode import decode, name, Invalid, R
from x64.audit import sweep
from x64.lift import translate, Refusal
from unicorn64 import Interpreter, vector, ARENA
from x64ref import Machine
import validate as gate
from winx64.discover import Function

BASE = 0x180001000


@pytest.mark.parametrize('raw,m', [
    ('4d89c8', 'mov'), ('4863c1', 'movsxd'), ('40b404', 'mov'),
    ('49b81122334455667788', 'mov'), ('f3450f58f7', 'addss'),
    ('660f3800c1', 'pshufb'), ('660f3a0fc108', 'palignr'),
    ('c5f858c1', 'vaddps'), ('c4e27900c1', 'vpshufb'),
    ('65488b042558000000', 'mov'), ('488b05e0ffffff', 'mov'),
    ('50', 'push'), ('58', 'pop'), ('e800000000', 'call'), ('c3', 'ret'),
    ('48a11234567890abcdef', 'mov'), ('660f2f0500000000', 'comisd')])
def test_decoder(raw, m):
    buf = bytes.fromhex(raw)
    i = decode(buf, 0, BASE)
    assert name(i) == m and i.len == len(buf)
    assert not sweep(buf, BASE, {BASE: i})[0]
    if m in ('push', 'pop', 'call', 'ret'):
        assert abs(i.stack_pointer_increment) == 8
    if i.memory_base == R.RIP and raw.startswith('48'):
        assert i.memory_displacement == BASE+7-32


@pytest.mark.parametrize('raw', ['60', '61', '06', '1f', 'd400', '40', '48b811', 'c5', '0f38'])
def test_invalid_long_mode(raw):
    with pytest.raises(Invalid):
        decode(bytes.fromhex(raw))


def function(raw, base=BASE):
    buf = bytes.fromhex(raw+' c3')
    f = Function(base, 'test')
    pos = 0
    while pos < len(buf):
        i = decode(buf, pos, base+pos)
        f.code[i.ip] = i
        pos += i.len
    return f, buf


def test_unsupported_and_planted_error():
    f, buf = function('0f32')
    with pytest.raises(Refusal):
        translate(f)
    issues, _ = sweep(b'\x90'+buf[1:], BASE, f.code)
    assert sum(issues.values()) == 1


@pytest.mark.parametrize('raw', [
    '4889c8 4801d0', '4889c8 4811d0', '4889c8 4819d0', '4889c8 48f7da',
    '4889c8 48f7e2', '4889c8 48f7ea', '4889c8 4831d2 49f7f0',
    '4889c8 4899 49f7f8', '4889c8 6631d0 b412', '4863c1 0f9cc2',
    '4839ca 480f4cca', '488d4491f0', '4889c8 48ffc0', '4889c8 48ffc8'])
def test_integer_oracles(raw):
    f, buf = function(raw)
    vm = Interpreter({BASE: buf}, {})
    for j, n in enumerate([0, 1, 255, (1 << 63)-1, 1 << 63, (1 << 64)-1]):
        v = vector(BASE, j, {})
        v.regs[1:3] = [n, 1 if j % 2 else (1 << 64)-1]
        v.regs[8] = 3
        v.regs[17] |= 1
        expected = vm.run(v)
        got = Machine(v).run(f)
        assert got.r[:17] == expected.regs[:17]
        assert not (got.r[17] ^ expected.regs[17]) & gate.mask(f)


CASES = [
    '4889c8 48f7e2', '4889c8 48f7ea', '4889c8 4831d2 49f7f0',
    '4889c8 4899 49f7f8', '4889c8 48c1e003 48d1f8 48d1c8',
    '4889c8 4801d0 4811ca 4819c8', '4889c8 6601d0 b4ff 89c0',
    '480fbae009 480fbaf808 480f42c1 0f92c2',
    'f0480fc111', 'f0480fb111', 'f048830101', '488711',
    'f3450f58f7 66450f59fe 450f58f7', '660fefc1 660ffec1',
    'f2480f2ac1 f2480f2cc0', 'd9e8 d9e8 dec1 dd19 488b01',
    '488b442428 4803442430', '480fafd1 488d4411fe', 'f0480fc709']


@pytest.mark.skipif(not gate.VS.exists(), reason='requires Windows toolchains')
def test_compiled_slices_and_planted_fault(tmp_path):
    source = tmp_path/'cases.c'
    bodies, symbols = [], []
    with (tmp_path/'data').open('wb') as stream:
        for idx, raw in enumerate(CASES):
            pc = BASE+idx*4096
            f, buf = function(raw, pc)
            bodies.append(translate(f))
            symbols.append(f'x64_{pc:x}')
            vm = Interpreter({pc: buf}, {})
            for j in range(6):
                state = vector(pc, j, {})
                state.regs[8] = 3
                if idx in (8, 9, 10, 11, 15, 18):
                    state.regs[1] = ARENA+0x800
                else:
                    state.regs[1] = [0, 1, 2**32, 2**63-1, 2**63, 2**64-1][j]
                state.regs[2] = 2**64-3
                if idx == 18 and j % 2:
                    state.regs[2] = int.from_bytes(state.pages[ARENA][0x808:0x810], 'little')
                if idx in (9, 18) and j % 2:
                    state.regs[0] = int.from_bytes(state.pages[ARENA][0x800:0x808], 'little')
                gate.record(stream, idx, gate.mask(f), state, vm.run(state))
    source.write_text('#include "x64_cpu.h"\n'+'\n'.join(bodies)+
                      '\nvoid (*const slices[])(X64Cpu*)={'+','.join(symbols)+'};\n'+
                      f'const u32 slice_count={len(symbols)};\n')
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path, compiler, [source, gate.RUNTIME/'judge.c',
                       *(gate.SHARED/f'xb_x87{x}.c' for x in ('', '_conv', '_num'))])
        data = bytearray((tmp_path/'data').read_bytes())
        exe = tmp_path/'judge.exe'
        subprocess.run([exe], input=data, check=True)
        # First expected RAX follows index, mask, state, page count and four pages.
        data[8+672+4+4*(8+4096)] ^= 1
        fault = subprocess.run([exe], input=data, capture_output=True)
        assert fault.returncode == 1 and b'1 FAIL' in fault.stdout
