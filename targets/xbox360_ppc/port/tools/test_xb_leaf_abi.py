"""Compile the generated fast and slot routes into one differential test in an x64 VS shell."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import xb_leaf_abi as leaf
import xb_nativise as native

PORT = Path(__file__).resolve().parents[1]
PROTO = "f64 fn_81000004(u64 arg_r3, u64 arg_r10, f64 arg_f13)"
LEAF = f"""
#include "tc_rt.h"
extern __declspec(thread) u32 tc_sp, tc_r12, tc_vr[128][4];
{PROTO}
{{
    wr64(tc_sp - 8, arg_r3);
    wr64(tc_sp + 16, rd64(tc_sp + 80) ^ arg_r10);
    tc_vr[99][3] = tc_r12;
    return arg_f13;
}}
{PROTO};
void xg_81000004(const u64 *r, const f64 *f, u64 *out_r3, f64 *out_f1)
{{
    (void)r; (void)f; (void)out_r3; (void)out_f1;
    *out_f1 = (f64)fn_81000004(r[0], r[7], f[12]);
}}
"""
VALUES = [f"{2**54 + i}ull" for i in range(8)] + [f"{i}.25" for i in range(12)] + ["arg_f1"]
VALUES += [f"rd64({208 + 8*i}u)" for i in range(8)] + ["128u", "0x700ff000u"]
PACK = "\n".join(f"a.{k} = {v};" for (k, _), v in zip(leaf.FIELDS, VALUES))
SECOND = "\n".join(f"a.{k} = {v};" for (k, _), v in zip(leaf.FIELDS, VALUES) if k.startswith("s["))
CALLER = f"""
#include "tc_rt.h"
f64 fn_81000000(f64 arg_f1)
{{
    TcArgs a = {{0}};
    f64 f1;
    {PACK}
    (void)tc_call(0x81000004u, &a);
    {SECOND}
    f1 = tc_callf(0x81000004u, &a);
    return f1;
}}
"""
MAIN = r"""
#include "xb_leaf.h"
#include <string.h>
static u8 arena[512], ref[512];
u8 *tc_base = arena;
__declspec(thread) u32 tc_sp, tc_r12, tc_vr[128][4];
__declspec(thread) u64 xb_last_r;
__declspec(thread) f64 xb_last_f;
static int fast, hits;
typedef XbLeafThunk XbThunk;
static int s_call_fast = 1, xb_padlog, g_perf_live, qa_watching, xb_suspends, xb_vmx_mode, s_listed = 1;
static u8 touched[2] = {0, 1}, *s_touched = touched;
static u32 s_trace[32], s_trace_n;
static const u64 *tc_nv;
static struct { u32 addr; XbThunk fn; } xb_fn_table[2];
/* READY */
f64 tc_lastf(void) { return xb_last_f; }
f64 fn_81000000(f64);
void xg_81000004(const u64 *, const f64 *, u64 *, f64 *);
u64 xb_tc_call_slot(unsigned slot, const TcArgs *a) {
    u32 saved = tc_sp;
    f64 result = 0;
    hits += (int)slot;
    tc_sp = a->sp[0];
    tc_r12 = a->r12[0];
    xb_last_r = a->r[0];
    xg_81000004(a->r, a->f, &xb_last_r, &result);
    xb_last_f = xb_leaf_float(result, a->f[0]);
    tc_sp = saved;
    return xb_last_r;
}
u64 xb_tc_call_slot_nv(unsigned s, const TcArgs *a) { return xb_tc_call_slot(s, a); }
int main(void) {
    u32 saved[128][4];
    xb_fn_table[1].addr = 0x81000004u;
    if (xb_leaf_ready(1, xg_81000004)) return 3;
    xb_fn_table[1].fn = xg_81000004;
    xb_suspends = 1;
    if (xb_leaf_ready(1, xg_81000004)) return 4;
    xb_suspends = 0;
    const u64 inputs[] = {0x8000000000000000ull, 0x7ff8f1f1f1f1f1f1ull, 0x7ff80123456789abull};
    u64 seed = 0x1440352919ull;
    for (int i = 0; i < 16384; ++i) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        s_trace_n = 0;
        f64 input, result, expected = 0;
        memcpy(&input, i < 3 ? inputs+i : &seed, 8);
        hits = 0;
        for (fast = 0; fast <= 1; ++fast) {
            memset(arena, (int)(seed & 255u), sizeof arena);
            memset(tc_vr, 0xcc, sizeof saved);
            tc_sp = 368;
            tc_r12 = 0;
            xb_last_r = 0;
            xb_last_f = 0;
            wr32(120, 0x700ff000u);
            s_call_fast = fast;
            result = fn_81000000(input);
            if (hits != 2 || tc_sp != 368 || tc_r12 != 0x700ff000u ||
                xb_last_r != (1ull << 54) || memcmp(&result, &xb_last_f, 8)) return 1;
            if (!fast) {
                expected = result;
                memcpy(ref, arena, sizeof ref);
                memcpy(saved, tc_vr, sizeof saved);
            } else if (memcmp(ref, arena, sizeof ref) || memcmp(saved, tc_vr, sizeof saved) ||
                       memcmp(&expected, &result, 8)) return 2;
        }
    }
    return s_trace_n != 2 || s_trace[1] != 0x81000004u;
}
"""


def run_c(tmp, files, simd=False):
    for cc in ("cl", "clang-cl"):
        if not shutil.which(cc):
            raise RuntimeError(f"missing {cc}")
        flags = ["/nologo", "/W4", "/WX", "/O2", "/fp:strict", "/DTC_PORT",
                 f"/I{PORT.parent / 'runtime'}", f"/I{PORT / 'runtime'}"]
        if simd and cc == "clang-cl":
            flags.extend(["/clang:-mavx2", "/clang:-mfma"])
        subprocess.run([cc, *flags, *files, "/Fetest.exe"], cwd=tmp, check=True)
        subprocess.run([tmp / "test.exe"], cwd=tmp, check=True)


class Calls(unittest.TestCase):
    def test_exclusions(self):
        for risk in ("tc_call(0, 0);", "xb_eh_slot();", "setjmp();", "tc_nv[0];"):
            self.assertIsNone(leaf.signature(0x81000004, LEAF.replace("return arg_f13;", risk)))
        slots = {1: leaf.signature(0x81000004, LEAF)}
        call = CALLER.replace("tc_callf(0x81000004u", "xb_tc_callf_slot(1u")
        for bad in (call.replace("a.sp", "a.ip"), call.replace("a.r[1]", "a.r[0]"),
                    call.replace("return f1;", "tc_call(0, &a); return f1;")):
            self.assertEqual(leaf.apply(bad, slots), bad)

    def test_mixed(self):
        slots = {1: leaf.signature(0x81000004, LEAF)}
        mixed = CALLER.replace("tc_call(0x81000004u", "xb_tc_call_slot(1u")
        text = leaf.apply(mixed, slots)
        self.assertEqual(text.count("xb_leaf_ready(1u, xg_81000004)"), 1)
        self.assertIn("TcArgs a = {0};", text)
        self.assertIn("a.sp[0] = 128u;", text)
        self.assertIn("tc_callf(0x81000004u, &a);", text)
        self.assertNotIn("xb_arg", text)
        partial = mixed.replace(SECOND, "a.s[0] = 0ull;")
        self.assertEqual(leaf.apply(partial, slots), partial)

    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_direct(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            gen = out / "gen"
            gen.mkdir()
            files = [gen / f"fn_{pc}.c" for pc in ("81000000", "81000004")]
            for p, s in zip(files, (CALLER, LEAF)):
                p.write_text(s)
            slots = {0x81000000: 0, 0x81000004: 1}
            inputs = native.optimised_sources(files, out, native.PASSES, slots, set())
            body = inputs[0].read_text().split("f64 fn_81000000(")[1]
            self.assertEqual(body.count("xb_leaf_ready(1u, xg_81000004)"), 2)
            self.assertNotIn("TcArgs", body)
            header = (PORT / "runtime/xb_call_fast.h").read_text()
            ready = header[header.index("int xb_leaf_ready("):]
            (out / "main.c").write_text(MAIN.replace("/* READY */", ready))
            run_c(out, inputs + [out / "main.c"])
            # native_c removes the source. A previous alternate caller must be refreshed.
            native.optimised_sources(files[:1], out, native.PASSES, slots, set())
            self.assertNotIn("xb_leaf_ready", inputs[0].read_text())


if __name__ == "__main__":
    unittest.main()
