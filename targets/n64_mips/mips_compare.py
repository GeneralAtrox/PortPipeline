"""Wire protocol. Compare all registers, write addresses and final bytes, ordered IO and calls."""
from dataclasses import dataclass, field
import random
from n64ref.cpu import CPU, U32, MASK, signed
from n64ref.fpu import encode
from n64ref.tlb import Fault

RETURN = 0x80fffff0


@dataclass
class Vector:
    r: list = field(default_factory=lambda: [0]*31+[signed(RETURN,32) & MASK])
    f: list = field(default_factory=lambda: [0]*32)
    mem: dict = field(default_factory=dict)
    status: int = 0x20000000
    fcsr: int = 0
    call_step: int = 17

    def wire(self, start, end):
        values = [start,end,self.status,self.fcsr,self.call_step,*self.r[1:],*self.f,len(self.mem)]
        for a,x in self.mem.items():
            values.extend([a,x])
        return " ".join(f"{v & MASK:x}" for v in values)


def inputs(seed, index):
    rnd = random.Random(seed)
    v = Vector()
    # Exercise scalar, null and pointer-valued callee returns on separate inputs.
    v.call_step = (17, 0, 0xffffffff80730000+(index&31)*128, 1)[index%4]
    if v.call_step >> 63:
        address = v.call_step & 0x1fffffff
        for j in range(32):
            v.mem[address+j] = rnd.randrange(256)
        v.mem.update(enumerate(rnd.choice([1,2,10,127,0xffffffff]).to_bytes(4,"big"),address+4))
    for i in range(1,31):
        v.r[i] = rnd.getrandbits(64)
    for i in range(4,12):
        base = 0x701000 + 0x4000*(i-4) + (index&31)*8
        v.r[i] = (0xffffffff80000000 | base) if index%4 else (rnd.randrange(16) if index else 0)
        for j in range(16):
            v.mem[base+j] = rnd.randrange(256)
    for i in range(0,32,2):
        v.f[i] = encode(rnd.uniform(-32,32),32) | encode(rnd.uniform(-32,32),32)<<32
    v.r[29] = 0xffffffff80700000
    for j in range(16,48):
        v.mem[0x700000+j] = rnd.randrange(256)
    return v


def reference(nodes, vector, hits=None, image=b"", base=0):
    start, end = min(nodes),max(nodes)+4
    cpu = CPU(start)
    cpu.mock = True
    cpu.call_step = vector.call_step
    cpu.image, cpu.base = image,base & 0x1fffffff
    cpu.r = [x & MASK for x in vector.r]
    cpu.f = list(vector.f)
    cpu.cp[12], cpu.fcsr = vector.status, vector.fcsr
    cpu.mem = vector.mem.copy()
    cpu.code = range(start & 0x1fffffff,end & 0x1fffffff)
    for _ in range(4096):
        if cpu.pc == RETURN:
            return cpu
        if cpu.pc not in nodes:
            raise ValueError(f"escaped body at {cpu.pc:x}")
        if hits is not None:
            hits.add(cpu.pc)
        try:
            cpu.step(nodes[cpu.pc].word)
        except Fault as exc:
            exc.pointer_slots = cpu.pointer_slots
            raise
    raise ValueError("execution budget")


def expectation(cpu):
    values = [0,cpu.pc,cpu.hi,cpu.lo,cpu.fcsr,cpu.cp[12],*cpu.r,*cpu.f]
    values.extend(x for i,x in enumerate(cpu.cp) if i not in (1,9))
    return (" ".join(f"{x:x}" for x in values) +
            "".join(f" {a:x}={x:x}" for a,x in sorted(cpu.writes.items())) +
            " |" + "".join(f" {x:x}" for x in cpu.trace))


def difference(want, got):
    def parts(line):
        data, trace = line.split("|")
        fields = data.split()
        if len(fields)<100:
            raise ValueError("short result")
        return fields[:100],sorted(fields[100:]),trace.split()
    a,w,t = parts(want)
    b,x,u = parts(got)
    for i,(p,q) in enumerate(zip(a,b,strict=True)):
        if p != q:
            key = (["fault","pc","hi","lo","FCSR","Status"] + [f"r{i}" for i in range(32)]
                   + [f"f{i}" for i in range(32)] + [f"cp{i}" for i in range(32) if i not in (1,9)])[i]
            return f"{key} expected {p}, got {q}"
    if w != x:
        return f"write mismatch {sorted(set(w)^set(x))[:3]}"
    if t != u:
        return "call / IO trace differs"
    return None


def suite(nodes, seed, count=48, image=b"", base=0, fr1=False):
    cases, coverage = [], set()
    for i in range(count*6):
        v = inputs(seed+i,i)
        if fr1:
            v.status |= 1<<26
        visited = set()
        cpu = None
        # A zero BSS word may be an object pointer. Retry from entry with a
        # populated input object. Never patch the state of an executing case.
        for depth in range(5):
            visited.clear()
            try:
                cpu = reference(nodes,v,visited,image,base)
                break
            except Fault as fault:
                if fault.code not in (2,3) or not fault.pointer_slots:
                    break
                address = fault.pointer_slots[-1]
                ptr = 0x80721000 + depth*0x2000 + (i&31)*64
                v.mem.update(enumerate(ptr.to_bytes(4,"big"),address))
            except ValueError:
                break
        if cpu is None:
            if i>=15 and not cases:
                break
            continue
        v.mem.update(cpu.initial)
        cases.append([v.wire(min(nodes),max(nodes)+4),expectation(cpu)])
        coverage.update(visited)
        if len(cases)==count:
            break
    return cases,coverage
