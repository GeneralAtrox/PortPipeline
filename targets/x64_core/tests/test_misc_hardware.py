"""Native, plain C and register-frame comparison for implicit operands and extensions."""
from pathlib import Path
import subprocess

from iced_x86 import Code, Decoder, OpKind as K, Register as R, RegisterExt as Reg
from test_isa_matrix import encode, gate
from x64.decode import name
from x64.lift import translate
from winx64.discover import Function


def scalar():
    yield from 'f0490fc708 490fc708 9e 9f 9c 9d 669c 669d d7 67d7 c9 66c9'.split()
    for level in (0, 1, 3, 33):
        for prefix in ('', '66'):
            yield prefix+f'c81000{level:02x}'
    for j in range(16):
        yield f'0f{0x90+j:02x}c0'
        for prefix in ('66', '', '48'):
            yield prefix+f'0f{0x40+j:02x}c1'
    for prefix,mem,wide in (('', '41', 0), ('66', '6641', 1), ('', '41', 1), ('48', '49', 1)):
        for op in (0, 8, 16, 24, 32, 40, 48):
            yield 'f0'+mem+f'{op+wide:02x}08'
        for op,mod in ((0xfe,0), (0xfe,8), (0xf6,16), (0xf6,24)):
            yield 'f0'+mem+f'{op+wide:02x}{mod:02x}'
        for op in (f'{0x86+wide:02x}',f'0f{0xc0+wide:02x}'):
            yield prefix+op+'c8'
            yield mem+op+'08'
            yield 'f0'+mem+op+'08'
        for op in (0xa4,0xa6,0xaa,0xac,0xae):
            for rep in ('','f3','f2'):
                for addr in ('','67'):
                    yield addr+rep+prefix+f'{op+wide:02x}'
        yield 'f2'+prefix+f'0f38{0xf0+wide:02x}c1'
        if not wide:
            continue
        for op in ('ab','b3','bb'):
            yield 'f0'+mem+'0f'+op+'08'
        for mod in ('28','30','38'):
            yield 'f0'+mem+'0fba'+mod+'ff'
        for op in ('0fc8','98','99','0f38f006','0f38f106'):
            yield prefix+op
        for op in ('b8','bc','bd'):
            yield 'f3'+prefix+'0f'+op+'c1'
        if prefix!='66':
            for pre in ('66','f3'):
                yield pre+prefix+'0f38f6c1'
    yield 'f2480f38f0c1'


def vector():
    for key,code in vars(Code).items():
        if not key.startswith(('AES','PCLMULQDQ','SHA1','SHA256','VEX_VAES','VEX_VPCLMULQDQ',
                               'VEX_VCVTPS2PH','VEX_VCVTPH2PS')) or 'KL_' in key:
            continue
        for memory in (False,True):
            raw = encode(code,memory)
            if key.startswith('SHA256RNDS2'):
                # Also keep the implicit XMM0 message distinct from the destination.
                yield raw[:-1].hex()+f'{raw[-1]|0x10:02x}'
            if 'IMM8' not in key:
                yield raw.hex()
                continue
            if 'CVTPS2PH' in key:
                controls = (*range(8),8,12,255)
            elif 'PCLMUL' in key:
                controls = (0,1,16,17,255)
            elif 'SHA1' in key:
                controls = range(4)
            else:
                controls = (0,1,0x1b,0xff)
            for imm in controls:
                yield raw[:-1].hex()+f'{imm:02x}'


# Stack instructions operate inside the native function's own scratch area.
# Save flags at the original RSP so PUSHF/ENTER results are never overwritten.
ASM = """
native{j} PROC FRAME
    push rbx
    .pushreg rbx
    push rsi
    .pushreg rsi
    push rdi
    .pushreg rdi
    push rbp
    .pushreg rbp
    sub rsp,256
    .allocstack 256
    .endprolog
    pushfq
    pop qword ptr [rsp+224]
    mov r9,rcx
    mov r11,rsp
    mov rax,[r9]
    mov rcx,[r9+8]
    mov rdx,[r9+16]
    mov rbx,[r9+24]
    mov rsi,[r9+48]
    mov rdi,[r9+56]
    mov r8,[r9+64]
    stmxcsr [r9+84]
    ldmxcsr [r9+80]
    {before}
    vmovdqu ymm0,ymmword ptr [r9+96]
    vmovdqu ymm1,ymmword ptr [r9+128]
    vmovdqu ymm2,ymmword ptr [r9+160]
    push qword ptr [r9+72]
    popfq
    {adjust}
    db {data}
    mov r10,rsp
    mov rsp,r11
    pushfq
    pop qword ptr [r9+72]
    push qword ptr [rsp+224]
    popfq
    stmxcsr [r9+80]
    ldmxcsr [r9+84]
    mov [r9],rax
    mov [r9+8],rcx
    mov [r9+16],rdx
    mov [r9+24],rbx
    mov [r9+48],rsi
    mov [r9+56],rdi
    mov [r9+64],r8
    vmovdqu ymmword ptr [r9+96],ymm0
    vmovdqu ymmword ptr [r9+128],ymm1
    vmovdqu ymmword ptr [r9+160],ymm2
    {after}
    vzeroupper
    add rsp,256
    pop rbp
    pop rdi
    pop rsi
    pop rbx
    ret
native{j} ENDP
"""


def copy_stack(src,dst):
    return '\n    '.join(f'vmovdqu ymm0,ymmword ptr [{src}+{off}]\n    '
                         f'vmovdqu ymmword ptr [{dst}+{off}],ymm0' for off in range(0,128,32))


def generate(folder):
    asm,definitions,table = [],[],[]
    for j,raw in enumerate(dict.fromkeys([*scalar(),*vector()])):
        data = bytes.fromhex(raw)
        i = Decoder(64,data,ip=0x1000).decode()
        assert not i.is_invalid and i.len==len(data),raw
        m = name(i)
        stack = m in ('pushf','popf','pushfq','popfq','enter','leave')
        before = adjust = after = ''
        if stack:
            before = copy_stack('r8','rsp+64')+'\n    lea rbp,[rsp+160]'
            adjust = 'lea rsp,[rsp+128]'
            after = ('mov [r9+32],r10\n    mov [r9+40],rbp\n    lea r10,[rsp+64]\n    '
                     'mov [r9+88],r10\n    '+copy_stack('rsp+64','r8'))
        for n in range(i.op_count):
            if i.op_kind(n)==K.MEMORY and m!='xlatb':
                assert i.memory_base in (R.R8,R.RSI) and not i.memory_index and not i.memory_displacement
            if i.op_kind(n)==K.REGISTER:
                assert Reg.full_register(i.op_register(n)) in (
                    R.RAX,R.RCX,R.RDX,R.RBX,R.ZMM0,R.ZMM1,R.ZMM2),i
        asm.append(ASM.format(j=j,data=','.join(f'0{x:02x}h' for x in data),
                              before=before,adjust=adjust,after=after))
        definitions.append(f'extern void native{j}(State*);')
        for fn,static in (('plain',None),('frame',lambda *_: None)):
            body = translate(Function(i.ip,'ext',{i.ip:i}),threaded=True,cache=False,static=static)
            definitions.append(body.replace('x64_1000(',f'{fn}{j}('))
        mode = ('STACK' if stack else 'XLAT' if m=='xlatb' else 'PAIR' if m=='cmpxchg16b'
                else 'INDEX' if m.startswith('bt') else 'STRING' if i.is_string_instruction
                else 'HALF' if m.startswith('vcvt') else 'SHA' if m.startswith('sha')
                else 'VAES' if Reg.is_ymm(i.op0_register) and m.startswith('vaes')
                else 'VPCL' if Reg.is_ymm(i.op0_register) and m=='vpclmulqdq' else 'BASIC')
        width = 1 << 'bwdq'.index(m[-1]) if i.is_string_instruction else 0
        clear = int(m.startswith('v') and i.op0_register in (R.XMM0,R.YMM0))
        table.append(f'{{"{i} [{raw}]",native{j},plain{j},frame{j},{mode},{width},{int(raw.startswith("67"))},{clear}}},')
    (folder/'native.asm').write_text('.code\n'+''.join(asm)+'end\n')
    (folder/'misc.inc').write_text('\n'.join(definitions+['static const Case cases[]={',*table,'};']))
    assert len(table)==467
    return len(table)


def test_misc_hardware(tmp_path):
    print(generate(tmp_path),'encodings',flush=True)
    src = Path(__file__).with_name('misc_hardware.c')
    for compiler in gate.COMPILERS:
        for opt in ('O1','O2'):
            print(compiler,opt,flush=True)
            gate.compile_c(tmp_path,compiler,[src],opt=opt,asm='native.asm')
            subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,check=True,timeout=90)
