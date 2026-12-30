"""Run the F6 worker against small pitched buffers, without a device or a game."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE.parent / "tools"))
import build_native

SOURCE = r"""
#include <windows.h>
#include <assert.h>
#include <string.h>
typedef unsigned char u8;
typedef unsigned u32;
enum { FRAME_STAGES = 8, RECENT = 16, THUMB_H = 2, THUMB_W = 2 };
typedef struct Sample { u32 meta, rgba[4]; } Sample;
static unsigned stored;
static void store(const u32 *meta, const u32 *rgba, u32 hz, u32 span)
{
    assert(*meta == stored && hz == 144 && span == 500);
    for (unsigned i = 0; i < 4; i++) assert(rgba[i] == stored + i);
    stored++;
}
#include "frame_worker.h"
int main(void)
{
    Sample samples[32] = {0};
    u32 src[32][6] = {0};
    for (u32 i = 0; i < 32; ++i) {
        samples[i].meta = i;
        src[i][0] = i;
        src[i][1] = i + 1;
        src[i][2] = 0xffffffffu; /* row padding */
        src[i][3] = i + 2;
        src[i][4] = i + 3;
        worker_post((FrameJob){&samples[i], (const u8 *)src[i], 12, 144, 500, 1});
    }
    worker_copies();
    assert(worker_unmap(1) == 32 && worker_unmap(0) == 0);
    worker_drain();
    assert(stored == 32 && worker.thread);
    worker_post((FrameJob){&samples[0], NULL, 0, 144, 500, 0});
    worker_stop();
    assert(stored == 32 && worker_unmap(0) == 0);
    samples[0].meta = 32;
    for (u32 i = 0; i < 4; i++) samples[0].rgba[i] = 32 + i;
    worker_post((FrameJob){&samples[0], NULL, 0, 144, 500, 1});
    worker_stop();
    assert(stored == 33 && worker.finished == worker.posted);
    return 0;
}
"""


@unittest.skipUnless(sys.platform == "win32", "requires Windows and MSVC")
def test_frame_worker():
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        source, exe = out / "worker.c", out / "worker.exe"
        source.write_text(SOURCE, encoding="ascii")
        flags = ["/nologo", "/std:c11", "/O2", "/W4", "/WX", f"/I{BASE}",
                 f"/Fo{out}/", f"/Fe{exe}", str(source)]
        ok, log = build_native.cl_step(build_native.vcvars64(), "worker", flags, out, 60)
        assert ok, "\n".join(log)
        subprocess.run([exe], cwd=out, check=True, timeout=10)
