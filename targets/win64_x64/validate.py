"""Static PE census and Windows differential slice gate. Run from any cwd."""
import argparse
import heapq
import time
import os
from collections import Counter
from pathlib import Path
from struct import pack
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
CORE = HERE.parent/'x64_core'
sys.path[:0] = [str(HERE/'translator'), str(CORE/'translator'), str(CORE)]
from iced_x86 import RflagsBits as Flags
from winx64.pe import PE
from winx64.discover import Discovery
from x64.decode import Flow, name
from x64.lift import translate, Refusal
from x64.audit import sweep
from unicorn64 import reference
from x64ref import Machine, Unsupported

RUNTIME = CORE/'runtime'
SHARED = CORE.parent/'x86_core/runtime'
VS = Path(os.environ.get('VCINSTALLDIR') or
          Path(os.environ.get('ProgramFiles', ''))/'Microsoft Visual Studio/2022/Community/VC')
INSTALLER = Path(os.environ.get('ProgramFiles(x86)', ''))/'Microsoft Visual Studio/Installer'
COMPILERS = ('14.38', '14.44', 'clang-cl')


def mask(f):
    valid = 0xcd5
    for i in f.code.values():
        for flag, bit in ((Flags.CF, 1), (Flags.PF, 4), (Flags.AF, 16),
                          (Flags.ZF, 64), (Flags.SF, 128), (Flags.OF, 2048)):
            if i.rflags_undefined & flag:
                valid &= ~bit
    return valid


def candidate(f):
    if not 2 <= len(f.code) <= 64 or not any(name(i) == 'ret' for i in f.code.values()):
        return False
    for i in f.code.values():
        if i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL, Flow.INDIRECT_BRANCH,
                              Flow.INTERRUPT, Flow.EXCEPTION) or name(i).startswith('f'):
            return False
        if i.flow_control in (Flow.UNCONDITIONAL_BRANCH, Flow.CONDITIONAL_BRANCH):
            if i.near_branch_target not in f.code:
                return False
        if i.flow_control not in (Flow.UNCONDITIONAL_BRANCH, Flow.RETURN) and i.next_ip not in f.code:
            return False
    return True


def compile_c(folder, compiler, sources, *, opt='O2', asm=None):
    clang = compiler == 'clang-cl'
    ver = '14.44' if clang else compiler
    compiler_path = VS/'Tools/Llvm/x64/bin/clang-cl.exe' if clang else next(
        (VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
    vcvars = VS/'Auxiliary/Build/vcvars64.bat'
    assemble = f'ml64 /nologo /c {asm} && ' if asm else ''
    link = f' /link {Path(asm).stem}.obj' if asm else ''
    cmd = (f'set "PATH={INSTALLER};%PATH%" && '
           f'call "{vcvars}" -vcvars_ver={ver} >nul && '
           f'{assemble}"{compiler_path}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /{opt} /fp:strict '
           f'/I"{RUNTIME}" '+ ' '.join(f'"{s}"' for s in sources)+' /I. /Fe:judge.exe'+link)
    print(compiler_path, flush=True)
    subprocess.run(cmd, shell=True, cwd=folder, check=True)


def record(stream, index, check, initial, expected):
    stream.write(pack('<II', index, check)+initial.dump()+pack('<I', len(initial.pages)))
    for addr, data in initial.pages.items():
        stream.write(pack('<Q', addr)+data)
    stream.write(expected.dump())
    for addr in initial.pages:
        stream.write(expected.pages[addr])


def priority(f):
    extensions = any(name(i).startswith(('v', 'pmov', 'pmull', 'movddup', 'tzcnt', 'lzcnt',
                                         'shlx', 'shrx', 'crc32', 'popcnt', 'pshufb'))
                     for i in f.code.values())
    return (not extensions, abs(len(f.code)-14), f.start)


def judge(pe, good, folder, samples, vectors):
    skipped = Counter()
    chosen = []
    corroborated = 0
    # Select on reference completion alone. All C verdicts count.
    with (folder/'vectors.bin').open('wb') as stream:
        for f in sorted(filter(candidate, good), key=priority):
            try:
                pairs = list(reference(f, pe, vectors))
            except ValueError as e:
                skipped[str(e)] += 1
                continue
            check = mask(f)
            for initial, expected in pairs:
                try:
                    model = Machine(initial).run(f)
                except Unsupported:
                    pass
                else:
                    if (model.r[:17] != expected.regs[:17] or model.pages != expected.pages
                            or (model.r[17] ^ expected.regs[17]) & check):
                        raise RuntimeError(f'x64ref mismatch at {f.start:x}')
                    corroborated += 1
                record(stream, len(chosen), check, initial, expected)
            chosen.append(f)
            if len(chosen) == samples:
                break
    print('sample instructions', sum(len(f.code) for f in chosen))
    print('sample extensions', Counter(name(i) for f in chosen for i in f.code.values()
                                       if name(i).startswith(('v','pmov','pmul','shlx','shrx',
                                                              'tzcnt','lzcnt','popcnt','pshufb','movddup'))))
    print('reference', len(chosen), 'x64ref vectors', corroborated, 'excluded', skipped, flush=True)
    if len(chosen) < samples:
        raise RuntimeError('insufficient eligible functions')
    run_judge(folder, chosen, samples*vectors)


def run_judge(folder, chosen, count):
    source = folder/'slices.c'
    source.write_text('#include "x64_cpu.h"\n'+'\n'.join(map(translate, chosen))+
                      '\nvoid (*const slices[])(X64Cpu*)={'+
                      ','.join(f'x64_{f.start:x}' for f in chosen)+'};\n'+
                      f'const u32 slice_count={len(chosen)};\n')
    for compiler in COMPILERS:
        print(compiler, flush=True)
        compile_c(folder, compiler, [source, RUNTIME/'judge.c',
                  *(SHARED/f'xb_x87{x}.c' for x in ('', '_conv', '_num', '_trans'))])
        with (folder/'vectors.bin').open('rb') as stream:
            run = subprocess.run([folder/'judge.exe'], cwd=folder, stdin=stream,
                                 stdout=subprocess.PIPE, text=True, check=True)
        print(run.stdout.strip(), flush=True)
        if run.stdout.strip() != f'{count} vectors, 0 FAIL':
            raise RuntimeError('incomplete judge')


def validate(path, audit, samples, vectors):
    start = time.monotonic()
    pe = PE(path.read_bytes())
    reasons, stats, pool = Counter(), Counter(), []
    ins = {} if audit else None

    def consume(f):
        stats['instructions'] += len(f.code)
        stats['switches'] += len(f.switches)
        if audit:
            ins.update(f.code)
        try:
            translate(f)
        except Refusal as e:
            reasons[str(e)] += 1
            if reasons[str(e)] == 1:
                print('first refusal', e, hex(f.start), f.evidence, flush=True)
        else:
            stats['translated'] += 1
            if samples and candidate(f):
                rank = tuple(-x for x in priority(f))
                item = (rank, f)
                if len(pool) < max(samples*32, 1024):
                    heapq.heappush(pool, item)
                elif rank > pool[0][0]:
                    heapq.heapreplace(pool, item)

    d = Discovery(pe, consume)
    total = len(d.functions)
    print(path.name, 'pdata', len(pe.owners), 'chained', sum(bool(u.chain) for u in pe.unwind.values()),
          'funclets', pe.funclets, 'handlers', Counter(h.kind for h in pe.handlers.values()),
          'roots', total, Counter(f.evidence for f in d.functions.values()),
          'distinct calls', len(d.calls), 'switches', stats['switches'],
          'instructions', stats['instructions'], 'elapsed', round(time.monotonic()-start, 2),
          'CodeView', pe.codeview, flush=True)
    print('translated', stats['translated'], f"{stats['translated']/total:.5%}" if total else 'n/a',
          reasons.most_common(), flush=True)
    if audit:
        normalized = Counter()
        issues, examples = sweep(pe.buf, pe.base, ins, normalized)
        print('Capstone width normalizations', normalized)
        print('decoder', issues, examples, flush=True)
        if issues or reasons['invalid-encoding']:
            raise RuntimeError('decoder gate')
    if samples:
        with tempfile.TemporaryDirectory() as tmp:
            judge(pe, [f for _, f in pool], Path(tmp), samples, vectors)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('images', nargs='+', type=Path)
    parser.add_argument('--audit', action='store_true')
    parser.add_argument('--samples', type=int, default=0)
    parser.add_argument('--vectors', type=int, default=20)
    args = parser.parse_args()
    for image in args.images:
        validate(image, args.audit, args.samples, args.vectors)
