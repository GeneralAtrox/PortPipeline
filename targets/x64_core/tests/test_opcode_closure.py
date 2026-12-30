"""Long-mode counter branches, endian stores, MMX and executable constants."""
from pathlib import Path
from struct import pack
import sys
from types import SimpleNamespace

import pytest
from iced_x86 import Decoder
from unicorn.x86_const import UC_X86_REG_CS

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE.parent/'win64_x64'))
import validate as gate
from unicorn64 import ARENA, Interpreter, PAGE, State, STOP, reference, vector
from winx64.discover import Function

BASE = 0x1409b4000
PC = BASE+0x2e1
CONST = BASE+0xb40


def function(pc, raw):
    return Function(pc, 'test', {i.ip:i for i in Decoder(64, raw, ip=pc)})


def executable_slice(tail=b'\xc3', opcode=bytes.fromhex('f30f6f05'), address=CONST):
    buf = bytearray([0xcc])*(2*PAGE)
    raw = opcode + pack('<i', address-PC-len(opcode)-4) + tail
    buf[PC-BASE:PC-BASE+len(raw)] = raw
    buf[address-BASE:address-BASE+16] = bytes(range(16))
    image = SimpleNamespace(base=BASE, buf=bytes(buf), executable=lambda a: True)
    return function(PC,raw), image


def test_reject_unselected_executable_bytes():
    # A direct jump into a real RET outside the slice would otherwise pass.
    f, image = executable_slice(b'\xeb\x00')
    pos = max(f.code.values(), key=lambda i:i.ip).next_ip-BASE
    image.buf = image.buf[:pos]+b'\xc3'+image.buf[pos+1:]
    with pytest.raises(ValueError, match='external transfer'):
        next(reference(f,image,1))
    f, image = executable_slice(opcode=bytes.fromhex('f30f7f05'))
    with pytest.raises(ValueError, match='WRITE_PROT'):
        next(reference(f,image,1))


def test_executable_constant_across_pages():
    f, image = executable_slice(address=BASE+PAGE-8)
    initial, expected = next(reference(f,image,1))
    assert initial.pages[BASE] == image.buf[:PAGE]
    assert initial.pages[BASE+PAGE] == image.buf[PAGE:]
    assert expected.xmm[0] == int.from_bytes(bytes(range(16)),'little')


COUNTS = (0,1,2,0xffffffff,1<<32,(1<<32)+1,(1<<63)+2,(1<<64)-1)
TRANSFERS = ('0fc301','480fc301','660f38f001','0f38f001','480f38f001',
             '660f38f101','0f38f101','480f38f101')
MMX = ('0fdb01','0fdbc1','0feb01','0febc1','0ffc01','0ffcc1',
       '0f71d00b','0f71f005','0f72d001','0f72f01f','0f73f003',
       '0fd1c1','0ff101','0fd201','0ff2c1','0ff301','0f71f010','0f73f040',
       '0fe9c1','0fe901','0ff5c1','0ff501','0ff5c0',
       'f20fd6c1','0ffec1','0ffe01','0f72e000','0f72e01f','0f72e0ff','0fe2c1',
       '0fe201','0ff6c1','0ff601','0f70c11b','0f700193','0f70c0ff','0fc5c1fe','480fc5c1ff')


def cases():
    for opcode in ('8c4938','668cc8','8cc8','488cc8'):
        yield 'selector', opcode
    for opcode in TRANSFERS:
        yield 'transfer', opcode
    for opcode in ('e2','67e2','e3','67e3'):
        # Only fallthrough executes MOV EAX,7. Neither path writes status bits.
        yield 'branch', opcode+'05 b807000000'
    for opcode in MMX:
        # Expose the physical MMX result to the full-register Unicorn judge.
        yield 'mmx', '480f6ec0 480f6eca '+opcode+('' if '0fc5' in opcode else ' 480f7ec0')
    for opcode in ('0f01fa','0f01fb','0f01fa 0f01fb'):
        yield 'wait', opcode


def test_slice_matrix(tmp_path):
    group = []
    with (tmp_path/'vectors.bin').open('wb') as stream:
        f, image = executable_slice()
        group.append(f)
        for initial, expected in reference(f,image,len(COUNTS)):
            assert initial.pages[BASE] == expected.pages[BASE] == image.buf[:PAGE]
            assert expected.xmm[0] == int.from_bytes(bytes(range(16)),'little')
            gate.record(stream,0,0xffffffff,initial,expected)
        for idx,(kind,opcode) in enumerate(cases(),1):
            pc = BASE+idx*PAGE
            raw = bytes.fromhex(opcode+' c3')
            f = function(pc,raw)
            group.append(f)
            vm = Interpreter({pc:raw},{})
            if kind=='selector':
                vm.vm.reg_write(UC_X86_REG_CS,0x33)
            for seed,count in enumerate(COUNTS):
                v = vector(pc,seed,{})
                v.regs[17] |= (seed*0x485) & 0xcd5
                v.regs[1] = count if kind=='branch' else ARENA+0x803
                v.regs[2] = count
                if kind=='wait':
                    # Immediate wake, then the synthetic RET.
                    out = State(v.regs.copy(),v.xmm.copy(),v.pages.copy())
                    out.regs[4] += 8
                    out.regs[16] = STOP
                else:
                    out = vm.run(v)
                if kind=='branch':
                    n = count % (1<<32) if opcode.startswith('67') else count
                    decrement = 'e2' in opcode
                    if decrement:
                        n = (n-1) % (1<<(32 if opcode.startswith('67') else 64))
                    assert out.regs[1] == (n if decrement else count)
                    assert out.regs[0] == (v.regs[0] if bool(n)==decrement else 7)
                assert out.regs[17] == v.regs[17]
                gate.record(stream,idx,0xffffffff,v,out)
    gate.run_judge(tmp_path,group,len(group)*len(COUNTS))


def test_optional_intrinsic_targets(tmp_path):
    # Existing intrinsics can share a newly translated MOVNTI body.
    bodies = []
    for j,(raw,features) in enumerate((('660f38dcc1','aes'), ('660f3a44c100','pclmul'),
                                      ('660f38ddc1 660f3a44c100','aes,pclmul'))):
        f = function(PC+j*PAGE,bytes.fromhex(raw+' 0fc301 c3'))
        body = gate.translate(f)
        assert body.startswith(f'X64_TARGET("{features}") ')
        bodies.append(body)
    assert 'X64_TARGET' not in gate.translate(function(PC,b'\xc3'))
    src = tmp_path/'optional.c'
    src.write_text('#include "x64_cpu.h"\n'+'\n'.join(bodies)+'\nint main(void){return 0;}\n')
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[src])
