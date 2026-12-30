"""Single-step guest references for open functions and modern instruction witnesses."""
from copy import deepcopy
from vexref import evaluate, nds
from unicorn import UcError, UC_ERR_FETCH_UNMAPPED, UC_PROT_READ, UC_PROT_WRITE
from unicorn64 import Interpreter, REGS, XMM, PAGE, ARENA, STOP, vector
from x64.decode import K, Reg, number, name, size, Flow, MASK
from fused64 import lanes, convert

LEAVES = {0:(13,0x756e6547,0x6c65746e,0x49656e69), 1:(0x306c3,0x10800,0x3c983201,0x07808111),
          7:(0,0x128,0,0), 13:(7,832,832,0), 0x80000000:(0x80000001,0,0,0),
          0x80000001:(0,0,33,1 << 29)}


def cpuid(leaf, sub):
    if leaf in (7,13) and sub:
        return (256,576,0,0) if (leaf, sub) == (13,2) else (0,)*4
    return LEAVES.get(leaf, (0,)*4)


def effective(i, r):
    v = i.memory_displacement
    for index, scale in ((i.memory_base,1),(i.memory_index,i.memory_index_scale)):
        if index and not Reg.is_ip(index):
            v += r[number(index)]*scale
    return v & MASK


def modeled(i, state):
    """Independent exact-lane model for instructions absent from Unicorn 2.1.4."""
    out = deepcopy(state)
    m = name(i)
    out.regs[16] = i.next_ip
    if m in ('blsi', 'bzhi'):
        # Unicorn 2.1.4 inverts BLSI.CF and clamps BZHI to width-1.
        # Test the width boundary against the ISA definition instead.
        w = size(i,0)*8
        x = state.regs[number(i.op1_register)] & ((1 << w)-1)
        if m == 'blsi':
            y = x & -x
            carry = bool(x)
        else:
            n = state.regs[number(i.op2_register)] & 255
            y = x & ((1 << n)-1)
            carry = n >= w
        out.regs[number(i.op0_register)] = y
        flags = int(carry) | (0 if y else 64) | ((y >> (w-1)) << 7)
        out.regs[17] = (state.regs[17] & ~0x8c1) | flags
        return out
    if m == 'vzeroupper':
        out.xmm = [v & ((1 << 128)-1) for v in state.xmm]
        return out

    def source(k):
        if i.op_kind(k) == K.MEMORY:
            a = effective(i, state.regs)
            return int.from_bytes(state.pages[a & -PAGE][a%PAGE:a%PAGE+size(i,k)], 'little')
        return state.xmm[Reg.number(i.op_register(k))]

    n = size(i,0)
    if m.startswith(('vfm', 'vfnm')):
        result = lanes(m,source(0),source(1),source(2),n*8,state.regs[18])
    elif m in ('vcvtps2ph','vcvtph2ps'):
        down = m == 'vcvtps2ph'
        w, dst = (32,16) if down else (16,32)
        count = size(i,1)//4 if down else n//4
        mode = (state.regs[18] >> 13 if i.immediate8 & 4 else i.immediate8) & 3 if down else 0
        result = sum(convert((source(1) >> (w*j)) & ((1 << w)-1), w,dst,mode,state.regs[18]&64)
                     << (dst*j) for j in range(count))
    elif m in ('vmovups','vmovaps','vmovdqu','vmovdqa','vmovapd','vmovupd'):
        result = source(1) & ((1 << (n*8))-1)
    elif m in ('vbroadcastss','vbroadcastf128'):
        bits = 32 if m.endswith('ss') else 128
        result = sum((source(1) & ((1 << bits)-1)) << j for j in range(0,n*8,bits))
    elif m == 'vpand':
        result = (source(1) & source(2)) & ((1 << (n*8))-1)
    elif m == 'vpshufb':
        result = 0
        x,y = source(1),source(2)
        for j in range(n):
            selector = (y >> (j*8)) & 255
            if selector < 128:
                k = (j & ~15) | (selector & 15)
                result |= ((x >> (8*k)) & 255) << (8*j)
    elif m in ('vpmullq','vpmulld','vpaddd','vpxor','vxorps'):
        w = 64 if m.endswith('q') else 32
        mask = (1 << w)-1
        result = 0
        for shift in range(0,n*8,w):
            x, y = source(1) >> shift, source(2) >> shift
            v = x*y if 'mul' in m else x+y if 'add' in m else x^y
            result |= (v & mask) << shift
    else:
        raise ValueError(m)
    if i.op0_kind == K.MEMORY:
        a = effective(i,state.regs)
        page = bytearray(out.pages[a & -PAGE])
        page[a%PAGE:a%PAGE+n] = result.to_bytes(n,'little')
        out.pages[a & -PAGE] = bytes(page)
    else:
        out.xmm[Reg.number(i.op0_register)] = result
    return out


WIDE_OPS = set(('vcvtps2ph vcvtph2ps vzeroupper vmovups vmovaps vmovdqu vmovdqa vmovapd '
                'vmovupd vbroadcastss vbroadcastf128 vpand vpshufb vpmulld vpaddd vpxor vxorps').split())


def boundary(f, pe, seed, single=False, setup=None, wide=False):
    """Run to a return, guest trap or first external transfer. Do not enter callees."""
    code = {a:pe.buf[a-pe.base:i.next_ip-pe.base] for a,i in f.code.items()}
    initial = vector(f.start,seed,{})
    initial.regs[1:3] = [ARENA+0x800,ARENA+0x1800]
    initial.regs[8:10] = [ARENA+0x2800,seed%3]
    if single:
        i = f.code[f.start]
        if name(i)=='cpuid':
            initial.regs[0] = [0,1,7,13,0x80000000,0x80000001,0xffff][seed%7]
            initial.regs[1] = 0
        if name(i)=='xgetbv':
            initial.regs[1] = seed%2
        if i.memory_base and Reg.is_gpr(i.memory_base):
            initial.regs[number(i.memory_base)] = ARENA+0x800
        if i.memory_index:
            initial.regs[number(i.memory_index)] = seed*4
        if name(i).startswith('v'):
            initial.xmm = [x | (initial.xmm[j-1]<<128) for j,x in enumerate(initial.xmm)]
    if setup:
        setup(initial,pe,seed)
    runner = Interpreter(code,{a:b for a,b in initial.pages.items() if not ARENA <= a < ARENA+4*PAGE})
    vm = runner.vm
    runner.load(initial)
    upper = [x >> 128 for x in initial.xmm]
    trap = 0
    virtual = False
    for _ in range(200000):
        pc = vm.reg_read(REGS[16])
        if pc not in f.code:
            break
        i = f.code[pc]
        m = name(i)
        if K.MEMORY in [i.op_kind(j) for j in range(i.op_count)] and m not in ('lea','nop'):
            a = effective(i,[vm.reg_read(r) for r in REGS[:16]]) & -PAGE
            if a not in initial.pages:
                if len(initial.pages)>=128 or a>=(1<<47) or pe.executable(a):
                    raise ValueError(f'bad test address {a:x}')
                pos = a-pe.base
                data = pe.buf[pos:pos+PAGE] if 0 <= pos <= len(pe.buf)-PAGE else bytes(PAGE)
                vm.mem_map(a,PAGE,UC_PROT_READ | UC_PROT_WRITE)
                vm.mem_write(a,data)
                initial.pages[a] = data
        if single and (m.startswith(('vfm','vfnm')) or m in (
                'blsi','bzhi','vcvtps2ph','vcvtph2ps','vpmullq','vpmulld','vpaddd','vpxor','vxorps','vzeroupper')):
            return initial, modeled(i,initial), 'model'
        if wide and (m in WIDE_OPS or m.startswith(('vfm','vfnm'))):
            before = runner.save(initial)
            before.xmm = [(x & ((1<<128)-1)) | (y << 128) for x,y in zip(before.xmm,upper)]
            after = modeled(i,before)
            upper = [x >> 128 for x in after.xmm]
            for r,x,y in zip(XMM,before.xmm,after.xmm):
                if x != y:
                    vm.reg_write(r,y & ((1 << 128)-1))
            for a,page in after.pages.items():
                if before.pages[a] != page:
                    vm.mem_write(a,page)
            vm.reg_write(REGS[16],i.next_ip)
            continue
        if wide and any(Reg.is_ymm(i.op_register(j)) for j in range(i.op_count)):
            raise ValueError('unsupported wide reference '+m)
        if nds(i):
            evaluate(i,vm,REGS,XMM)
            upper[Reg.number(i.op0_register)] = 0
            continue
        virtual |= m in ('cpuid','int','xgetbv')
        if m == 'cpuid':
            a,b,c,d = cpuid(vm.reg_read(REGS[0]) & 0xffffffff,vm.reg_read(REGS[1]) & 0xffffffff)
            for r,x in zip(REGS,(a,c,d,b)):
                vm.reg_write(r,x)
            vm.reg_write(REGS[16],i.next_ip)
        elif m == 'xgetbv':
            if vm.reg_read(REGS[1]) & 0xffffffff:
                trap = 14
                break
            vm.reg_write(REGS[0],7)
            vm.reg_write(REGS[2],0)
            vm.reg_write(REGS[16],i.next_ip)
        elif m == 'int':
            vm.reg_write(REGS[16],i.next_ip)
            trap = 1+i.immediate8
            break
        else:
            try:
                vm.emu_start(pc,STOP,count=1)
            except UcError as e:
                if e.errno!=UC_ERR_FETCH_UNMAPPED or vm.reg_read(REGS[16]) in f.code:
                    raise
            if m.startswith('v') and Reg.is_xmm(i.op0_register):
                upper[Reg.number(i.op0_register)] = 0
        if single or i.flow_control in (Flow.CALL,Flow.INDIRECT_CALL,Flow.RETURN):
            break
    else:
        raise ValueError('boundary budget')
    expected = runner.save(initial)
    expected.xmm = [(x & ((1<<128)-1)) | (y << 128) for x,y in zip(expected.xmm,upper)]
    if wide:
        if expected.regs[16]!=STOP or expected.regs[4]!=initial.regs[4]+8:
            raise ValueError('no ABI return')
        return initial,expected,'mixed'
    expected.trap = trap
    kind = ('virtual' if single else 'mixed') if virtual else 'unicorn'
    return initial,expected,kind
