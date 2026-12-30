"""Run the very bytes we lift on the host. No PE fixtures or soft FP reference."""
from pathlib import Path
import re
import subprocess

from iced_x86 import Code, Decoder
from test_isa_matrix import encode, gate
from x64.decode import name
from x64.lift import operation, translate
from winx64.discover import Function

# Only register forms. Registers are assigned by operand index in encode().
FORM = re.compile(r'V?(?:(?:U?COMIS[SD]|(?:CMP|ROUND|MIN|MAX|SQRT|RCP|RSQRT|ADD|SUB|MUL|DIV|'
                  r'HADD|HSUB|ADDSUB|DP|F(?:N?M(?:ADD|SUB)|MADDSUB|MSUBADD)(?:132|213|231))[SP][SD])'
                  r'|CVT(?:T?[SP][SD]2(?:SI|DQ|[SP][SD]|PH)|(?:SI|DQ|PH)2[SP][SD]))')


def cases():
    for key, code in vars(Code).items():
        if not key.isupper() or 'XMM' not in key and 'YMM' not in key:
            continue
        op = key.removeprefix('VEX_').split('_')[0]
        if not FORM.fullmatch(op):
            continue
        raw = encode(code, False)
        if 'IMM8' not in key:
            yield raw
            continue
        choices = range(32) if 'CMP' in op else (0, 0x12, 0x31, 0xff) if op in ('DPPS','DPPD','VDPPS','VDPPD') else range(16)
        for imm in choices:
            yield raw[:-1]+bytes([imm])


# R8 keeps the pointer across integer conversions from ECX/RCX and EDX/RDX.
# No stack adjustment at the potentially faulting instruction (leaf unwind).
ASM = """
native{j} PROC
    mov r8,rcx
    vmovdqu ymm0,ymmword ptr [r8]
    vmovdqu ymm1,ymmword ptr [r8+32]
    vmovdqu ymm2,ymmword ptr [r8+64]
    mov rax,qword ptr [r8+96]
    mov rcx,rax
    mov rdx,rax
    push 0ad7h
    popfq
    ldmxcsr [r8+104]
    db {data}
    stmxcsr [r8+104]
    pushfq
    pop r9
    mov [r8+108],r9d
    mov [r8+96],rax
    vmovdqu ymmword ptr [r8],ymm0
    vzeroupper
    ret
native{j} ENDP
"""


def stack_cases(asm, definitions):
    """The x87 stack has its own controls. Run each sequence with MXCSR varied independently."""
    table = []
    # Load two doubles, then compare, round, take a square root, or store an integer.
    for j, tail in enumerate(('dbf1', 'dbe9', 'd9fc dd5918', 'd9fa dd5918', 'df7918', 'dd4918')):
        raw = bytes.fromhex('dbe3 d96910 dd01 dd4108 '+tail)
        data = ','.join(f'0{x:02x}h' for x in raw)
        asm.append(f"""
stack{j} PROC
    fxsave [rdx]
    db {data}
    fnstsw word ptr [rcx+32]
    pushfq
    pop r9
    mov [rcx+36],r9d
    fxrstor [rdx]
    ret
stack{j} ENDP
""")
        definitions.append(f'extern void stack{j}(Stack *,void *);')
        body = ' '.join('{ '+operation(i)+' }' for i in Decoder(64, raw))
        definitions.append(f'void x87_{j}(X64Cpu *c){{ {body} }}')
        table.append(f'{{stack{j},x87_{j}}},')
    definitions.extend(['static const StackCase stack_cases[]={', *table, '};'])


def generate(folder):
    asm, definitions, table = [], [], []
    stack_cases(asm, definitions)
    for j, raw in enumerate(cases()):
        i = Decoder(64, raw, ip=0x1000).decode()
        assert not i.is_invalid and i.len == len(raw)
        asm.append(ASM.format(j=j, data=','.join(f'0{x:02x}h' for x in raw)))
        definitions.append(f'extern void native{j}(State*);')
        definitions.append(f'void plain{j}(X64Cpu *c){{ {operation(i)} }}')
        framed = translate(Function(i.ip, 'fp', {i.ip:i}), threaded=True, static=lambda *_: None)
        definitions.append(framed.replace('x64_1000(', f'frame{j}('))
        op = name(i).removeprefix('v')
        wide = op.endswith(('sd', 'pd')) if not op.startswith('cvt') else op.split('2')[0].endswith(('sd', 'pd'))
        ternary = int(i.op_count >= 3 and i.op2_register and not op.startswith(('fm','fnm')))
        # Overwrite all possible outputs except MXCSR. /fp:strict alone
        # has not always kept discarded signaling comparisons alive.
        dead = 'NULL'
        if i.op_count == 2 or i.immediate8 in (0, 3, 19):
            seq = {v.ip:v for v in Decoder(64, raw+bytes.fromhex('c5fdefc0 31c0'), ip=i.ip)}
            body = translate(Function(i.ip, 'dead', seq), threaded=True, static=lambda *_: None)
            dead = f'dead{j}'
            definitions.append(body.replace('x64_1000(', dead+'('))
        if name(i) == 'addss':
            definitions.append(f'#define FIXED_ADD {j}')
        table.append(f'{{"{i} [{raw.hex()}]",native{j},plain{j},frame{j},{dead},{int(wide)},{ternary}}},')
    assert len(table) == 788
    (folder/'native.asm').write_text('.code\n'+''.join(asm)+'end\n')
    (folder/'cases.inc').write_text('\n'.join(definitions+['static const Case cases[]={', *table, '};']))


def test_hardware_fp(tmp_path):
    generate(tmp_path)
    src = Path(__file__).with_name('fp_hardware.c')
    kernels = ' '.join(f'"{gate.SHARED}/xb_x87{suffix}.c"' for suffix in ('','_num','_conv','_trans'))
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
                   f'/I. /I"{gate.RUNTIME}" "{src}" {kernels} /Fe:fp.exe /link native.obj')
            subprocess.run(cmd, cwd=tmp_path, shell=True, check=True, timeout=180)
            subprocess.run([tmp_path/'fp.exe'], cwd=tmp_path, check=True, timeout=180)
