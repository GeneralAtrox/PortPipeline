"""Compare generated, SIMD and inlined code to the independent Java TcVmx.
Nearest existing: test_xb_wave18 tests liveness and WARP constant uploads.
"""
from pathlib import Path
import re
import random
from unittest.mock import patch
import shader_cuse as cu
import xb_nativise as native
import shutil
import subprocess
import tempfile
from types import SimpleNamespace as NS
import unittest

import xb_nativise_vmx as inline
import test_xb_leaf_abi as abi

vmx = inline.vmx
PORT = abi.PORT
N = 4096
EST = {"vexptefp", "vlogefp", "vrefp", "vrsqrtefp"}
SPECIAL = {"vmulfp", "vmsum3fp", "vmsum4fp", "vpermwi", "vrlimi", "vpkd3d", "vupkd3d"}
OPS = sorted(({k[3:] for k in vmx.H if k.startswith("xv_v")} - SPECIAL - {"vscr", "vspltis"})
             | {k+"128" for k in SPECIAL} | set(vmx.SAME) | set(vmx.VLOADS) | set(vmx.VSTORES)
             | {"lvsl", "lvsr", "lvsl128", "lvsr128", "vmaddfp128", "vmaddcfp128", "vnmsubfp128",
                "vsel128", "vspltisb", "vspltish", "vspltisw", "vspltisw128"})
JUDGED = [o for o in OPS if vmx.SAME.get(o, o) not in EST]


def expression(ft, op):
    # Render via the actual operand lifter. Replace just the immediates
    # with loop variables, covering every legal shuffle and shift value.
    i = NS(op=op, addr=0, ra=0, rb=5, vs=1, vd=4, va=1, vb=2, vc=3, simm=1,
           imm=5 if "d3d" in op else 13, z=3, mask=2, uimm=27, sh=14, perm=169, f={"va": 1, "vb": 2})
    ins = vmx.lift(ft, i)[0]
    if op in vmx.VSTORES:
        return f"{ins.fn}({vmx.X.render(ins.addr)}, v1); memcpy(&got, base, 16);"
    expr = vmx.X.render(ins.e)
    if op.startswith("vspltis"):
        bits = dict(b=8, h=16, w=32)[op[7]]
        mask = (1 << bits) - 1
        expr = f"xv_vspltis(((u32)((i & 31) - 16) & {mask}u) * {0xffffffff // mask}u)"
    else:
        fields = {"27": "i & 31", "14": "i & 15", "13": "i & 15", "169": "i & 255",
                  "3": "(i >> 4) & 3", "5": "i % 6", "2": "(i >> 6) & 3"}
        expr = re.sub(r"(?<=, )\d+\b", lambda m: fields[m[0]], expr)
    return f"got = {expr};"


def generated():
    ft = NS(vhelpers=set(), notes=[])
    cases = [f'case {k}: name = "{op}"; {expression(ft, op)} break;'
             for k, op in enumerate(JUDGED + sorted(EST))]
    assert set(vmx.SIMD).union(inline.EXTRA) <= ft.vhelpers
    return "\n".join(['#include "tc_rt.h"', '#include "xv_simd.h"', '#include <windows.h>',
                      '#include <stdio.h>', vmx.TYPEDEF, *vmx.helper_text(ft.vhelpers, port=True),
                      f"enum {{ N = {N}, OPS = {len(cases)}, REF = {len(JUDGED)} }};",
                      MAIN.replace("/* CASES */", "\n".join(cases))])


MAIN = r"""
u8 *tc_base;
int main(void) {
    FILE *f = NULL;
    if (fopen_s(&f, "cases.bin", "rb") || !f) return 10;
    u8 *reserve = VirtualAlloc(NULL, 12288, MEM_RESERVE, PAGE_NOACCESS);
    if (!reserve || (tc_base = VirtualAlloc(reserve + 4096, 4096, MEM_COMMIT, PAGE_READWRITE)) == NULL) return 11;
    for (int i = 0; i < N; ++i) {
        xv v1, v2, v3, v4;
        if (!fread(&v1,16,1,f) || !fread(&v2,16,1,f) || !fread(&v3,16,1,f) || !fread(&v4,16,1,f)) return 12;
        u32 pos = i & 16 ? 4080 : 0;
        u32 r5 = pos + (i & 15);
        u8 *base = tc_base + pos;
        for (int k = 0; k < OPS; ++k) {
            xv expected = {0};
            if (k < REF && !fread(&expected,16,1,f)) return 13;
            for (int mode = 1; mode >= 0; --mode) {
                xb_vmx_mode = mode;
                const char *name = NULL;
                xv got;
                for (int j = 0; j < 4; ++j) wr32(pos + 4u*j, v4.w[j]);
                switch (k) {
                    /* CASES */
                    default: return 14;
                }
                if (mode && k >= REF) expected = got;
                if (memcmp(&got,&expected,16)) {
                    printf("%s i=%d mode=%d\n",name,i,mode);
                    for (int j=0;j<4;++j) printf("%08x %08x\n",got.w[j],expected.w[j]);
                    return 15;
                }
            }
        }
    }
    if (getc(f) != EOF) return 16;
    fclose(f);
    printf("PASS %d x %d Java and %d estimate models\n",N,REF,OPS-REF);
    return 0;
}
"""


@unittest.skipUnless(shutil.which("cl") and shutil.which("javac"), "needs VS x64 and JDK")
class Judge(unittest.TestCase):
    def test_oracle(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            java = PORT.parent / "ghidra_scripts"
            subprocess.run(["javac", "-d", tmp, *java.glob("TcVmx*.java"), java / "TcSeedx.java",
                            PORT / "tools/XbVmxOracle.java"], cwd=tmp, check=True)
            subprocess.run([Path(shutil.which("javac")).with_name("java.exe"), "-Xmx192m", "-cp", tmp, "XbVmxOracle", str(N), *JUDGED], cwd=tmp, check=True)
            code = generated()
            fast = inline.vector_inline(code)
            for name in set(vmx.SIMD).union(inline.EXTRA):
                self.assertIn(name + "_k(", fast)
            for variant in (code, fast):
                (root / "probe.c").write_text("#define XV_SIMD_NO_CHECK\n" + variant)
                abi.run_c(root, ["probe.c", PORT.parent / "runtime/tc_ppc.c"], simd=True)


    def test_constants(self):
        sh = NS(kind="vs", steps=[("alu", (), None)], literal_regs={})
        alu = dict(vop=0, sop=23, sclamp=True, sel=[1]*3, reg=[0]*3, neg=[False]*3)
        header = cu.shader_extra.relative_const({}) + "\nint xb_a0 = 0; if (p0) { xb_a0 = (int)s; }"
        with patch.object(cu, "alu_fields", return_value=alu):
            for offset in range(256):
                text = header + f" float4 a = xb_crel(xb_a0 + {offset});"
                prefix = cu.relative_prefix(sh, text)
                for a0 in range(2):
                    self.assertLess(min(255, offset + a0), prefix)
                alu["sclamp"] = False
                self.assertEqual(cu.relative_prefix(sh, text), 256)
                alu["sclamp"] = True

    def test_spill_and_ppc(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            gen = root / "gen"
            gen.mkdir()
            src = gen / "fn_81000000.c"
            text = "\n".join(['#include "tc_rt.h"', vmx.TYPEDEF, *vmx.helper_text(["xv_ldv", "xv_stv"]),
                              SPILL])
            src.write_text(text)
            ref = root / "ref.c"
            ref.write_text(text.replace("fn_81000000", "reference"))
            fast, = native.optimised_sources([src], root, native.PASSES, {0x81000000: 0}, set())
            self.assertLess(fast.read_text().count("xv_stv(127u,"), text.count("xv_stv(127u,"))
            self.assertIn("xb_stack_local(", fast.read_text())
            rng = random.Random(0x360144)
            mask = (1 << 64) - 1
            with (root / "math.bin").open("wb") as stream:
                for i in range(16384):
                    edge = [0, 1, mask, 1 << 63, mask >> 1, 0xffffffff, 0x80000000, 1 << 32]
                    a, b = (edge[i // 8], edge[i % 8]) if i < 64 else (rng.getrandbits(64), rng.getrandbits(64))
                    n = i & 127
                    add, sub = a + b + (i & 1), b - a - 1 + (i & 1)
                    for x in (a, b, add, add >> 64, sub, int(sub >= 0), a << n, a >> n,
                              (a << (n % 64)) | (a >> (64 - n % 64))):
                        stream.write((x & mask).to_bytes(8, "little"))
            (root / "math.c").write_text(MATH)
            abi.run_c(root, [ref, fast, "math.c", PORT.parent / "runtime/tc_ppc.c"], simd=True)


SPILL = r"""
extern __declspec(thread) u32 tc_sp;
void fn_81000000(void) {
    u32 sp0 = tc_sp;
    xv v127 = xv_ldv(127u);
    xv v0 = xv_ldv(0u);
    v127.w[1] += rd32(sp0);
    xv_stv(127u, v127);
    if (v0.w[2] & 1u) {
        v127.w[3] ^= rd32((u32)((u64)sp0 + 4ull));
        xv_stv(127u, v127);
    } else {
        xv_stv(127u, v0);
    }
    wr32(sp0, v127.w[1]);
}
"""

MATH = r"""
#include "tc_rt.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>
__declspec(thread) u32 tc_vr[128][4], tc_sp;
static u8 mem[256];
u8 *tc_base = mem;
void reference(void);
void fn_81000000(void);
int main(void) {
    FILE *f = NULL;
    u32 original[128][4], saved[128][4];
    u8 before[256], after[256];
    assert(!fopen_s(&f, "math.bin", "rb"));
    for (unsigned i=0; i<16384; ++i) {
        u64 v[9];
        u32 ca;
        assert(fread(v,sizeof v,1,f));
        assert(ppc_adde(v[0],v[1],i&1,&ca)==v[2] && ca==v[3]);
        assert(ppc_subfe(v[0],v[1],i&1,&ca)==v[4] && ca==v[5]);
        assert(ppc_sld(v[0],i)==v[6] && ppc_srd(v[0],i)==v[7]);
        assert(ppc_rldicl(v[0],(int)(i&63),0)==v[8]);
        memset(tc_vr,(int)(i&255),sizeof tc_vr);
        memcpy(tc_vr[0], v, 16);
        memcpy(tc_vr[127], v+2, 16);
        tc_sp = i%249;
        memset(mem, 0x55, sizeof mem);
        wr64(tc_sp, v[1]);
        memcpy(original,tc_vr,sizeof original); memcpy(before,mem,sizeof mem);
        reference();
        memcpy(saved,tc_vr,sizeof saved); memcpy(after,mem,sizeof mem);
        memcpy(tc_vr,original,sizeof original); memcpy(mem,before,sizeof mem);
        fn_81000000();
        assert(!memcmp(tc_vr,saved,sizeof saved) && !memcmp(mem,after,sizeof after));
    }
    fclose(f);
    return 0;
}
"""
