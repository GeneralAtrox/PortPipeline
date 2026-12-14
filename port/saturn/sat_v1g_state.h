/* Private to sat_v1g.c. A state holds the guest framebuffers, never device resources.
 * Read back native targets before saving. After a load, neither target nor the
 * in-between frame's temporary copy belongs to the restored timeline. */
void sat_v1g_state(int loading)
{
    if (!g_rt[0].tex) return;
    gfx_lock();
    if (loading) {
        for (int i = 0; i < 3; i++) {
            g_rt[i].valid = g_rt[i].ahead = 0;
            g_rt[i].stale = 1;
        }
        g_saved_valid = 0;
    } else {
        sync_cpu(0), sync_cpu(1);
    }
    gfx_unlock();
}

void sat_v1g_save(const u8 *fb)
{
    int i = fb == sat_v1_fb[0] ? 0 : 1;
    if (!g_rt[2].tex) return;
    gfx_lock();
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)g_rt[2].tex, (ID3D11Resource *)g_rt[i].tex);
    g_saved_valid = g_rt[i].valid, g_rt[2].stale = g_rt[i].stale, g_rt[2].ahead = g_rt[i].ahead;
    gfx_unlock();
}

void sat_v1g_restore(const u8 *fb)
{
    int i = fb == sat_v1_fb[0] ? 0 : 1;
    if (!g_rt[2].tex) return;
    gfx_lock();
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)g_rt[i].tex, (ID3D11Resource *)g_rt[2].tex);
    g_rt[i].valid = g_saved_valid, g_rt[i].stale = g_rt[2].stale, g_rt[i].ahead = g_rt[2].ahead;
    gfx_unlock();
}
