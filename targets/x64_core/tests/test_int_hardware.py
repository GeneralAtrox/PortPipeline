"""Feed identical encodings to MASM and both x64 C emitters."""
from pathlib import Path
import re
import subprocess

from iced_x86 import Code, Decoder, OpKind as K, Register as R, RegisterExt as Reg
from test_isa_matrix import encode, gate
from x64.decode import name, size
from x64.lift import operation, translate
from winx64.discover import Function

COUNTS = (0, 1, 7, 8, 9, 15, 16, 17, 31, 32, 63, 64, 65, 255)
BMI = set('ANDN BEXTR BLSI BLSMSK BLSR BZHI MULX PDEP PEXT RORX SARX SHLX SHRX'.split())
VECTOR = re.compile(r'PACK(?:US|SS)(?:WB|DW)|P(?:ADD|SUB)U?S[BW]|PMADD(?:WD|UBSW)|'
                    r'PMUL(?:HW|HUW|HRSW|LD)|PSADBW|PS(?:LL|RL|RA)V?(?:[WDQ]|DQ)|'
                    r'PSHUFB|PERM(?:D|Q|PS|PD|ILPS|ILPD|2I128|2F128)|PMOVMSKB|PTEST')


def scalar():
    for w, prefix, mem in ((8, '', '41'), (16, '66', '6641'), (32, '', '41'), (64, '48', '49')):
        wide = int(w != 8)
        # AL..RAX vs CL..RCX, with distinct DL..RDX for CMPXCHG.
        for op in (0, 8, 16, 24, 32, 40, 48, 56, 0x84, 0x86):
            yield prefix+f'{op+wide:02x}c8'
        for ext in range(8):
            yield prefix+f'{(0xfe if ext<2 else 0xf6)+wide:02x}{0xc0+8*ext+(ext>=4):02x}'
        for ext in (0, 1, 2, 3, 4, 5, 7):
            mod = f'{0xc0+8*ext:02x}'
            yield prefix+f'{0xd2+wide:02x}'+mod
            yield prefix+f'{0xd0+wide:02x}'+mod
            for n in (0, 1, 2, w, w+1, 255):
                yield prefix+f'{0xc0+wide:02x}'+mod+f'{n:02x}'
        for op in (0xb0, 0xc0):
            ins = f'0f{op+wide:02x}'
            yield prefix+ins+'ca'
            yield prefix+ins+'c0'
            for lock in ('', 'f0'):
                yield lock+mem+ins+'08'
        yield mem+f'{0x86+wide:02x}08'
        if not wide:
            continue
        for op in ('0fafc1', '6bc180', '6bc17f', '0fbcc1', '0fbdc1', '0fa5d0', '0fadd0'):
            yield prefix+op
        for op in ('0fa4d0', '0facd0'):
            for n in COUNTS:
                yield prefix+op+f'{n:02x}'
        for op in ('bc', 'bd', 'b8'):
            yield 'f3'+prefix+'0f'+op+'c1'
        for op in ('a3', 'ab', 'b3', 'bb'):
            yield prefix+'0f'+op+'c8'
            yield mem+'0f'+op+'08'
            if op != 'a3':
                yield 'f0'+mem+'0f'+op+'08'
    yield 'f0490fc708'
    yield '490fc708'
    # High-byte sources/destinations, including overlapping register writes.
    yield from ('00cc', '10e0', '18c4', '0fc0c4', '0fb0cc', '86e0')


def cases():
    for raw in scalar():
        yield bytes.fromhex(raw), False
    for key, code in vars(Code).items():
        if not key.isupper():
            continue
        op = key.removeprefix('VEX_').split('_')[0]
        vector = bool(VECTOR.fullmatch(op.removeprefix('V')) and ('XMM' in key or 'YMM' in key))
        if not vector and not (key.startswith('VEX_') and op in BMI):
            continue
        raw = encode(code, False)
        if op == 'MULX':
            raw = raw[:-1]+bytes([raw[-1] | 1])  # RBX times implicit RDX
        if 'IMM8' in key:
            for n in (COUNTS if op.startswith(('PS', 'VPS', 'RORX')) else (0, 0x31, 0xe4, 255)):
                yield raw[:-1]+bytes([n]), vector
        else:
            yield raw, vector


ASM = """
native{j} PROC FRAME
    push rbx
    .pushreg rbx
    .endprolog
    mov r9,rcx
    mov rax,[r9]
    mov rcx,[r9+8]
    mov rdx,[r9+16]
    mov rbx,[r9+24]
    lea r8,[r9+208]
    vmovdqu ymm0,ymmword ptr [r9+32]
    vmovdqu ymm1,ymmword ptr [r9+64]
    vmovdqu ymm2,ymmword ptr [r9+96]
    push qword ptr [r9+128]
    popfq
    db {data}
    pushfq
    pop qword ptr [r9+128]
    mov [r9],rax
    mov [r9+8],rcx
    mov [r9+16],rdx
    mov [r9+24],rbx
    vmovdqu ymmword ptr [r9+32],ymm0
    vmovdqu ymmword ptr [r9+64],ymm1
    vmovdqu ymmword ptr [r9+96],ymm2
    vzeroupper
    pop rbx
    ret
native{j} ENDP
"""


def generate(folder):
    asm, definitions, table = [], [], []
    for j, (raw, vector) in enumerate(cases()):
        i = Decoder(64, raw, ip=0x1000).decode()
        assert not i.is_invalid and i.len == len(raw), raw.hex()
        # The native routine only seeds these registers and a bounded RAM
        # window. Never let an accidental ModRM change target RSP or the ABI.
        for pos in range(i.op_count):
            if i.op_kind(pos) == K.REGISTER:
                r = Reg.full_register(i.op_register(pos))
                assert r in (R.RAX, R.RCX, R.RDX, R.RBX, R.ZMM0, R.ZMM1, R.ZMM2), i
            elif i.op_kind(pos) == K.MEMORY:
                assert i.memory_base == R.R8 and not i.memory_index and not i.memory_displacement, i
        asm.append(ASM.format(j=j, data=','.join(f'0{x:02x}h' for x in raw)))
        definitions.append(f'extern void native{j}(State*);')
        definitions.append(f'void plain{j}(X64Cpu *c){{ {operation(i)} }}')
        framed = translate(Function(i.ip, 'int', {i.ip:i}), threaded=True, static=lambda *_: None)
        definitions.append(framed.replace('x64_1000(', f'frame{j}('))
        m = name(i)
        mode = 'SIMD' if vector else 'SCALAR'
        if m.upper() in BMI and i.op_count == 3 and m != 'rorx':
            mode = 'BMI'
        elif m in ('div', 'idiv'):
            mode = 'DIVIDE'
        elif m.startswith('bt') and i.op0_kind == K.MEMORY:
            mode = 'INDEX'
        elif m.startswith('cmpxchg'):
            mode = 'COMPARE'
        elif m in ('shl','shr','sar','rol','ror','rcr','rcl','shld','shrd'):
            mode = 'SHIFT'
        mask = gate.mask(Function(i.ip, 'int', {i.ip:i})) & 0x8d5
        count = i.immediate8 if i.op_kind(i.op_count-1) == K.IMMEDIATE8 else 256
        table.append(f'{{"{i} [{raw.hex()}]",native{j},plain{j},frame{j},{mode},{8*size(i,0)},{mask},{count}}},')
    (folder/'native.asm').write_text('.code\n'+''.join(asm)+'end\n')
    (folder/'cases.inc').write_text('\n'.join(definitions+['static const Case cases[]={', *table, '};']))
    assert len(table) == 1100
    return len(table)


def test_hardware_integer(tmp_path):
    print(generate(tmp_path), 'integer encodings', flush=True)
    src = Path(__file__).with_name('int_hardware.c')
    vc = gate.VS/'Auxiliary/Build/vcvars64.bat'
    for compiler in gate.COMPILERS:
        clang = compiler == 'clang-cl'
        tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if clang else 'cl'
        ver = '14.44' if clang else compiler
        setup = f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={ver} >nul && '
        for opt in ('O2', 'O1'):
            print(compiler, opt, flush=True)
            cmd = (setup+'ml64 /nologo /c native.asm && '
                   f'"{tool}" /nologo /TC /std:c11 /arch:AVX2 /fp:strict /W4 /WX /{opt} '
                   f'/I. /I"{gate.RUNTIME}" "{src}" /Fe:integer.exe /link native.obj')
            subprocess.run(cmd, cwd=tmp_path, shell=True, check=True, timeout=180)
            subprocess.run([tmp_path/'integer.exe'], cwd=tmp_path, check=True, timeout=120)
