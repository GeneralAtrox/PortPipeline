"""Build one native entry with the kit's vector runner in a disposable directory.

Nearest existing: core/check.py targets standalone translations. This uses the
port ABI and observes guest stores before the runner coalesces or drops them.
"""
import functools
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from core import fsca, toolcfg
from targets.x86_core.xbref import place
from targets.x86_core.tools import kit_harness

ROOT = Path(__file__).resolve().parents[1]

# Inspect the runner's own live mappings, including low halves of 64-bit
# pointers narrowed to guest words. A later overwrite cannot hide the store.
STORE = r"""
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void judge_store(unsigned a, unsigned long long v, unsigned size)
{
    MEMORY_BASIC_INFORMATION m;
    uintptr_t p = 0;
    if (size != 4 && size != 8) return;
    while (VirtualQuery((void *)p, &m, sizeof m)) {
        uintptr_t lo = (uintptr_t)m.BaseAddress;
        uintptr_t next = lo + m.RegionSize;
        if (m.State == MEM_COMMIT && (m.Type == MEM_PRIVATE || m.Type == MEM_IMAGE) &&
            !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            unsigned long long off = size == 4 ? (unsigned)(v - lo) : v - lo;
            if (off < m.RegionSize) {
                fprintf(stderr, "host pointer %#llx (%u bits) stored at guest %#x\n", v, size * 8u, a);
                exit(31);
            }
        }
        if (next <= p) exit(32);
        p = next;
    }
    if (!p || GetLastError() != ERROR_INVALID_PARAMETER) exit(32);
}
"""

XB = r"""
#include "xb_rt.h"
#include <stdio.h>
u64 xbp_ticks, xbp_calls;
static u64 tsc;
u64 xb_rdtsc(void) { return ++tsc; }
u32 xbp_ticks_room(void) { return 0x4000u - (u32)(xbp_ticks & 0x3fffu); }
void xbp_ticks_add(u32 n) { xbp_ticks += n; }
u64 xbp_ticks_get(void) { return xbp_ticks; }
void xbp_ticks_set(u64 v) { xbp_ticks = v; }
void xbp_tick_slow(XbCpu *c, u32 sp) { (void)c; (void)sp; }
void ENTRY(XbCpu *c);
static void invoke(XbCpu *c)
{
    tsc = xbp_ticks = xbp_calls = 0;
    ENTRY(c);
    printf("CLOCK %llu %llu %llu\n", xbp_ticks, tsc, xbp_calls);
}
const XbEntry xb_table[] = {{PC, invoke}};
const u32 xb_table_n = 1;
"""

GC = r"""
#include <string.h>
#include "gc_port.h"
#include <stdio.h>
#include <stdlib.h>
volatile u64 gc_calls;
u32 gc_poll_bias;
u64 gc_call_count(void) { return gc_calls; }
u32 gc_sp, gc_in_r12;
f64 gc_rf1, gc_rf2;
void ENTRY(const TcArgs *, GcRet *);
void tc_thunk(const u32 *r, const f64 *f, u32 *r3, u32 *r4, f64 *f1)
{
    TcArgs a = {0};
    GcRet o = {0};
    gc_calls = gc_poll_bias = 0;
    gc_sp = 0x817fe000u;
    memcpy(a.r, r, sizeof a.r);
    memcpy(a.f, f, sizeof a.f);
    for (u32 i = 0; i < 8; ++i) a.s[i] = rd32(gc_sp + 8u + i * 4u);
    gc_rf1 = 0;
    gc_rf2 = a.f[1];
    gc_in_r12 = a.r12[0];
    ENTRY(&a, &o);
    if (gc_sp != 0x817fe000u || o.kind > 4) {
        fprintf(stderr, "invalid GameCube exit SP/result kind\n");
        exit(33);
    }
    printf("CLOCK %llu %u\n", gc_calls, gc_poll_bias);
    if (o.kind == 1 || o.kind == 3 || o.kind == 4) *r3 = o.r3;
    if (o.kind == 3) *r4 = o.r4;
    if (o.kind == 2 || o.kind == 4) *f1 = o.f1;
}
"""


def run(args, cwd, env=None, **kwargs):
    r = subprocess.run(args, cwd=cwd, env=env, capture_output=True, text=True,
                       errors="replace", timeout=120, **kwargs)
    if r.returncode:
        raise ValueError(f"runner/build exit {r.returncode}: {(r.stdout + r.stderr)[-2000:]}")
    return r.stdout


@functools.lru_cache
def compiler():
    if os.name != "nt":
        raise RuntimeError("the store probe requires Windows VirtualQuery and x64 MSVC")
    if shutil.which("cl"):
        return os.environ.copy()
    cfg = toolcfg.load(ROOT)
    vc = cfg.get("vcvars") or next(Path(os.environ["ProgramFiles"]).glob(
        "Microsoft Visual Studio/*/*/VC/Auxiliary/Build/vcvars64.bat"), None)
    if not vc:
        raise RuntimeError("run from an x64 Native Tools command prompt or configure vcvars")
    lines = run(toolcfg.vcvars_command(vc, cfg), ROOT).splitlines()
    return dict(line.split("=", 1) for line in lines if "=" in line and not line.startswith("="))


def kit_python(tmp, target, code, data=None):
    # core.paths binds a project once, at import. Keep it out of the caller.
    (tmp / "project.json").write_text(json.dumps(
        dict(target=target, ghidra_name="judge", ghidra_dir=str(tmp))))
    env = dict(os.environ, DECOMP_PROJECT=str(tmp), PYTHONPATH=str(ROOT))
    return run([sys.executable, "-B", "-c", code], tmp, env, input=json.dumps(data))


def dc_thunk(tmp, meta, symbol):
    sig, n = re.subn(r"\b" + re.escape(meta["name"]) + r"(?=\s*\()", symbol, meta["signature"])
    if n != 1:
        raise ValueError("bad SH-4 signature")
    code = "import json,sys; from core.check import gen_thunk; print(gen_thunk(json.load(sys.stdin)))"
    return kit_python(tmp, "dreamcast_sh4", code, dict(meta, name=symbol, signature=sig))


def observe(rt, console, tmp):
    """Generate a private instrumented TU. Refuse runtime layout changes."""
    if console == "xbox":
        src = rt / "xb_runner.c"
        points = [("u8 *p = wmem(a, 4);", "judge_store(a, v, 4);"),
                  ("(void)c, (void)esp;", "++xbp_ticks;"),
                  ("return ncalls++ % 8;", None)]
    elif console == "gc":
        src = rt / "tc_rt.c"
        points = [("if (!check(a, size, 1)) return;", "judge_store(a, v, size);"),
                  ("static void log_call(u32 target, const TcArgs *args)\n{", "++gc_calls;")]
    else:
        src = rt / "tc_rt.c"
        points = [("|| tcrt_p4_store(a, v, 4) || !check(a, 4, 1)) return;", "judge_store(a, v, 4);")]
    text = src.read_text(encoding="utf-8")
    for anchor, stmt in points:
        if text.count(anchor) != 1:
            raise ValueError(f"instrumentation point changed in {src}: {anchor}")
        text = text.replace(anchor, anchor + " " + stmt if stmt else "++xbp_calls; " + anchor)
    prefix = "void judge_store(unsigned, unsigned long long, unsigned);\n"
    if console == "xbox":
        prefix += "extern unsigned long long xbp_calls;\n"
    if console == "gc":
        prefix += "extern volatile unsigned long long gc_calls;\n"
    (tmp / "observed.c").write_text(prefix + text, encoding="utf-8")
    return src


def build(tmp, console, pc, symbol, meta, sources, defines, includes):
    target = {"xbox": "xbox_x86", "dc": "dreamcast_sh4", "gc": "gamecube_ppc"}[console]
    kit = ROOT / "targets" / target
    rt = (ROOT / "targets/x86_core" if console == "xbox" else kit) / "runtime"
    original = observe(rt, console, tmp)
    if console == "xbox":
        thunk = XB.replace("PC,", f"0x{pc}u,")
        runtime = sorted(rt.glob("*.c"))
    else:
        thunk = GC if console == "gc" else dc_thunk(tmp, meta, symbol)
        runtime = [rt / name for name in (("runner.c", "tc_ppc.c") if console == "gc"
                                          else ("runner.c", "tc_fpu.c", "tc_p4.c"))]
    (tmp / "entry.c").write_text(thunk.replace("ENTRY", symbol) if console != "dc" else thunk)
    (tmp / "store.c").write_text(STORE)
    units = []
    for i, source in enumerate(sources):
        unit = tmp / f"native_{i}.c"
        header = "#define XBP_MUTABLE_BORROW 1\n" if console == "xbox" else ""
        header += "".join(f"#define {k} {v}\n" for k, v in defines.items())
        unit.write_text(header + f'#include "{source.as_posix()}"\n', encoding="utf-8")
        units.append(unit)
    dirs = [rt, kit / "runtime", kit / "port/runtime", ROOT / "port/runtime", *includes]
    env = dict(compiler(), TMP=str(tmp), TEMP=str(tmp))
    cl = shutil.which("cl.exe", path=env.get("Path", env.get("PATH")))
    if not cl or env.get("VSCMD_ARG_TGT_ARCH", "x64") != "x64":
        raise RuntimeError("x64 MSVC cl.exe required")
    args = [cl, "/nologo", "/TC", "/O2", "/fp:strict", "/W4", "/WX", "/utf-8", "/Gy",
            "/Fe:judge.exe", *(f"/I{d}" for d in dirs)]
    if console == "xbox":
        args.append("/DXBP_PORT")
    run([*args, "entry.c", "observed.c", "store.c", *units,
         *(p for p in runtime if p != original), "/link", "/OPT:REF", "/WX"], tmp, env)


def execute(tmp, console, workspace, image, vectors, inputs):
    out = tmp / "actual.txt"
    state = workspace / "state"
    if console == "xbox":
        info = json.loads((workspace / "image.json").read_text(encoding="utf-8"))
        base = info["base"]
        scratch = place.scratch(base, info["image_size"])
        job = tmp / "job.txt"
        job.write_text(kit_harness.subset(vectors.read_text(encoding="ascii"), set(inputs)), encoding="ascii")
        args = [f"{base:x}", job, state / "xb_mem.bin", out, f"{scratch:x}"]
    else:
        args = [state / "code_ranges.txt"]
        if console == "dc":
            table = state / "fsca" / f"{fsca.FILE_SHA256[:16]}.bin"
            if not table.exists():
                table = tmp / "fsca.bin"
                fsca.ensure(table)
            args.append(table)
        args.extend([vectors, "all", out])
    log = run([tmp / "judge.exe", image, *args], tmp, dict(os.environ, TMP=str(tmp), TEMP=str(tmp)))
    return out, [tuple(map(int, line.split()[1:])) for line in log.splitlines() if line.startswith("CLOCK ")]
