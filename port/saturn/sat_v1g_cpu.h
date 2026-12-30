/* Private to sat_v1g.c: the guest framebuffers' two owners. The GPU's targets hold what its lists drew; the CPU's copies
 * (sat_v1_fb and sat_wide.c's twins) hold what the game may read and write, and what the software VDP1 draws into.
 *  A write by the game: the buffer's GPU dots go into the CPU's copy, and the software VDP1 has that buffer until its frame
 *  ends (its next erase, or a list into the other buffer). The next list into it starts from an upload of the CPU's copy.
 *  A read by the game: the GPU's dots go into the CPU's copy and the GPU keeps the buffer. That needs the target to hold
 *  the chip's own words, one to a dot. At any other scale the dots are the nearest ones, which the game must not act
 *  on: the run's lists stay on the CPU from there.
 *  A game that touches every frame would pay a read back each time. When a GPU list is touched as soon as the last touch
 *  allowed one, the next lists stay on the CPU: one, then three, up to 15. A touch now and then costs only its own frame.
 * Nearest existing: sat_v1g_state.h (framebuffer transfers for save states). */
enum { BACK_MAX = 15 };
static u32 g_touches, g_seen, g_touch_seen, g_back, g_skip; /* g_seen: the lists so far, either way drawn */

static int one_to_one(void) { return !sat_gpu_map.ox && sat_gpu_map.nx == sat_gpu_map.dx && sat_gpu_map.ny == sat_gpu_map.dy; }

/* target i into the CPU's framebuffer (and its wide twin) when the GPU drew lists the CPU did not (ahead): before the
 * targets are made again, a list goes to the CPU, a save state or the game's own access. Under gfx_lock. */
static void sync_cpu(int i)
{
    const SatGpuMap *m = &sat_gpu_map;
    D3D11_TEXTURE2D_DESC t;
    D3D11_MAPPED_SUBRESOURCE s;
    ID3D11Texture2D *st = NULL;
    u8 *fb = sat_v1_fb[i], *twin = sat_wide_fb(fb);
    int at = twin ? sat_wide_ox : 0, side = twin && at == m->ox ? at : 0; /* the sides are the twin's only at its own width */
    if (!g_rt[i].ahead || !g_rt[i].tex) return;
    g_rt[i].ahead = 0;
    ID3D11Texture2D_GetDesc(g_rt[i].tex, &t);
    t.BindFlags = 0, t.Usage = D3D11_USAGE_STAGING, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &t, NULL, &st))) return;
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)st, (ID3D11Resource *)g_rt[i].tex);
    if (SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &s))) {
        g_rt[i].sampled = !one_to_one();
        for (int y = 0; y < 256 && sat_gpu_loy(y) < (int)m->vh; y++) {
            const u16 *row = (const u16 *)((const u8 *)s.pData + (u32)sat_gpu_loy(y) * s.RowPitch);
            for (int x = -side; x < 512 + side; x++) { /* the framebuffer's columns; past them only the twin has any */
                int c = sat_gpu_lox(x + m->ox);
                u32 o = ((u32)y * 1024u + (u32)(x + at)) * 2u;
                if (c >= (int)m->vw || x + at >= 1024) break;
                if (x >= 0 && x < 512) fb[(y * 512 + x) * 2] = (u8)(row[c] >> 8), fb[(y * 512 + x) * 2 + 1] = (u8)row[c];
                if (twin) twin[o] = (u8)(row[c] >> 8), twin[o + 1u] = (u8)row[c];
            }
        }
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)st, 0);
    }
    ID3D11Texture2D_Release(st);
}

/* sat_vdp.c, before each access by the game to the framebuffer being drawn into: at most one touch a frame gets past the
 * first line's tests */
void sat_v1g_fb_touched(int write)
{
    int i = sat_v1_draw_fb() == sat_v1_fb[1], had = g_rt[i].ahead;
    if (!g_want || g_fail || !g_lists || (write ? g_rt[i].cpu : !had && !g_rt[i].sampled)) return;
    if (had) {
        gfx_lock(), sync_cpu(i), gfx_unlock();
        if (g_touches && g_seen - g_touch_seen <= g_back + 2u) g_back = g_back * 2u + 1u < BACK_MAX ? g_back * 2u + 1u : BACK_MAX;
        else g_back = 0;
        g_skip = g_back, g_touch_seen = g_seen;
    }
    if (write) g_rt[i].cpu = g_rt[i].stale = 1, g_rt[i].valid = 0;
    else if (!one_to_one()) g_fail = 1, gfx_lock(), sync_cpu(1 - i), gfx_unlock(); /* the other buffer is the CPU's from here too */
    if (!g_touches++ || g_fail)
        port_log("vdp1: the game %s its framebuffer: %s (vertical blank %u)\n", write ? "writes" : "reads",
                 g_fail ? "drawn on the CPU from here" : write ? "that frame drawn on the CPU" : "the GPU's dots read back", sat_vblank_count());
}

/* a list into buffer i that the CPU's VDP1 must draw: a frame the game wrote into, or a game that does so all the time */
static int cpu_has(int i)
{
    g_seen++;
    g_rt[1 - i].cpu = 0; /* that buffer's frame is over */
    if (g_rt[i].cpu) return 1;
    return g_skip ? g_skip--, 1 : 0;
}

/* what the CPU draws into buffer i next must start from the GPU's dots, and the GPU's next list from the CPU's */
static int to_cpu(int i)
{
    if (g_rt[i].ahead) gfx_lock(), sync_cpu(i), gfx_unlock();
    return g_rt[i].valid = 0, g_rt[i].stale = 1, 0;
}
