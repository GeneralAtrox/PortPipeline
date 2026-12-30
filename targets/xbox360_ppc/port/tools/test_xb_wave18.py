"""Wave 18 image-free checks. Reuse Wave 17's x64 VS runner for offscreen WARP."""
from types import SimpleNamespace
from pathlib import Path
import os
import subprocess
import tempfile
import shutil
import unittest
from unittest.mock import patch

import xb_build_flags as flags
import xb_nativise as native
import xb_vlive as live
import shader_cuse as cu
import test_xb_wave17 as w17


def guest(body, pc=0x81000000):
    return f"void fn_{pc:08x}(void) {{ {body} }}"


class Stores(unittest.TestCase):
    store = "xv_stv(0x7fu, v127);"

    def test_paths(self):
        st = self.store
        for body in ("if (x) {" + st + "} else {" + st + "}",
                     "if(x)goto L_1;" + st + "goto L_2;L_1:;" + st + "L_2:;",
                     "goto L_1;L_1:;" + st, "L_0:;if(x)goto L_0;" + st):
            src = guest(st + body + "return;")
            out, n = live.eliminate(src, {})
            # A back edge with no guaranteed overwrite is conservative.
            if "L_0" in body:
                self.assertEqual(out, src)
            else:
                self.assertEqual(n, 1)
                self.assertEqual(out, src.replace(st, ";", 1))

    def test_self_spill(self):
        copy = "xv_stv(0x7fu,xv_ldv(127u));"
        other = "xv_stv(0u,xv_ldv(127u));"
        src = guest(self.store + copy + other)
        self.assertEqual(live.eliminate(src, {}), (src.replace(copy, ";"), 1))

    def test_observers(self):
        st = self.store
        for body in ("return;", "if(x){" + st + "}", "if(x)goto L_1;" + st + "L_1:;",
                     "if(x){v127=xv_ldv(127u);}" + st, "tc_call(p,&a);" + st,
                     "tc_callf(0x81000004u,&a);" + st, "xb_host();" + st, "external();" + st,
                     "if(x)return;" + st, "setjmp(buf);" + st, "tc_vr[127][0]=0;" + st,
                     "xv_ldv(k);" + st, "while(x){" + st + "}"):
            src = guest(st + body)
            self.assertEqual(live.eliminate(src, {}), (src, 0), body)

    def test_interprocedural(self):
        st = self.store
        call = "(void)tc_call(0x81000004u, &a);"
        leaf = "v0 = xv_ldv(0u);" + st + "xv_stv(0u, v0);"
        graphs = {0x81000004: live.graph(guest(leaf)), 0x81000008: live.graph(guest(call))}
        facts = live.summaries(graphs, set())
        through = "tc_call(0x81000008u,&a);"
        src = guest(st + "xv_stv(0u, v0);xv_stv(4u, v4);" + through + "return;")
        self.assertEqual(live.eliminate(src, facts), (src.replace(st, ";", 1), 1))
        self.assertEqual(live.eliminate(src, {}), (src, 0))

    def test_generated_carry(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            gen = out / "gen"
            gen.mkdir()
            pcs = [0x81000000, 0x81000004]
            paths = [gen / f"fn_{pc:08x}.c" for pc in pcs]
            st = self.store
            paths[0].write_text(guest(st + "tc_call(0x81000004u, &a);v127 = xv_ldv(127u);" + st))
            paths[1].write_text(guest("return;", pcs[1]))

            def build():
                return native.optimised_sources(paths, out, ("vector_carry", "vector_stores"),
                                                dict(zip(pcs, range(2))), set())[0].read_text()
            text = build()
            self.assertIn("xb_tc_call_slot_nv", text)
            self.assertEqual(text.count(st), 1)
            self.assertNotIn("xv_ldv", text)
            paths[1].write_text(guest("v127 = xv_ldv(127u);", pcs[1]))
            self.assertEqual(build().count(st), 2)


class Compiler(unittest.TestCase):
    def test_routing(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"XB_GEN_OPT": "O2", "XB_GEN_HOT": "1"}):
            root = Path(tmp)
            gen = root / "gen"
            gen.mkdir()
            fast, wait = [gen / f"fn_{pc}.c" for pc in ("81000000", "81000004")]
            fast.write_text(guest("return;"))
            wait.write_text(guest("while(rd32(p)){}"))
            host = root / "xb_gpu.c"
            base = ["/O1", "/MP", "/fp:strict", "/W4", "/WX"]
            args = (base, [fast, wait, host], set(), {}, {fast.stem, wait.stem})
            groups = flags.compile_groups(*args, clang="clang-cl")
            routes = {s: fl for fl, _, files in groups for s in files}
            self.assertTrue(set(flags.CLANG_FLAGS) <= set(routes[fast]))
            self.assertNotIn("/MP", routes[fast])
            self.assertIn("/O1", routes[wait])
            self.assertIn("/MP", routes[host])
            self.assertIn("/O2", routes[host])
            self.assertIsNone(flags.guest_compiler("msvc", os.environ))
            with patch.object(shutil, "which", return_value=None):
                self.assertIsNone(flags.guest_compiler("clang-cl", {}))
            self.assertIn("/Ob3", flags.compile_groups(*args)[0][0])
            self.assertNotEqual(flags.runtime_signature([fast]), flags.runtime_signature([fast], wait))

    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_guest(self):
        with tempfile.TemporaryDirectory(prefix="guest smoke ") as tmp:
            out = Path(tmp)
            gen = out / "gen"
            gen.mkdir()
            vmx = live.vmx.vmx
            head = ['#include "tc_rt.h"', vmx.TYPEDEF, *vmx.helper_text(["xv_stv", "xv_ldv"], port=True)]
            caller, callee = [gen / f"fn_{pc}.c" for pc in ("81000000", "81000004")]
            caller.write_text("\n".join(head + [guest("""
                TcArgs a = {0};
                xv v127 = xv_ldv(127u);
                v127.w[1] += rd8(0u);
                xv_stv(127u, v127);
                (void)tc_call(0x81000004u, &a);
                v127 = xv_ldv(127u);
                v127.w[2] += 2;
                xv_stv(127u, v127);
            """)]))
            callee.write_text(guest("return;", 0x81000004))
            inputs = native.optimised_sources([caller, callee], out, native.PASSES, {0x81000000: 0, 0x81000004: 1}, set())
            text = inputs[0].read_text()
            self.assertIn('#include "xb_nativise_vmx.h"', text)
            self.assertEqual(text.count("xv_stv(127u,"), 1)
            harness = out / "main.c"
            harness.write_text(r"""
#include "xb_nativise.h"
static u8 x = 7;
u8 *tc_base = &x;
__declspec(thread) u32 tc_vr[128][4];
void fn_81000000(void);
void fn_81000004(void);
u64 xb_tc_call_slot_nv(unsigned slot, const TcArgs *args) {
    (void)slot; (void)args; fn_81000004(); return 0;
}
int main(void) {
    tc_vr[127][1] = 5;
    fn_81000000();
    return tc_vr[127][1] != 12 || tc_vr[127][2] != 2;
}
""")
            llvm = flags.guest_compiler("clang-cl", os.environ)
            for cc in ([None, llvm] if llvm else [None]):
                obj = out / ("llvm" if cc else "msvc")
                obj.mkdir()
                base = ["/nologo", "/c", "/O1", "/W4", "/WX", "/MP", "/fp:strict", "/DTC_PORT",
                        "/std:c++20", "/EHsc", "/permissive-", "/utf-8", f"/I{w17.PORT.parent / 'runtime'}",
                        f"/I{w17.RT}", f"/Fo{obj}\\"]
                groups = flags.compile_groups(base, inputs + [harness], set(), {}, clang=cc)
                for cmd in flags.compile_batches(out, "cl", cc, groups):
                    subprocess.run(cmd, cwd=out, check=True)
                exe = obj / "guest.exe"
                subprocess.run(["link", "/nologo", "/WX", f"/OUT:{exe}", *obj.glob("*.obj")], cwd=out, check=True)
                subprocess.run([exe], check=True)


class Constants(unittest.TestCase):
    def test_prefix(self):
        sh = SimpleNamespace(kind="vs", steps=[], literal_regs={})
        src = cu.shader_extra.relative_const({}) + "\nint xb_a0 = 0; float4 t = xb_crel(xb_a0 + 31);"
        self.assertEqual(cu.relative_prefix(sh, src), 32)
        self.assertEqual(cu.relative_prefix(sh, src + " t += c[33];"), 48)
        self.assertEqual(cu.relative_prefix(sh, src + " t += c[k];"), 256)
        self.assertEqual(cu.relative_prefix(sh, src + " xb_a0 = x;"), 256)
        self.assertEqual(cu.relative_prefix(sh, src + " t += xb_crel(k);"), 256)
        sh.steps = [("alu", (), None)]
        a = dict(vop=0, sop=23, sclamp=True, sel=[1]*3, reg=[0]*3, neg=[False]*3)
        src += " if (p0) { xb_a0 = (int)s; }"
        with patch.object(cu, "alu_fields", return_value=a):
            self.assertEqual(cu.relative_prefix(sh, src), 48)
            a["sclamp"] = False
            self.assertEqual(cu.relative_prefix(sh, src), 256)
        self.assertEqual(cu.groups(src), cu.ALL)

    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_window(self):
        src = (w17.RT / "xb_gpu_bind.h").read_text()
        w17.Wave17().build(src[src.index("static UINT vs_upload_count"):src.index("/* A buffer mapped")] + WINDOW)


WINDOW = r"""
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")
int main(void)
{
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    ID3D11DeviceContext1 *ctx1;
    ID3D11Buffer *cb, *out, *read;
    ID3D11UnorderedAccessView *uav;
    ID3D11ComputeShader *cs;
    ID3DBlob *code;
    D3D11_BUFFER_DESC desc = {8192, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_MAPPED_SUBRESOURCE map;
    float data[2048] = {0}, expected[1024];
    UINT first = 16, count;
    const UINT bits[] = {0x80000000, 0x7fc00003, 1};
    const char shader[] = "cbuffer B { uint4 c[256]; }; RWStructuredBuffer<uint4> output : register(u0);"
                          "[numthreads(256,1,1)] void main(uint i:SV_GroupIndex) { output[i] = c[i]; }";
    CHECK(vs_upload_count(data, 256) == 16);
    for (unsigned k = 0; k < 256; k++) {
        memcpy(data + 4*k + 3, bits + k%3, 4);
        CHECK(vs_upload_count(data, 256) == (k/16 + 1)*16);
    }
    memset(data + 64 + 4*35, 0, 4096);
    count = vs_upload_count(data + 64, 256);
    CHECK(count == 48);
    memcpy(expected, data + 64, 4096);
    memset(data + 64 + 4*count, 0xa5, 4096);
    CHECK(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &ctx)));
    CHECK(SUCCEEDED(ID3D11DeviceContext_QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **)&ctx1)));
    CHECK(SUCCEEDED(D3DCompile(shader, sizeof shader - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &code, NULL)));
    CHECK(SUCCEEDED(ID3D11Device_CreateComputeShader(dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &cs)));
    CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(dev, &desc, NULL, &cb)));
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, data, 0, 0);
    desc.ByteWidth = 4096;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = 16;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(dev, &desc, NULL, &out)));
    CHECK(SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)out, NULL, &uav)));
    desc.MiscFlags = desc.StructureByteStride = desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(dev, &desc, NULL, &read)));
    ID3D11DeviceContext1_CSSetConstantBuffers1(ctx1, 0, 1, &cb, &first, &count);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &uav, NULL);
    ID3D11DeviceContext_CSSetShader(ctx, cs, NULL, 0);
    ID3D11DeviceContext_Dispatch(ctx, 1, 1, 1);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)read, (ID3D11Resource *)out);
    CHECK(SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)read, 0, D3D11_MAP_READ, 0, &map)));
    CHECK(!memcmp(expected, map.pData, sizeof expected));
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)read, 0);
    return 0;
}
"""


if __name__ == "__main__":
    unittest.main()
