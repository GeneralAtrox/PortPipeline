"""Small Windows checks of the live write-watch and recorded upload paths. Run in an x64 VS shell.
Nearest existing: XB_DRAW_AB compares pixels but requires a complete game build.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

PORT = Path(__file__).resolve().parents[1]
RT = PORT / "runtime"

HEAD = r"""
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <tmmintrin.h>
#include <stdio.h>
#include "xb.h"
void port_log(const char *fmt, ...) { (void)fmt; }
#define CHECK(x) do { if (!(x)) { printf("failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)
"""

MEMORY = r"""
int main(void)
{
    const u32 a = 0x2003f000u; /* 63 and 64 straddle bitmap words */
    u64 now = 0, before;
    tc_base = VirtualAlloc(NULL, 0x40000000u, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    CHECK(tc_base);
    CHECK(VirtualAlloc(tc_base + 0x20000000, 0x80000, MEM_COMMIT, PAGE_READWRITE));
    s_ww = 1;
    pages_mark(0x20000000, 0x80000, 1);
    ww_written(a, 8192);
    wp_init();
    wp_commit(a, 8192);
    CHECK(wf_on() && s_wf_bitmap && sizeof s_wf_bits == 16384);
    CHECK(xb_mem_write_gen(a, 8192, &now) != ~0ull);
    before = now;
    tc_base[a + 4096] = 7;
    CHECK(xb_mem_write_gen(a, 8192, &now) == ~0ull);
    CHECK(wf_known(a >> 12, (a >> 12) + 1, 8192));
    CHECK(!wf_known(a >> 12, a >> 12, 1));
    xb_mem_frame_end();
    CHECK(xb_mem_write_gen(a, 8192, &now) > before && now > before);
    for (unsigned i = 0; i < 2; ++i) {
        tc_base[a + 4096]++;
        CHECK(xb_mem_write_gen(a + 4096, 16, &now) == ~0ull);
        xb_mem_frame_end();
    }
    CHECK(wf_known(a >> 12, (a >> 12) + 1, 8192)); /* deferred hot block */
    CHECK(xb_mem_write_gen(a + 4096, 65537, &now) != ~0ull);
    CHECK(!wf_known(a >> 12, (a >> 12) + 1, 16));
    frame += 8;
    CHECK(xb_mem_write_gen(a, 8192, &now) != ~0ull);
    CHECK(xb_mem_write_gen_quiet(a, 8192, &now) != ~0ull);
    before = now;
    tc_base[a]++; /* must untrust the range immediately */
    CHECK(xb_mem_write_gen_quiet(a, 8192, &now) == ~0ull);
    CHECK(xb_mem_write_gen(a, 8192, &now) == ~0ull || now > before);
    return 0;
}
"""

UPLOAD = r"""
#define CB_SNAP_AT 0x480u
#define XB_D3D_FLOAT_OFFSET 0x780u
#define XB_KIT_CB_WORDS 28
typedef struct { u32 snap, next_draw; } CbCall;
typedef struct { unsigned n, end_seq; CbCall *call; u8 *dchunk[1]; } CbList;
static int cb_delta_on(void) { return 1; }
static float constants[2][1024];
const float *xb_gpu_constants(int p) { return constants[p]; }
#include "xb_d3d_cb_batch.h"
static ID3D11Device *s_dev;
static ID3D11DeviceContext *s_ctx;
static LONG s_const_dirty[2];
static struct { ID3D11Buffer *pcb[3], *vcb[6]; UINT pfirst[3], vfirst[6], pcount[3], vcount[6]; } s_sf;
#include "xb_gpu_ring.h"
#include "xb_gpu_batch.h"

int main(void)
{
    u32 words[16] = {0};
    CbCall calls[] = {{1,0}, {0,0}, {5,0}, {29,0}};
    CbList list = {4, 42, calls, {(u8 *)words}};
    D3D11_BUFFER_DESC desc;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Buffer *readback = NULL;
    UINT at, mismatch;
    const u32 expected = 0x12345678;
    words[1] = 1;
    words[2] = 0x300 / 16;
    words[3] = 0x78563412;
    words[7] = 1;
    words[8] = (0x300 + 4096) / 16;
    words[9] = 0x01000000;
    cb_link_draws(&list);
    CHECK(calls[0].next_draw == 2 && calls[2].next_draw == 3);
    CHECK(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0,
                                     D3D11_SDK_VERSION, &s_dev, NULL, &s_ctx)));
    t_batch_list = &list;
    ring_room(8960);
    CHECK(s_ring);
    batch_begin(256, 256);
    CHECK(s_batch.count == 3 && s_ring_dues == 1 && s_ring_at == 24576);
    CHECK(batch_put(0, constants[0], 4096) == 0);
    CHECK(ring_flush());
    t_batch_at = 2;
    batch_begin(256, 256);
    memcpy(constants[0], &expected, 4);
    at = batch_put(0, constants[0], 4096);
    CHECK(at == 8192 && !s_ring_dues);
    bind_cb(0, 0, 0, s_ring, at / 16, 256);
    t_batch_at = 3;
    batch_begin(256, 256);
    CHECK(batch_put(0, constants[0], 4096) == 16384);
    mismatch = batch_put(1, constants[1], 4096);
    CHECK(mismatch == 24576 && s_ring_dues == 1 && ring_flush());
    ID3D11Buffer_GetDesc(s_ring, &desc);
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(s_dev, &desc, NULL, &readback)));
    ID3D11DeviceContext_CopyResource(s_ctx, (ID3D11Resource *)readback, (ID3D11Resource *)s_ring);
    CHECK(SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)readback, 0, D3D11_MAP_READ, 0, &map)));
    CHECK(!memcmp((u8 *)map.pData + at, &expected, 4));
    CHECK(*(u32 *)((u8 *)map.pData + 20480) == 1);
    CHECK(!memcmp((u8 *)map.pData + mismatch, constants[1], 4096));
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)readback, 0);
    s_ring_at = s_ring_bytes;
    ring_frame();
    ring_room(8960);
    batch_begin(256, 256);
    CHECK(batch_put(0, constants[0], 4096) == 0 && s_ring_dues == 1 && ring_flush());
    return 0;
}
"""


SLOTS = r"""
struct XbHostTex { XbHostTex *stack; UINT vd; ID3D11ShaderResourceView *srv; int alpha2; };
typedef struct { u32 volume_slots; } HostShader;
u32 xb_slot_fetch[17][4], xb_slot_fetch_w05[17][3], xb_tex_gamma[17], xb_tex_bias[17], xb_rs_epoch;
volatile long xb_ss_dirty;
static u32 s_tex_guest[17], s_bool_const[8], s_dw[3], s_dc;
static int s_target_bias[4], s_target_fmt[4], s_scissor_set;
static unsigned s_game_w = 1280, s_game_h = 720, lookups;
static float s_hud_x = 1, s_hud_y = 1;
static struct { float w, h, zmin, zmax; } s_vp;
static XbHostTex *s_tex[17], *s_target[4];
static ID3D11DeviceContext *s_ctx;
static ID3D11Device *s_dev;
static ID3D11PixelShader *s_flat_ps;
static ID3D11SamplerState *s_sampler;
static struct { ID3D11SamplerState *sm[16]; ID3D11ShaderResourceView *srv[17]; } s_sf;
static int dev_words_on(void) { return 1; }
static int depth_word_on(void) { return 1; }
static int zflip_vs_on(void) { return 0; }
static float target_clamp_mode(void) { return 1; }
#define xb_cogbox_rt_bias() 0
#define xenos_exp_bias_factor(x) ((float)(x))
int xb_depth_on(void) { return 1; }
u32 xb_rs(unsigned state) { return state; }
u32 xb_ss(unsigned sampler, unsigned state) { (void)sampler; (void)state; ++lookups; return 0; }
void xb_stop(const char *kind, const char *detail, u32 value) { (void)kind; (void)detail; (void)value; abort(); }
#include "xb_gpu_sampling.h"
"""
SLOT_TEST = r"""
int main(void)
{
    unsigned previous;
    int changed;
    u32 full[64];
    const u32 *kb;
    XbHostTex t = {0};
    CHECK(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0,
                                     D3D11_SDK_VERSION, &s_dev, NULL, &s_ctx)));
    CHECK(bind_fast() && output_changed(0, 1, 1) && !output_changed(1, 1, 1));
    ++xb_rs_epoch;
    CHECK(output_changed(1, 1, 1));
    s_dirty_sampler = 0x1ffffu;
    for (unsigned step = 0; step < 1024; ++step) {
        unsigned i = step % 17;
        xb_tex_gamma[i] = step & 15;
        xb_tex_bias[i] = (step >> 2) & 15;
        xb_slot_fetch_w05[i][2] = 1;
        xb_slot_fetch_w05[i][0] = (step & 7) << 10;
        xb_gpu_bind_texture(i, step % 3 ? &t : NULL, step);
        s_ps_sampler_due |= s_dirty_sampler;
        if (!(step % 9)) s_bool_const[0]++;
        if (!(step % 11)) s_dw[1]++;
        if (!(step % 13)) s_vp.w += 1;
        kb = kit_cached(step != 0, 1, 1, &changed);
        bind_pixel_slots(step != 0, step != 0, NULL, 1);
        kit_regs(full);
        kit_extra(full, 1, 1, 0);
        CHECK(!memcmp(kb, full, sizeof full));
        previous = lookups;
        kit_cached(1, 1, 1, &changed);
        bind_pixel_slots(1, 1, NULL, 1);
        CHECK(!changed && lookups == previous);
    }
    CHECK(lookups);
    return 0;
}
"""


@unittest.skipUnless(shutil.which("cl"), "needs an x64 VS shell")
class Wave17(unittest.TestCase):
    def build(self, body):
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "check.c").write_text(HEAD + body)
            subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/DTC_PORT", "/D_CRT_SECURE_NO_WARNINGS",
                            "/DWIN32_LEAN_AND_MEAN", "/external:anglebrackets", "/external:W0", f"/I{RT}",
                            f"/I{PORT.parent / 'runtime'}", f"/I{PORT.parents[2] / 'port/base'}",
                            "check.c", "d3d11.lib", "dxguid.lib"], cwd=tmp, check=True)
            env = {k: v for k, v in os.environ.items() if not k.startswith("XB_")}
            subprocess.run([Path(tmp) / "check.exe"], cwd=tmp, env=env | {"XB_RING_LARGE": "0"}, check=True)

    def test_watch(self):
        src = (RT / "xb_mem.c").read_text()
        self.build("u8 *tc_base;\nstatic unsigned frame;\nunsigned xb_frame_number(void) { return frame; }\n" +
                   src[src.index("static volatile LONG64 s_page_bits"):src.index("static int commit(")] + MEMORY)

    def test_slots(self):
        state = (RT / "xb_gpu_state.h").read_text()
        bind = (RT / "xb_gpu_bind.h").read_text()
        self.build(SLOTS + state[state.index("static u32 s_dirty_tex"):state.index("/* rr[2i]")] +
                   bind[:bind.index('#include "xb_gpu_batch.h"')] + SLOT_TEST)

    def test_warp(self):
        self.build(UPLOAD)


if __name__ == "__main__":
    unittest.main()
