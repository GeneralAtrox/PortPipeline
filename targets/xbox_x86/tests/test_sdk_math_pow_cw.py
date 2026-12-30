"""Isolated FLDCW/FRSTOR and SDK maths differential. No game data needed.

Run like test_sdk_math.py, or set XBP_MATH_CC=cl or clang-cl in an x64
developer shell to exercise a specific compiler and toolset. Optionally set
XBP_POW_BUILD (with ws and tx/c) and XBP_POW_PC (hex __CIpow_default VA)
to substitute a title's actual translated pow and helpers for the fixture.
"""
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

X = Path(__file__).resolve().parents[1]
CORE = X.parent / "x86_core"
BASE = X.parents[1] / "port/base"
R = X / "port/runtime"
sys.path[:0] = list(map(str, (X / "port/tools", BASE.parent / "tools", CORE, CORE / "translator")))
import xbp_math_profile as profile
from xbref.fpu import kept


def pow_fixture(root):
    path = os.getenv("XBP_POW_BUILD")
    if not path:
        return 0x20000, 0x15000, b"", 0
    build = Path(path)
    addr = int(os.environ["XBP_POW_PC"], 16)
    info = json.loads((build / "ws/image.json").read_text())
    image = (build / "ws/image.bin").read_bytes()
    rule = profile.ROUTINES["xbox.crt.pow"]
    if info["base"] != 0x10000 or not profile.is_body(rule, image, info, addr):
        raise AssertionError("unrecognized CRT pow or linked helpers")
    flag, = struct.unpack_from("<I", image, addr - info["base"] + rule["flag"])

    def tx(pc):
        return (build / f"tx/c/{pc:08x}.c").read_text()

    # Include +34, its math helpers and CRT error handling up to thread
    # storage. Fail on unexpected calls instead of inventing a result.
    calls = re.compile(r"xb_call\(c, 0x([0-9a-f]+)u\)")
    deps, pending = {}, [addr + 34]
    storage = None
    while pending:
        pc = pending.pop()
        if pc in deps:
            continue
        body = deps[pc] = tx(pc)
        if "fs_base" in body and "falls into the next function" not in body:
            storage = int(re.search(r"edi = 0x([0-9a-f]+)u;", body)[1], 16)
            continue
        pending.extend(int(t, 16) for t in calls.findall(body))
    if not storage:
        raise AssertionError("missing private CRT storage address")
    lines = ['#include <stdlib.h>\n#include <stdio.h>', tx(addr), *deps.values(),
             'void xb_call(XbCpu *c, u32 pc) { switch (pc) {']
    lines += [f"case {a}u: xb_fn_{a:08x}(c); return;" for a in sorted(deps)]
    lines += ['default: fprintf(stderr, "unexpected call %x\\n", pc); exit(5); }}',
              f'void translated(XbCpu *c) {{ xb_fn_{addr:08x}(c); }}']
    (root / "tx.c").write_text("\n".join(lines))
    return addr, flag, image, storage


def wrappers(root, pow_pc, flag):
    """Use the real generated dispatch, substituting only the translated callee."""
    names = ["crt.pow", "crt.sin", "crt.cos", "xg.rotx"]
    for mode in ("check", "on"):
        lines = ['#include "xbp_math.h"', 'void software(XbCpu *, u32);']
        for i, name in enumerate(names):
            addr = 0x20000 + 0x1000 * i if i else pow_pc
            fn = f"xb_fn_{addr:08x}"
            raw = f"void {fn}(XbCpu *c)\n{{ software(c, {i}); }}\n"
            lines.append(f"#define {fn} {mode}_{i}")
            lines.append(profile.unit_text(raw, addr, {"routine": "xbox." + name}, mode,
                                           {} if name == "xg.rotx" else flag))
        lines.append(f"void (*{mode}_calls[])(XbCpu *) = {{{', '.join(f'{mode}_{i}' for i in range(4))}}};")
        (root / (mode + ".c")).write_text("\n".join(lines))


HARNESS = r'''
#include <stddef.h>
#include <fcntl.h>
#include <io.h>
#include "xbp_nm.c" /* Read each generated wrapper's linked counters. */
#include "xbp_direct_call.h"

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "line %d, case %u: %s\n", __LINE__, serial, #x); exit(1); } } while (0)
enum { SP = 0x12800, OUT = SP+64, ENV = 0x14000, POW = 0, SIN, COS, ROT };
static u32 serial, fallbacks;
static u8 ram[XBP_RAM_SIZE];
u8 *xbp_mem = ram;
u16 xbp_direct_span[1<<20];
u32 xbp_vm_alias[1<<20], xbp_depth, xbp_call_slow_mask, xbp_hook_count;
u64 xbp_ticks;
void (*xbp_nm_report_hook)(void);
const XbpFn xbp_fn_table[] = {{0}};
const XbpFn *xbp_find_fn(u32 a) { (void)a; exit(2); }
int xbp_call_enter(XbCpu *c, u32 i, u32 a) { (void)c; (void)i; (void)a; exit(2); }
void xbp_call_leave(const XbCpu *c, u32 a, int t) { (void)c; (void)a; (void)t; exit(2); }
void port_log(const char *fmt, ...) { (void)fmt; }
u32 xbp_ticks_room(void) { return 1000; }
void xbp_ticks_add(u32 n) { xbp_ticks += n; }
u64 xbp_ticks_get(void) { return xbp_ticks; }
void xbp_ticks_set(u64 t) { xbp_ticks = t; }
void xb_k_KeBugCheck(XbCpu *c) { (void)c; exit(7); }
void xb_k_RtlRaiseException(XbCpu *c) { (void)c; exit(6); }
void xbp_tick_slow(XbCpu *c, u32 sp) { (void)c; (void)sp; exit(4); }
/* Leave calibration at sample zero so every on call tries the native body. */
void xbp_nx_time(XbpNxStat *s, u32 path, u64 t) { (void)s; (void)t; REQUIRE(path == 0); }
u32 rd8(u32 a) { return ram[a]; }
void wr8(u32 a, u32 v) { ram[a] = (u8)v; }
u32 rd16(u32 a) { u16 v; memcpy(&v, ram+a, 2); return v; }
u32 rd32(u32 a) { u32 v; memcpy(&v, ram+a, 4); return v; }
void wr16(u32 a, u32 v) { memcpy(ram+a, &v, 2); }
void wr32(u32 a, u32 v) { memcpy(ram+a, &v, 4); }

static jmp_buf stop;
static const char *expected;
void xb_x87_stop(XbCpu *c, const char *why)
{
    (void)c;
    REQUIRE(expected && strstr(why, expected));
    longjmp(stop, 1);
}

static void reject(u32 word)
{
    XbCpu c = {0};
    expected = "control word";
    if (!setjmp(stop)) { xb_fldcw(&c, word); REQUIRE(0); }
    expected = NULL;
}

static void words(void)
{
    XbCpu c = {0};
    for (u32 v = 0; v <= 65535; ++v) {
        u16 want;
        REQUIRE(fread(&want, 2, 1, stdin) == 1);
        REQUIRE(XB_FCW(v) == want);
        if ((v & 0x300) != 0x100) {
            xb_fldcw(&c, v);
            REQUIRE(c.fcw == want);
        }
    }
    reject(0x13f);
    /* FRSTOR loads status and controls together. The old sticky IE must not fault. */
    c.fsw = XF_IE; wr16(ENV, 0x23e); wr16(ENV+4, XF_PENDING);
    xb_frstor(&c, ENV, 32);
    REQUIRE(c.fcw == 0x27e && !c.fsw);
}

/* Model the CRT stack frame with guest stores and loads. Use the x87
 * instructions for 2^(n+f), including the intermediate PC rounding. */
static void spill(XbCpu *c, u32 p)
{
    u64 bits = xb_fst64(c);
    wr32(p, (u32)bits);
    wr32(p+4, (u32)(bits >> 32));
}

static void power(XbCpu *c)
{
    /* The negative finite test bases have odd integer exponents. */
    u64 b = XB_RD64(SP-20), e = XB_RD64(SP-12);
    if (((e >> 52) & 2047) == 2047) return; /* base 2, exponent +Inf or NaN */
    if (!(b << 1) || ((b >> 52) & 2047) == 2047) {
        xb_fpop(c); xb_fld64(c, (b << 1) ? b & ~(1ull<<63) : b); return;
    }
    xb_fld64(c, b & ~(1ull<<63));
    xb_ftrans(c, 0xf1); /* y log2(x) */
    xb_fldst(c, 0);
    xb_frndint(c);
    xb_fop_st(c, XB_FSUBR, 1, 0);
    xb_fxch(c, 1);
    xb_fchs(c);
    xb_ftrans(c, 0xf0); /* 2^fraction - 1 */
    xb_fldc(c, 0);
    xb_fop_st(c, XB_FADD, 1, 0); xb_fpop(c);
    xb_ftrans(c, 0xfd); /* scale by integer part */
    xb_fstst(c, 1); xb_fpop(c);
    if (b >> 63) xb_fchs(c);
}

/* FSINCOS is used by XG rotation, not a standalone CRT profile. */
static void rotation(XbCpu *c)
{
    xb_fld32(c, rd32(SP+8));
    xb_ftrans(c, 0xfb);
    u32 co = xb_fst32(c); xb_fpop(c);
    u32 sn = xb_fst32(c); xb_fpop(c);
    wr32(SP-4,c->ebp); wr32(SP-8,sn); wr32(SP-12,co);
    wr32(SP-16,SP-12); wr32(SP-20,SP-8);
    memset(ram+OUT, 0, 64);
    wr32(OUT,0x3f800000); wr32(OUT+60,0x3f800000);
    wr32(OUT+20,co); wr32(OUT+40,co); wr32(OUT+24,sn);
    xb_fldc(c,0); xb_fld32(c,sn); xb_fchs(c);
    wr32(OUT+36,xb_fst32(c)); xb_fpop(c); xb_fpop(c);
    c->eax = OUT; c->ecx = sn; c->edx = SP-12; c->esp += 12;
    c->pf = xb_par(SP-20);
}

void translated(XbCpu *);
void software(XbCpu *c, u32 op)
{
    ++fallbacks;
#ifdef TRANSLATED
    if (op == POW) { translated(c); return; }
#endif
    if (op == ROT) { rotation(c); return; }
    u32 p = SP - (op == POW ? 20 : 12);
    u32 pc = 0x20000 + op * 0x1000;
    if (op == POW) xb_fxch(c, 1);
    spill(c, p);
    if (op == POW) {
        xb_fpop(c);
        spill(c, p+8);
        c->edx = rd32(p+12);
        c->ecx = c->edx & 0x7ff00000;
        wr32(p-12, pc+118);
        power(c);
    } else {
        xb_ftrans(c, op == SIN ? 0xfe : 0xff);
    }
    wr32(p-4, pc + (op == POW ? 21 : 16));
    wr32(p-8, c->edx); wr16(p-8, c->fcw);
    c->edx = rd32(p-8);
    c->eax = rd32(p+4) & 0x7ff00000;
    if (op != POW) c->eax |= xb_fnstsw(c);
    c->af = 1; c->pf = xb_par(SP);
    c->esp += 4;
}

typedef void (*Fn)(XbCpu *);
extern Fn check_calls[], on_calls[];
static XbCpu cpu;
static u32 mode;

static void push(double value) { u64 bits; memcpy(&bits, &value, 8); xb_fld64(&cpu, bits); }

static void sample(u32 op, double base, double exponent, u32 cw, u32 restore,
                   u32 flag, u32 why, u32 empty)
{
    ++serial;
    memset(&cpu, 0, sizeof cpu);
    xb_fninit(&cpu);
    cpu.fs_base = 0x16000;
#ifdef TRANSLATED
    wr8(cpu.fs_base+0x24, 0); wr32(cpu.fs_base+0x28, 0x16100); wr32(0x16128, 0);
    wr32(STORAGE, 0x16200); wr32(0x16208, 0); /* private CRT data and errno */
#endif
    cpu.esp = SP; cpu.ebp = 0x12345678; cpu.ebx = 0x89abcdef;
    cpu.esi = 0x31415926; cpu.edi = 0xcafebabe; cpu.edx = 0x87654321;
    cpu.ftop = serial & 7; cpu.fsw = XF_C3;
    memset(ram+SP-256, 0xa5, 384);
    wr32(FLAG, flag);
    if (op == ROT) {
        wr32(SP+4, OUT); wr32(SP+8, xbp_nm_bits((float)base));
    } else {
        push(7.25); /* live caller slot below the arguments */
        push(base);
        if (op == POW) push(exponent);
        if (empty) xb_ffree(&cpu, empty-1);
    }
    if (restore) {
        xb_fnsave(&cpu, ENV, restore);
        wr16(ENV, cw);
        xb_frstor(&cpu, ENV, restore);
    } else xb_fldcw(&cpu, cw);
    REQUIRE(cpu.fcw == XB_FCW(cw));
    xbp_ticks = 123;
    fallbacks = 0;
    expected = empty ? "stack underflow" : NULL;
    if (!setjmp(stop)) {
        if (mode) (mode == 2 ? check_calls : on_calls)[op](&cpu);
        else software(&cpu, op);
        REQUIRE(!empty && cpu.esp == SP + (op == ROT ? 12u : 4u));
        if (op != ROT) REQUIRE(!(cpu.fempty & (1u << cpu.ftop)));
        if (op == POW && (base == .5 || base == -2)) { /* 2^-15 and -8 */
            XbCpu result = cpu;
            REQUIRE(xb_fst64(&result) == (base == .5 ? 0x3f00000000000000ull : 0xc020000000000000ull));
        }
    }
    expected = NULL;
    REQUIRE(rd32(FLAG) == flag);
    REQUIRE(fallbacks == (u32)(mode != 1 || why != NX_OK));
    if (mode) {
        /* Samples for each wrapper are contiguous, newest registration first. */
        REQUIRE(s_list && s_mode == (int)mode && !s_list->diffs);
        XbpNxStat *s = &s_list->s;
        REQUIRE(s->addr == (op ? 0x20000 + op*0x1000 : POW_PC) && s->calls == 1);
        REQUIRE(s->checked == (u64)(!why && mode == 2));
        REQUIRE(s->native == (u64)(!why && mode == 1));
        for (u32 i = 0; i < NX_REASONS; ++i) REQUIRE(s->why[i] == (u64)(why && i == why));
        s->calls = s->native = s->checked = 0;
        memset(s->why, 0, sizeof s->why);
    }
    /* Serialize fields, excluding C padding and stale data in empty slots. */
    fwrite(&xbp_ticks, sizeof xbp_ticks, 1, stdout);
    fwrite(&cpu, offsetof(XbCpu, st), 1, stdout);
    fwrite(&cpu.fcw, 4, 4, stdout);
    for (u32 i = 0; i < 8; ++i) if (!(cpu.fempty & (1u << i))) {
        fwrite(&cpu.st[i].sig, 8, 1, stdout);
        fwrite(&cpu.st[i].se, 4, 1, stdout);
    }
    fwrite(ram+0x16208, 4, 1, stdout);
    fwrite(ram+SP-32, 1, 44, stdout);
    if (op == ROT) fwrite(ram+OUT, 1, 64, stdout);
}

int main(int argc, char **argv)
{
    REQUIRE(argc == 2); mode = (u32)atoi(argv[1]);
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
    words();
#ifdef TRANSLATED
    REQUIRE(fread(ram+0x10000, 1, sizeof ram-0x10000, stdin) == IMAGE_SIZE);
#endif
    xbp_direct_span[SP >> 12] = xbp_direct_span[FLAG >> 12] = 4096;
    const double gamma = 1.0 / (0.22727 * 2.2); /* NHL gAMA, fixture screen gamma */
    const struct { double b, e; u32 cw, why, empty; } cases[] = {
        {64/255.,gamma,0,0,0}, {128/255.,gamma,0,0,0}, {1,gamma,0,0,0}, {.5,15,0,0,0}, {2,1/12.,0,0,0},
        {.25,2,0,0,0}, {4,2,0,0,0}, {2,-32,0,0,0}, {2,32,0,0,0},
        {10,30.0*(double).0664f,0,NX_RANGE,0}, {10,146.0*(double).05f,0,NX_RANGE,0},
        {2,3,0x63f,NX_FCW,0}, {2,3,0xa3f,NX_FCW,0}, {2,3,0xe3f,NX_FCW,0},
        {0,2,0,NX_RANGE,0}, {-0.,3,0,NX_RANGE,0}, {-2,3,0,NX_RANGE,0},
        {INFINITY,2,0,NX_RANGE,0}, {-INFINITY,2,0,NX_RANGE,0}, {NAN,2,0,NX_RANGE,0},
        {2,INFINITY,0,NX_OPERAND,0}, {2,NAN,0,NX_OPERAND,0},
        {2,33,0,NX_RANGE,0}, {2,-33,0,NX_RANGE,0},
        {2,3,0,NX_OPERAND,1}, {2,3,0,NX_RANGE,2}
    };
    for (u32 r = 0; r <= 32; r += 16)
        for (u32 flag = 0; flag <= 1; ++flag)
            for (u32 j = 0; j < sizeof cases / sizeof cases[0]; ++j)
                sample(POW, cases[j].b, cases[j].e, cases[j].cw ? cases[j].cw : 0x23f, r, flag,
                       cases[j].cw || flag ? cases[j].why : NX_MEMORY, cases[j].empty);
    for (u32 op = SIN; op <= ROT; ++op)
        for (u32 r = 0; r <= 32; r += 16)
            sample(op, 0.5, 0, 0x23f, r, 1, NX_OK, 0);
    return ferror(stdout);
}
'''


def compile_harness(root):
    import build_native
    flags = ["/nologo", "/W4", "/WX", "/O2", "/Gy", "/std:c11", "/fp:strict", "/utf-8", "/DXBP_PORT"]
    flags += ["/I" + str(p) for p in (X / "runtime", R, BASE)]
    files = sorted((X / "runtime").glob("xb_x87*.c"))
    files += [BASE / "port_math.c", R / "xbp_math.c", R / "xbp_xg.c", R / "xbp_x87_wide.c"]
    files += sorted(root.glob("*.c"))
    args = flags + ["/Fo" + str(root) + "/", "/Fe" + str(root / "proof.exe"), *map(str, files)]
    link = ["/link", "/OPT:REF", "/WX"]
    cc = os.getenv("XBP_MATH_CC")
    if cc:
        if Path(cc).stem.lower() == "clang-cl":
            # As in xg_proof.py, isolate the slash-star glob in the matrix library's banner.
            src = str(BASE / "port_math.c")
            subprocess.run([cc, *flags, "/c", "-Wno-comment", src], cwd=root, check=True, timeout=90)
            args[args.index(src)] = "port_math.obj"
        subprocess.run([cc, *args, *link], cwd=root, check=True, timeout=90)
    else:
        ok, lines = build_native.cl_step(build_native.vcvars64(), "proof", args, root, 90, link)
        if not ok:
            raise AssertionError("\n".join(lines))


@unittest.skipUnless(sys.platform == "win32", "x64 Visual Studio")
class ControlWord(unittest.TestCase):
    def test_pow_cw(self):
        for word, want in [(0x23f, 0x27f), (0x2bf, 0x27f), (0xe23f, 0x27f),
                           (0x63f, 0x67f), (0xa3f, 0xa7f), (0xe3f, 0xe7f),
                           (0x3f, 0x7f), (0x33f, 0x37f)]:
            self.assertEqual(kept(word), want)
        table = b"".join(struct.pack("<H", kept(v)) for v in range(65536))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            pc, flag, image, storage = pow_fixture(root)
            wrappers(root, pc, flag)
            defines = f"#define POW_PC {pc}u\n#define FLAG {flag}u\n"
            if image:
                defines += f"#define TRANSLATED\n#define STORAGE {storage}u\n#define IMAGE_SIZE {len(image)}u\n"
            (root / "proof.c").write_text(defines + HARNESS)
            compile_harness(root)
            env = os.environ.copy()
            env.pop("XBP_NATIVE_MATH", None)
            for mode in ("0", "2", "1"):
                run = subprocess.run([root / "proof.exe", mode], cwd=root, input=table + image, env=env,
                                     capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
                self.assertEqual(run.returncode, 0, run.stderr.decode(errors="replace"))
                self.assertTrue(run.stdout)
                if mode == "0":
                    reference = run.stdout
                else:
                    self.assertTrue(run.stdout == reference, f"mode {mode} differs from software x87")
