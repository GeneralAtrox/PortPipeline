"""Reproduce P1 refusal boundaries and real modern ISA instruction checks.

No PE execution. Only individual guest instructions in a Unicorn VM and
generated C enter the test. Calls stop at the guest dispatcher boundary.
"""
from collections import Counter
from pathlib import Path
from struct import pack_into
from random import Random
import argparse
import tempfile
from validate import PE, Discovery, mask, record, run_judge, name, translate
from winx64.discover import Function
from step64 import boundary, ARENA, PAGE
from x64.decode import K, size

P1 = set('movddup shrd int pmulld pmovsxdq pmovzxbd cpuid tzcnt vpmullq xgetbv'.split())
WIDE = set('vpmulld vpaddd vpxor vxorps vzeroupper vcvtps2ph vcvtph2ps'.split())
ISA = set('pshufb pmulld pmovsxdq movddup popcnt tzcnt lzcnt shlx shrx crc32'.split())


def demo_inputs(state, pe, seed):
    """Synthetic guest data for list builders that require non-null list storage."""
    pc = state.regs[16]-pe.base

    def data(a, fmt, *values):
        base = a & -PAGE
        offset = base-pe.base
        page = bytearray(state.pages.get(base,pe.buf[offset:offset+PAGE]))
        pack_into(fmt,page,a-base,*values)
        state.pages[base] = bytes(page)

    if pc == 0x4a820:
        data(pe.base+0x17acb8,'<Q',pe.base+0x17acc0+80*(1+seed%5))
    if pc == 0x5dee0:
        data(ARENA+0x847,'B',8)
    if pc == 0x131240:
        data(pe.base+0x16884b0,'<Qi',ARENA+0x800,1+seed%3)
    if pc == 0x13f5f0:
        state.regs[1] += 1


def witnesses(pe, recovered):
    selected = {}
    roots = []
    def visit(f):
        matches = []
        for i in f.code.values():
            m = name(i)
            if recovered:
                if m in P1:
                    matches.append(i)
                continue
            if m not in WIDE and m not in ISA and not m.startswith(('vfm','vfnm')):
                continue
            if i.memory_index or i.memory_base or i.is_ip_rel_memory_operand:
                continue
            if any(i.op_kind(k) == K.MEMORY for k in range(i.op_count)):
                continue
            key = m, max(size(i,k) for k in range(i.op_count)) if i.op_count else 0
            if key not in selected:
                selected[key] = i
        if matches:
            roots.append(f)
            selected.update({i.ip:i for i in matches})

    Discovery(pe,visit)
    if recovered:
        print('P1 roots', len(roots), *(hex(f.start) for f in roots),flush=True)
        if len(roots) not in (9,12):
            raise RuntimeError('unexpected P1 function count')
    return roots, [Function(i.ip,'site',{i.ip:i}) for i in selected.values()]


def wide_inputs(state, pe, seed):
    # Aligned, disjoint arrays. Each word also holds two finite binary16 inputs.
    rng = Random(state.regs[16]+seed)
    for a in (ARENA,ARENA+PAGE,ARENA+PAGE*2):
        page = bytearray(state.pages[a])
        for off in range(0x600,0xb00,4):
            pack_into('<I',page,off,0x3f000000 | rng.randrange(128)<<16 | rng.randrange(0x7c00))
        state.pages[a] = bytes(page)
    state.regs[9] = 8*(1+seed%5)
    state.xmm[:] = [x | (rng.getrandbits(128)<<128) for x in state.xmm]


def check_leaves(pe, rvas, vectors):
    """Judge complete closed functions including unsupported Unicorn vector widths."""
    from validate import candidate
    wanted = {pe.base+a for a in rvas}
    group = []
    def collect(f):
        if f.start in wanted:
            if not candidate(f):
                raise ValueError('not a closed leaf')
            group.append(f)
    Discovery(pe,collect)
    if len(group)!=len(wanted):
        raise ValueError('missing witness root')
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        with (folder/'vectors.bin').open('wb') as stream:
            for idx,f in enumerate(group):
                for seed in range(vectors):
                    a,b,_ = boundary(f,pe,seed,setup=wide_inputs,wide=True)
                    record(stream,idx,mask(f),a,b)
        print('closed mixed leaves', [hex(f.start) for f in group],flush=True)
        run_judge(folder,group,len(group)*vectors)


def check(path, recovered, vectors, leaves=None):
    pe = PE(path.read_bytes())
    if leaves:
        return check_leaves(pe,leaves,vectors)
    for group in witnesses(pe,recovered):
        if not group:
            continue
        kinds, instructions = Counter(), Counter()
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            with (folder/'vectors.bin').open('wb') as stream:
                for idx,f in enumerate(group):
                    single = f.evidence=='site'
                    translate(f)
                    instructions[name(f.code[f.start]) if single else 'entry'] += 1
                    for seed in range(vectors):
                        try:
                            a,b,kind = boundary(f,pe,seed,single,None if single else demo_inputs)
                        except Exception as e:
                            raise RuntimeError(f'{f.start:x} {f.code[f.start]} seed {seed}') from e
                        kinds[kind] += 1
                        record(stream,idx,mask(f),a,b)
            print(path.name,instructions,kinds,flush=True)
            run_judge(folder,group,len(group)*vectors)


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('images',type=Path,nargs='+')
    args.add_argument('--recovered',action='store_true')
    args.add_argument('--vectors',type=int,default=8)
    args.add_argument('--leaf',type=lambda x: int(x,0),action='append',help='closed function RVA')
    opts = args.parse_args()
    for path in opts.images:
        check(path,opts.recovered,opts.vectors,opts.leaf)
