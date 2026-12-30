"""Random x87 runs in doubles against the same runs one call at a time.
Nearest existing: x86_core/tests/test_inline_x87.py checks single operations
against xbref. Here those operations are the reference for w32_double.
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "port/tools"))
import w32_double

CORE = HERE.parents[1] / "x86_core"
PROGRAMS, ROUNDS = 300, 400


class Step:
    def __init__(self, at):
        self.at, self.labels = at, ()


def program(rng):
    """Statements in the spelling of w32_fast, and the registers in use."""
    first = depth = rng.randrange(5)
    lines = []
    ops = ["XB_FADD", "XB_FSUB", "XB_FMUL", "XB_FMUL", "XB_FDIV", "XB_FSUBR", "XB_FDIVR"]
    for at in range(1, rng.randint(6, 40)):
        word = f"ram+{4*rng.randrange(32)}"
        wide = f"ram+{8*rng.randrange(16)}"
        kind = rng.choice(["fld32"]*4 + ["op32"]*4 + ["opst"]*5 + ["store"]*3 + ["fldst", "fld64", "op64", "fild",
                          "fldc", "xch", "sign", "abs", "sqrt", "com32", "comst", "copy", "opint", "store64", "eax"])
        if kind in ("fld32", "fldst", "fld64", "fild", "fldc") and depth == 8 or kind == "fldst" and not depth:
            kind = "store"
        if not depth and kind not in ("fld32", "fld64", "fild", "fldc", "eax"):
            kind = "fld32"
        i, pop = rng.randrange(max(1, depth)), rng.random() < .6
        pops = " xb_fpop(c);" * pop
        text = {
            "fld32": f"xb_fld32(c, w_get32({word}));",
            "fld64": f"xb_fld64(c, w_get64({wide}));",
            "fild": f"xb_fild(c, (s32)w_get32({word}));",
            "fldst": f"xb_fldst(c, {i}u);",
            "fldc": f"xb_fldc(c, {rng.choice([0, 6])}u);",
            "op32": f"xb_fop_m32(c, {rng.choice(ops)}, w_get32({word}));",
            "op64": f"xb_fop_m64(c, {rng.choice(ops)}, w_get64({wide}));",
            "opint": f"xb_fop_int(c, {rng.choice(ops)}, (s32)(s16)w_get16({word}));",
            "opst": f"xb_fop_st(c, {rng.choice(ops)}, {i}u, 0u);{pops}" if rng.random() < .6 else
                    f"xb_fop_st(c, {rng.choice(ops)}, 0u, {i}u);",
            "xch": f"xb_fxch(c, {i}u);", "sign": "xb_fchs(c);", "abs": "xb_fabs(c);", "sqrt": "xb_fsqrt(c);",
            "com32": f"xb_fcom_m32(c, w_get32({word}));{pops}",
            "comst": f"xb_fcom_st(c, {i}u, 1u);{pops}",
            "copy": f"xb_fstst(c, {i}u);{pops}",
            "store": f"w_put32({word}, xb_fst32(c));{pops}",
            "store64": f"{{ u64 t = xb_fst64(c); w_put64({wide}, t); }}{pops}",
            "eax": "eax = (eax & 0xffff0000u) | (xb_fnstsw(c));",
        }[kind]
        depth += (kind in ("fld32", "fld64", "fild", "fldst", "fldc")) - ("xb_fpop" in text)
        if "ram" in text and rng.random() < .3:
            text = f"if (!W_READ({rng.randrange(64)}u)) W_BAIL({at}u) " + text
        lines.append(text)
    return first, lines


PRELUDE = """
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include "xb_x87_chop.h"
#include "xb_x87_double.h"
#define W_BAIL(at) { pc=(at); goto bail; }
#define W_READ(i) (good[i])
static jmp_buf stop;
static u8 good[64];
static u32 bails,whole;
void xb_x87_stop(XbCpu *c,const char *why) { (void)c; (void)why; longjmp(stop,1); }
static u32 w_get16(const u8 *p) { u16 v; memcpy(&v,p,2); return v; }
static u32 w_get32(const u8 *p) { u32 v; memcpy(&v,p,4); return v; }
static u64 w_get64(const u8 *p) { u64 v; memcpy(&v,p,8); return v; }
static void w_put32(u8 *p,u32 v) { memcpy(p,&v,4); }
static void w_put64(u8 *p,u64 v) { memcpy(p,&v,8); }
"""
MAIN = """
static u32 seed=77;
static u32 next(void) { seed=seed*1664525u+1013904223u; return (seed>>16)^(seed<<13); }
static u32 word(u32 level)
{
    u32 r=next(),k=next()%40,e=120+next()%16;
    if (k<level) return k%4==0 ? r&0x807fffff : k%4==1 ? r&0x80000000 : k%4==2 ? r : (r&0x807fffff)|((next()&1 ? 1u : 253u)<<23);
    if (k==20) return next()%2 ? 0 : 0x3f800000;
    if (k==21) return next()%200;
    return (r&(next()%3 ? 0x807fffff : 0x80700000))|(e<<23);
}
typedef struct { XbCpu c; u8 ram[128]; u32 eax; int stopped; } State;
static void run(State *s,Form *f)
{
    s->stopped=setjmp(stop);
    if (!s->stopped) f(&s->c,s->ram,&s->eax,1);
}
int main(void)
{
    for (u32 p=0;p<sizeof table/sizeof *table;++p) for (u32 n=0;n<ROUNDS;++n) {
        State a={0},b;
        u32 level=n%4==3 ? 12 : n%4==2 ? 2 : 0;
        for (u32 i=0;i<32;++i) { u32 v=word(level); memcpy(a.ram+4*i,&v,4); }
        for (u32 i=0;i<16;++i) if (next()%2) {
            u64 v=((u64)next()<<32|next());
            v=(v&0x800fffffffffffffull)|((u64)(1000+next()%46)<<52);
            memcpy(a.ram+8*i,&v,8);
        }
        for (u32 i=0;i<64;++i) good[i]=next()%200!=0 || level<2;
        a.c.fcw=0x27f; a.c.fempty=255; a.c.ftop=next()&7; a.c.fsw=XF_PE;
        if (setjmp(stop)) continue; /* a refused operand in the setup */
        for (u32 i=0;i<table[p].depth;++i) {
            xb_fld32(&a.c,word(level));
            xb_fop_m32(&a.c,next()%3 ? XB_FMUL : XB_FADD,word(0));
        }
        a.c.fsw=(next()&0x4700)|(next()%50 ? XF_PE : 0);
        if (next()%50==0) a.c.fcw=next()%2 ? 0x37f : 0xe7f;
        b=a;
        run(&a,table[p].plain);
        run(&b,table[p].fast);
        if (a.stopped && b.stopped) continue;
        for (u32 i=0;i<8;++i) if (a.c.fempty>>i&1) a.c.st[i]=b.c.st[i];
        for (u32 i=0;i<8;++i) if (a.c.st[i].sig!=b.c.st[i].sig || a.c.st[i].se!=b.c.st[i].se) {
            printf("program %u round %u register %u: %016llx %04x, not %016llx %04x\\n",p,n,i,
                b.c.st[i].sig,b.c.st[i].se,a.c.st[i].sig,a.c.st[i].se);
            return 1;
        }
        if (a.stopped!=b.stopped || a.eax!=b.eax || a.c.fsw!=b.c.fsw || a.c.ftop!=b.c.ftop ||
            a.c.fempty!=b.c.fempty || memcmp(a.ram,b.ram,sizeof a.ram)) {
            printf("program %u round %u: eax %x fsw %x top %u tags %x, not %x %x %u %x\\n",p,n,
                b.eax,b.c.fsw,b.c.ftop,b.c.fempty,a.eax,a.c.fsw,a.c.ftop,a.c.fempty);
            return 1;
        }
    }
    printf("whole %u bails %u\\n",whole,bails);
    return 0;
}
"""


def source():
    rng, out, table, runs = random.Random(53), [PRELUDE.replace("ROUNDS", str(ROUNDS))], [], 0
    out.append("typedef void Form(XbCpu *c,u8 *ram,u32 *pa,u32 pc);")
    for n in range(PROGRAMS):
        depth, lines = program(rng)
        plain = "".join(f"\n    case {at}u: " + re.sub(r"^if .*? W_BAIL\(\d+u\) ", "", text)
                        for at, text in enumerate(lines, 1))
        texts = list(lines)
        runs += w32_double.runs([Step(at) for at in range(1, len(lines)+1)], texts, lambda at: None)
        fast = "\n    ".join(t for t in texts if t != ";")
        out.append(f"static void plain_{n}(XbCpu *c,u8 *ram,u32 *pa,u32 pc)\n{{\n    u32 eax=*pa;\n"
                   f"    switch (pc) {{{plain}\n    }}\n    *pa=eax;\n}}")
        out.append(f"static void fast_{n}(XbCpu *c,u8 *ram,u32 *pa,u32 pc)\n{{\n    u32 eax=*pa;\n    {fast}\n"
                   f"    *pa=eax; ++whole; return;\nbail:\n    *pa=eax; ++bails; plain_{n}(c,ram,pa,pc);\n}}")
        table.append(f"{{plain_{n},fast_{n},{depth}}}")
    out.append("static const struct { Form *plain,*fast; u32 depth; } table[]={%s};" % ",\n".join(table))
    return "\n".join(out) + MAIN.replace("ROUNDS", str(ROUNDS)), runs


def test_unbounded_values_are_tested():
    """A product of products leaves the proven range, so it is checked."""
    lines = ["xb_fld32(c, w_get32(ram+0));"] + ["xb_fop_st(c, XB_FMUL, 0u, 0u);"]*5
    text = w32_double.convert(lines, range(1, 7))
    assert text.count("xb_d_near(") == 2
    assert "W_BAIL(4u)" in text and "W_BAIL(6u)" in text


@pytest.mark.parametrize("stop", ["goto L_00401000;", "xb_ftrans(c, 0xfeu);", "w_thread->fault_pc = 0x1u;",
                                  "xb_fldcw(c, w_get16(ram+0));", "xb_fnclex(c);", "@SAVE1:2@"])
def test_run_ends_at_anything_that_sees_the_registers(stop):
    lines = ["xb_fld32(c, w_get32(ram+0));", "xb_fop_m32(c, XB_FMUL, w_get32(ram+4));",
             "xb_fop_m32(c, XB_FADD, w_get32(ram+8));", "w_put32(ram+0, xb_fst32(c)); xb_fpop(c);"]
    texts = lines + [stop] + lines
    assert w32_double.runs([Step(at) for at in range(1, 10)], texts, lambda at: None) == 2
    assert texts[4] == stop


@pytest.mark.skipif(os.getenv("VSCMD_ARG_TGT_ARCH") != "x64", reason="requires x64 MSVC")
@pytest.mark.parametrize("options", [("/O2",), ("/O2", "/arch:AVX2")])
def test_runs_match_single_steps(tmp_path, options):
    text, runs = source()
    assert runs > PROGRAMS*3//4
    (tmp_path / "runs.c").write_text(text)
    exe = tmp_path / "runs.exe"
    compiler = os.getenv("W32_CLANG", "cl")
    extra = ["-Xclang", "-ffp-contract=off", "-Wno-unused-label"] if "clang" in Path(compiler).name else []
    subprocess.run([compiler, "/nologo", "/std:c11", *options, "/W4", "/WX", "/fp:strict", "/wd4189", "/wd4100", "/wd4101",
                    "/wd4102", "/wd4702", "/wd4127", *extra, f"/I{CORE / 'runtime'}", f"/I{HERE.parent / 'runtime'}",
                    f"/Fe{exe}", "runs.c", *[str(CORE / f"runtime/xb_x87{s}.c") for s in ("", "_num", "_conv", "_chop")]],
                   cwd=tmp_path, check=True)
    result = subprocess.run([exe], capture_output=True, text=True)
    assert not result.returncode, result.stdout
    whole, bails = map(int, result.stdout.split()[1::2])
    assert bails > 1000 and whole > PROGRAMS*ROUNDS//2
