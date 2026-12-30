"""Full31 evidence. Unavailable case bodies are RETs, never inferred instructions."""
from pathlib import Path
from struct import pack, iter_unpack
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import validate as gate
from census_tables import RVA, SIGNED
from winx64.pe import PE, Section, SparseImage
from winx64.discover import Discovery, switch
from x64.decode import Decoder, Flow, number
from x64.lift import translate


def image(base, start, raw, end, fragment=None):
    pe = PE.__new__(PE)
    pe.base, pe.entry = base, start
    pe.buf = SparseImage(bytes(raw), 1<<30, [(start,start+len(raw),0)])
    pe.sections = [Section('.text',start,start+len(raw),0x60000020)]
    pe.code = [(base+start,base+start+len(raw))]
    pe.owners = {start:start}
    if fragment:
        pe.owners[fragment] = start
    pe.starts = sorted(pe.owners)
    pe.unwind = {a:SimpleNamespace(end=b,flags=0) for a,b in zip(pe.starts,pe.starts[1:]+[end])}
    pe.relocs = pe.callbacks = pe.guard = pe.imports = ()
    pe.exports = pe.landings = {}
    return pe


def replay(base, start, table, code, data, tail):
    code, data = bytes.fromhex(code), bytes.fromhex(data)
    end = table+len(data)
    raw = bytearray(b'\xc3'*(end-start+16))
    raw[:len(code)] = code
    raw[table-start:end-start] = data
    if tail:
        # A returning call can reach the recorded NOP alignment. Preserve
        # that PC even if its callee cannot be shown to terminate.
        pad = b'\x90\x0f\x1f\x00' if tail.endswith('0f1f00') else b'\x90'
        offset = table-start-len(pad)-5
        raw[offset:table-start] = b'\xe8'+pack('<i',len(pad)+len(data))+pad
        raw[len(code):len(code)+2] = b'\xeb\x60'
        tramp = len(code)+98
        raw[tramp:tramp+5] = b'\xe9'+pack('<i',offset-tramp-5)
    pe = image(base,start,raw,end,None if tail else table)
    pe.exports = {'following':end}
    d = Discovery(pe)
    f = d.functions[base+start]
    return d,f,base+start+len(code)-2


@pytest.mark.parametrize('case', RVA)
def test_chained_or_inline(case):
    base,_,table,_,data,tail = case
    d,f,jump = replay(*case)
    assert not f.error and jump in f.switches
    assert not d.tables.intersection(f.code)
    assert d.tables == set(range(base+table,base+table+len(data)//2))
    assert base not in f.switches[jump]
    assert base+table+len(data)//2 in d.functions
    body = translate(f,threaded=True)
    assert 'default: abort();' in body
    if tail:
        assert f.data_stops and f'c->rip={base+table:#x}ull; abort();' in body


@pytest.mark.parametrize('case', SIGNED)
def test_signed_span(case):
    jump,table,raw,data,bad = case
    code = bytes.fromhex(raw)
    trail = list(Decoder(64,code,ip=jump+2-len(code)))
    assert trail[-1].ip == jump
    pe = image(0x140000000,table-0x140000000,bytes.fromhex(data),table-0x140000000+256)
    pe.code = [(0x140000000,table)]
    count = trail[1].immediate(1)+1
    checks = set()
    targets, spans = switch(pe,trail[:-1],trail[-1],{},lambda pc: 1,checks)
    offsets = [table+x for x, in iter_unpack('<i',bytes.fromhex(data))]
    assert spans == [(table,table+count*4)]
    assert targets == set(offsets[:count])
    assert set(bad) <= set(offsets[count:])
    assert not (targets|checks).intersection(bad)


def test_evidence_counts():
    assert len(RVA)==15+6 and len(SIGNED)==14
    assert sum(len(row[-1]) for row in SIGNED)==160


def test_dispatch_in_c(tmp_path):
    # Execute only the generated switch, starting at JMP with a known value.
    # The tick on the selected synthetic block must be the next observation.
    source = ['''
#include "x64_cpu.h"
#include <setjmp.h>
static jmp_buf done;
static u64 wanted;
static int count;
static void observe(X64Cpu *c) {
    if(!count++) return;
    if(c->rip!=wanted) abort();
    longjmp(done,1);
}
static void check(void (*fn)(X64Cpu*),u64 site,u32 reg,u64 target) {
    X64Cpu c;
    x64_init(&c);
    c.tick=observe;
    c.rip=site;
    wanted=c.r[reg]=target;
    count=0;
    if(!setjmp(done)) {fn(&c); abort();}
}
''']
    calls = []
    for j,case in enumerate(RVA):
        base,_,table,_,data,_ = case
        d,f,jump = replay(*case)
        f.entries = (jump, *(i.next_ip for i in f.code.values()
                              if i.flow_control in (Flow.CALL,Flow.INDIRECT_CALL)))
        body = translate(f,threaded=True)
        source.append(body.replace(f'x64_{f.start:x}(',f'case_{j}('))
        reg = number(f.code[jump].op0_register)
        # Remap bytes follow the DWORDs in two records.
        raw = bytes.fromhex(data)
        length = {0x7166ce8:12,0x23882f4:32}.get(table,len(raw))
        cases = {base+r for r, in iter_unpack('<I',raw[:length]) if r}
        assert cases==set(f.switches[jump])
        for addr in sorted(cases):
            calls.append(f'check(case_{j},{jump}ull,{reg},{addr}ull);')
    source.extend(['int main(void){',*calls,'return 0;}'])
    src = tmp_path/'tables.c'
    src.write_text('\n'.join(source))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[src])
        subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,check=True)


def test_restores_and_two_byte_nop():
    # Last twelve bytes of Rust's code fragment, then a separate chained row.
    base,start,table,code,data,_ = RVA[15]
    raw = bytearray(b'\xc3'*(table-start))
    dispatch = bytes.fromhex(code)
    raw[:len(dispatch)] = dispatch
    raw[len(dispatch):len(dispatch)+2] = b'\xeb'+pack('b',table-start-len(dispatch)-14)
    raw[-12:] = bytes.fromhex('488b7c2468 488b5c2460 6690')
    raw.extend(bytes.fromhex(data))
    d = Discovery(image(base,start,raw,start+len(raw),table))
    f = d.functions[base+start]
    assert f.data_stops=={base+table-2} and not f.error
    assert f'c->rip={base+table:#x}ull; abort();' in translate(f)


def test_sparse_hole_rejects_foreign_case():
    base,start,table,code,data,_ = RVA[1]
    raw = bytearray(b'\xc3'*(table-start))
    raw[:len(code)//2] = bytes.fromhex(code)
    raw.extend(bytes.fromhex(data))
    raw[-4:] = pack('<I',table+4)
    pe = image(base,start,raw,start+len(raw),table)
    from winx64.table_proof import chained_table
    from iced_x86 import InstructionInfoFactory
    trail = list(Decoder(64,bytes.fromhex(code),ip=base+start))
    assert not chained_table(pe,lambda t:base+start,trail[-1],base+table,
                             trail[:-3],trail[-3],InstructionInfoFactory())


def test_eve_adjacent_tables():
    from census_tables import EVE_TAIL, EVE_DISPATCHES
    base,start,table,code,data,_ = RVA[-1]
    end = 0x52d58
    raw = bytearray(b'\xc3'*(table-start))
    raw.extend(bytes.fromhex(data+EVE_TAIL))
    assert len(raw)==end-start
    jumps = []
    for rva,code in [(start,code),*EVE_DISPATCHES]:
        block = bytes.fromhex(code)
        off = rva-start
        raw[off:off+len(block)] = block
        jumps.append(base+rva+len(block)-2)
    pe = image(base,start,raw,end,table)
    pe.landings = {start:{rva for rva,_ in EVE_DISPATCHES}}
    d = Discovery(pe)
    f = d.functions[base+start]
    assert not f.error
    assert [len(f.switches[j]) for j in jumps[1:]] == [15,12]
    assert jumps[0] in f.switches and not d.tables.intersection(f.code)
    assert set(range(base+0x52bb8,base+0x52bbb)) <= d.tables
    assert base+table+43*4 not in d.tables
    assert 'default: abort();' in translate(f)


def test_scheduled_base_clobber():
    base,start,table,code,data,_ = RVA[14]
    # The second LEA restores the base. Replacing a scheduled register copy
    # with a write to that base invalidates the proof even for plausible data.
    code = bytes.fromhex(code.replace('4c8bc5488bdd','488bc5488bdd'))
    pe = image(base,table,bytes.fromhex(data),table+len(data)//2)
    pe.code = [(base+start,base+table)]
    trail = list(Decoder(64,code,ip=base+start))
    assert not switch(pe,trail[:-1],trail[-1],{},lambda pc:base+start)
