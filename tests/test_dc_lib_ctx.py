"""Save and resume Dreamcast fibers through different views of one RAM page."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import build_native
import game_config

GAME = r'''
#include <string.h>
#include "rd_rt.h"
typedef struct { u32 r0, unknown_04, gpr[15], pr, sr, pad; } LibCpuContext;
typedef void (*SdkProc)(void);
'''

HARNESS = r'''
#include <stdlib.h>
#include <windows.h>
#include "port_dispatch.h"
#include "lib_ctx.c"

/* Unused device services linked by guest_mem.c and coro.c. */
const PortDispatchChunk port_dispatch_chunks[1] = {0};
const int port_dispatch_nchunks = 0;
void holly_g2_init(void) {}
void guest_vram_init(void) {}
void guest_vram_report(void) {}
void guest_guard_report(void) {}
void maple_bus_report(void) {}
void aica_trap_init(void) {}
void aica_trap_report(void) {}
void host_unhold(u32 addr) { (void)addr; }
const char *host_taken_by(u32 addr) { (void)addr; return ""; }
int kamui_ta_autostart(void) { return 0; }
void dc_rewind_poll(void) {}
void port_sh4_fpu_resync(void) {}
void port_log(const char *fmt, ...) { (void)fmt; }
void port_exit(const char *why, int code) { puts(why); exit(code); }
void port_missing_dispatch(u32 addr) { (void)addr; exit(10); }

static u32 sr, steps;
u32 sh4_stc_sr(void) { return sr; }
void sh4_ldc_sr(u32 value) { sr = value; }

#define MAIN(base) ((LibCpuContext *)((base) + 0xd098u))
#define WORKER(base) ((LibCpuContext *)((base) + 0xd098u + CTX_BYTES))
#define CHECK(expr) do { if (!(expr)) port_exit(#expr, 1); } while (0)

static void worker(void)
{
    CHECK(sr == CTX_SR);
    sr = 42;
    steps++;
    Lib_SwapContext(MAIN(GUEST_RAM_BASE), WORKER(GUEST_UNCACHED_BASE));
    CHECK(sr == 42);
    steps++;
    Lib_SwapContext(MAIN(GUEST_UNCACHED_BASE), WORKER(GUEST_RAM_BASE));
    port_exit("unexpected third resume", 1);
}

PortCodeFn port_code_function(u32 addr) { (void)addr; return worker; }

int main(void)
{
    const u32 views[] = {GUEST_MIRROR_BASE, GUEST_RAM_BASE, GUEST_UNCACHED_BASE};
    HANDLE ram = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 65536, NULL);
    CHECK(ram);
    for (u32 i = 0; i < 3; ++i) {
        CHECK(MapViewOfFileEx(ram, FILE_MAP_ALL_ACCESS, 0, 0, 0, (void *)views[i]));
    }
    CloseHandle(ram);
    Lib_InitContext(WORKER(GUEST_MIRROR_BASE), worker, NULL);
    sr = 7;
    Lib_SwapContext(WORKER(GUEST_RAM_BASE), MAIN(GUEST_MIRROR_BASE));
    CHECK(steps == 1 && sr == 7);
    Lib_SwapContext(WORKER(GUEST_MIRROR_BASE), MAIN(GUEST_RAM_BASE));
    CHECK(steps == 2 && sr == 7);
    CHECK(slot_of(MAIN(GUEST_RAM_BASE), 0) != slot_of(WORKER(GUEST_RAM_BASE), 0));

    /* A blind 29-bit mask would alias these non-RAM addresses. */
    CHECK(slot_of(MAIN(0x04000000u), 0) == CONTEXTS);
    u32 other = slot_of(MAIN(0x04000000u), 1);
    CHECK(other != CONTEXTS && slot_of(MAIN(0x04000000u), 0) == other);
    CHECK(slot_of(MAIN(0x84000000u), 0) == CONTEXTS);
    CHECK(slot_of(NULL, 0) == CONTEXTS);
    return 0;
}
'''


@unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
def test_context_slots():
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        (folder / "game.h").write_text(GAME)
        (folder / "port_config.h").write_text("#define PORT_IMAGE_BASE 0x8c010000u\n")
        (folder / "slots.c").write_text(HARNESS)
        includes = ("port/runtime", "port/sdk", "port/base", "targets/dreamcast_sh4/runtime_rd")
        exe = folder / "slots.exe"
        args = ["/nologo", "/std:c11", "/O2", "/W4", "/WX", "/Gy", "/utf-8", "/I" + tmp,
                *("/I" + str(ROOT / path) for path in includes),
                str(folder / "slots.c"), str(ROOT / "port/runtime/guest_mem.c"), str(ROOT / "port/runtime/coro.c"),
                "/Fo" + tmp + "/", "/Fe" + str(exe)]
        ok, log = build_native.cl_step(build_native.vcvars64(32), "slots", args, folder, 60,
                                       link=("/link", "/LARGEADDRESSAWARE", "/WX"))
        assert ok, "\n".join(log)
        subprocess.run([exe], cwd=folder, check=True, timeout=10)
