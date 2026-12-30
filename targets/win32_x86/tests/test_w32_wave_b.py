"""Win32 Wave B. Compile the actual fast and precise bodies around a small
checked RAM and a synthetic callee. No application images or SDK host."""
from pathlib import Path
import struct
import subprocess
import sys
from types import SimpleNamespace

import pytest
from test_cxx_eh import fixture, HARNESS
from test_w32_port import HERE, Writer, build
from w32_flow import prune_fsw
from x86core import func


def test_fsw():
    def live(*ops):
        ops = ("fmul", *ops)
        steps = [SimpleNamespace(mn=mn, text={"fmul": "xb_fop_st(c, XB_FMUL, 0u, 1u);",
                  "fsqrt": "xb_fsqrt(c);"}.get(mn, ""), flow=mn=="call", segments=0, labels=[]) for mn in ops]
        prune_fsw(steps)
        return "_dead" not in steps[0].text
    assert not live("fninit")
    assert not live("fsqrt", "fnclex")
    assert not live("fnclex", "fabs")
    assert live("fnclex") and live("fsqrt") and live("fmul", "fnstsw")
    for observer in ("fnstsw", "fnstenv", "fnsave", "call", "fldcw", "frstor"):
        assert live(observer, "fninit")


PRELUDE = r"""
#define W32_H
#define W_FLAT_ARENA 0
#include "xb_rt.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
typedef struct {u32 target,ret,fault_pc;} WThread;
static WThread thread,*w_thread=&thread;
static volatile int unexpected=1;
static u32 mem[2048];
static u8 *w_ram=(u8 *)mem;
u8 w_access[1<<20];
u32 w_backs;
volatile u32 w_watch;
void w_continue(XbCpu *c,u32 pc) { (void)c; (void)pc; if (unexpected) abort(); }
int w_stale(XbCpu *c,u32 s,u32 a,u32 b) { (void)c;(void)s;(void)a;(void)b;return 0; }
int w_range(u32 a,u32 n,int write) { (void)write;return a<=sizeof mem-n; }
void w_tick(XbCpu *c,u32 sp) { (void)c; (void)sp; }
void w_put32(u8 *p,u32 v) { memcpy(p,&v,4); }
u32 w_get32(const u8 *p) { u32 v;memcpy(&v,p,4);return v; }
void w_ret(u32 sp) { w_thread->ret=rd32(sp); }
int w_live(u32 pc) { (void)pc;return 0; }
int w_diff(u32 pc,u32 n) { (void)pc;(void)n;return 0; }
void w_execute(XbCpu *c,u32 pc) { (void)c;(void)pc;if (unexpected) abort(); }
__declspec(noreturn) void w_fail(const char *why,u32 pc) { (void)why;(void)pc;abort(); }
"""


def emit(ws, root, extra=()):
    result = func.translate(ws, 4096)
    assert result.c, result.blockers
    writer = Writer(root)
    results = {4096: result, **{a: func.translate(ws, a) for a in extra}}
    writer.analyse(results)
    for addr, r in results.items():
        writer.add(addr, r.c, {a: ws.buf[a-4096:a-4096+i.size] for a, i in r.walk.insns.items()})
        if extra:
            assert writer.program.gpr_in[addr] == writer.program.gpr_mod[addr] == 255
    assert writer.fast
    return "\n".join([PRELUDE, *writer.fast, *writer.pending, ""]), result


@pytest.mark.parametrize("op", ["dbf1", "dbe9", "dff1", "dfe9"])
@pytest.mark.parametrize("tail", ["31c0", "0f98c0 31db"])
def test_fcomi_side_effects(tmp_path, monkeypatch, op, tail):
    # XOR kills all flags, or SETS consumes only SF first. The compare
    # still updates x87 exception state and must precede any pop.
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture()
    ws.functions, ws.starts = {4096: {}}, [4096]
    data = bytes.fromhex(op + tail + "c3")
    ws.buf[:len(data)] = data
    code, _ = emit(ws, tmp_path)
    fast = code.split("step_1:")[0]
    assert "xb_fcomi(c," in fast
    if op.startswith("df"):
        assert fast.index("xb_fcomi(c,") < fast.index("xb_fpop(c)")
    if tail.startswith("0f"):
        assert "sf = af = 0;" in fast


def test_fsw_emission(tmp_path, monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture()
    ws.functions = {4096: {}}
    ws.starts = [4096]
    # FMUL and FSQRT feed FNSTSW AX. Only FADD is killed by FNINIT.
    data = bytes.fromhex("d8c9 d9fa dfe0 d8c1 dbe3 c3")
    ws.buf[:len(data)] = data
    code, _ = emit(ws, tmp_path)
    assert "xb_fop_st_dead(c, XB_FADD" in code
    assert "xb_fop_st_dead(c, XB_FMUL" not in code
    assert "xb_fsqrt_dead(" not in code


def test_double_bail_in_register_only_part(tmp_path, monkeypatch):
    # No memory guard in part 0. Only the new square-root checks need
    # the bailout label and PC to resume the precise form.
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture()
    ws.functions = {4096: {}}
    ws.starts = [4096]
    data = bytes.fromhex("d9e8 d9fa d9fa d9fa") + b"\x40"*300 + b"\xc3"
    ws.buf[:len(data)] = data
    code, _ = emit(ws, tmp_path)
    first = code.split("u32 xb_fn_00001000_fast0(XbCpu *c, u32 entry)")[1].split("\n}")[0]
    assert "xb_d_leave(" in first and "u32 pc;" in first and "bail:" in first


def cxx(root):
    ws = fixture()
    # CALL between registration and normal scope exit. The callee sees
    # the live stack node and can transfer through the descriptor directly.
    ws.buf[28:35] = bytes.fromhex("e8 1f010000 eb3d")
    # A direct internal call changes the nonvolatile GPRs and this pointer
    # before the unresolved throw. The typed catch sees that same context.
    bridge = bytes.fromhex("bb11000000 be22000000 bf33000000 b944000000 e827000000 c3")
    ws.buf[0x140:0x140+len(bridge)] = bridge
    ws.functions.update({0x1140: {}, 0x1180: {}})
    ws.starts.extend([0x1140, 0x1180])
    code, _ = emit(ws, root, [0x1140])
    assert "w_call(c, xb_f_00001140" in code
    assert "xb_cxx_owner_00001000" in code and "xb_slow_00001000" in code
    image = ", ".join("0x%xu" % x for x in struct.unpack("<256I", ws.buf))
    harness = HARNESS.replace("IMAGE_WORDS", image).replace("static u32 mem[2048];", "")
    harness = harness.replace("abort();", "if (unexpected) abort();")
    harness = harness.replace("int main(void)", r"""
static int throwing;
static jmp_buf landing;
void xb_call(XbCpu *c,u32 addr) {
    u32 node=rd32(c->fs_base),type=0x1300;
    assert(addr==0x1180 && c->ebp==node+12 && c->esp==node-12 && rd32(c->esp)==0x1159);
    assert(rd32(c->esp+4)==0x1021 && c->ecx==68 && c->ebx==17 && c->esi==34 && c->edi==51);
    if (throwing) {
        XbCxxSelection selection;
        wr32(node+8,3);
        assert(xb_cxx_eh_search(c,&xb_cxx_owner_00001000,node,&type,match,&selection)==XB_CXX_MATCH);
        assert(xb_cxx_eh_transfer(c,&xb_cxx_owner_00001000,node,&type,match,bind_obj,&selection)==XB_CXX_LANDED);
        assert(c->eax==type && rd32(c->fs_base)==0xffffffffu);
        assert(c->ebp==0xf00d && c->ebx==17 && c->esi==34 && c->edi==51);
        longjmp(landing,1);
    }
    c->esp+=4;
}
int main(void)""")
    harness = harness.replace("(void)c; wr32(bp+h->offset,", """
    if (throwing) {
        assert(c->ebp==bp && c->ebx==17 && c->esi==34 && c->edi==51 && c->ecx==68);
    }
    wr32(bp+h->offset,""").replace("static int throwing;", "")
    return code + "static int throwing;\n" + harness.replace("    wr32(o->unwind, 0);", r"""
    throwing=1;
    if (!setjmp(landing)) {
        c.esp=bp+4; c.ebp=0xf00d;
        wr32(c.fs_base,0xffffffffu);
        xb_fn_00001000(&c);
        abort();
    }
    wr32(o->unwind, 0);""")


def checked_return(root):
    # In checked memory mode distinguish the state at a RET read fault
    # after a failed fast check from a precise entry due to tracing.
    ws = fixture()
    ws.functions, ws.starts = {4096: {}}, [4096]
    ws.buf[:6] = bytes.fromhex("b82a000000 c3")
    code, _ = emit(ws, root)
    assert "xb_slow_00001000" not in code
    code = code.replace("(void)b;return 0;", "(void)b;return 1;")
    code = code.replace("return a<=sizeof mem-n;", "(void)a; (void)n; return 0;")
    return code + r"""
static XbCpu cpu;
static int seen;
u32 rd32(u32 addr) {
    assert(addr==0x700 && cpu.esp==addr && cpu.ecx==11 && cpu.edx==22);
    assert(cpu.eax==(w_watch ? 7u : 42u));
    ++seen;
    return 0x1234;
}
int main(void) {
    for (w_watch=0;w_watch<2;++w_watch) {
        cpu.eax=7; cpu.esp=cpu.ecx=cpu.edx=0;
        u64 v=xb_f_00001000(&cpu,0x700,11,22);
        assert(v==(((u64)0x704<<32)|42) && w_thread->ret==0x1234);
        assert(cpu.eax==42 && cpu.esp==0x704);
    }
    assert(seen==2);
    return 0;
}
"""


def sse(root):
    sys.path.insert(0, str(HERE.parents[1]/"x86_core"))
    from xbref import machine, vectors  # register SSE, SSE2 and packed integer ops
    ws = fixture()
    ws.functions = {4096: {}, 0x1140: {}}
    ws.starts = sorted(ws.functions)
    data = bytes.fromhex("0f58c1 660fefda f20f59e5 660ffefe e82c010000 0f58c7 c3")
    ws.buf[:len(data)] = data
    code, result = emit(ws, root)
    assert all(f"xmm{i}.bits" in code for i in range(8))
    m = machine.Machine(b"", 4096, bytes(machine.SCR_SIZE+machine.STK_SIZE))
    m.reset(machine.Vec([0]*7, 0, [0]*16, [0]*8))
    m.xmm = [[0x3f800000+(i+j)*1024 for j in range(4)] for i in range(8)]

    def snapshot():
        return "{" + ",".join("{" + ",".join(hex(x) for x in row) + "}" for row in m.xmm) + "}"

    initial = snapshot()
    for _, ins in sorted(result.walk.insns.items()):
        if ins.mn == "call":
            at_call = snapshot()
            m.xmm[7] = [0x40000000]*4
        elif ins.mn != "ret":
            m.ins = ins
            machine.OPS[ins.mn](m, ins)
    return code + f"""
static const u32 initial[8][4]={initial},at_call[8][4]={at_call},expected[8][4]={snapshot()};
""" + r"""
u32 rd32(u32 a) { return mem[a/4]; }
void wr32(u32 a,u32 b) { mem[a/4]=b; }
void xb_trap(XbCpu *c,u32 a,u32 n) { (void)c;(void)a;(void)n;abort(); }
void xb_call(XbCpu *c,u32 addr) {
    assert(addr==0x1140 && !memcmp(at_call,c->xmm,sizeof at_call));
    for (int i=0;i<4;i++) c->xmm[7][i]=0x40000000u;
    c->esp+=4;
    _mm_setcsr(0xbfc0);
}
int main(void) {
    XbCpu c={0};
    memcpy(c.xmm,initial,sizeof initial);
    c.esp=0x700; c.mxcsr=0x1f80;
    _mm_setcsr(0xffc0);
    xb_fn_00001000(&c);
    assert(!memcmp(expected,c.xmm,sizeof expected) && c.esp==0x704);
    assert((_mm_getcsr()&0xffc0)==0x1f80);
    return 0;
}
"""


@pytest.mark.skipif(sys.platform != "win32", reason="requires x64 Windows")
@pytest.mark.parametrize("name", ["14.38", "14.44", "clang"])
def test_wave_b(tmp_path, monkeypatch, name):
    monkeypatch.setattr(func, "PORT", True)
    clang = name == "clang"
    env = build.environment("14.44" if clang else name)
    cc = (Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if clang else
          Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe")
    flags = ["-Xclang", "-ffp-contract=off", "/clang:-mno-fma"] if clang else []
    for make in (cxx, sse, checked_return):
        code = make(tmp_path)
        assert len(code.splitlines()) <= 400
        (tmp_path/"probe.c").write_text(code)
        subprocess.run([cc, "/nologo", "/W4", "/WX", "/fp:strict", "/O2", "/std:c11", "/DW32_PORT=1",
                        *flags, f"/I{build.SHARED}", f"/I{build.RUNTIME/'core'}", "probe.c"],
                       cwd=tmp_path, env=env, check=True)
        subprocess.run([tmp_path/"probe.exe"], cwd=tmp_path, check=True, timeout=20)
