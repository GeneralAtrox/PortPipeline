/* Private to sat_v1g.c. A state holds the guest framebuffers, never device resources.
 * Read back native targets before saving and invalidate both on load. */
void sat_v1g_state(int loading)
{
    if (!g_rt[0].tex) return;
    gfx_lock();
    if (loading) {
        for (int i = 0; i < 2; i++) {
            g_rt[i].valid = g_rt[i].ahead = g_rt[i].cpu = g_rt[i].sampled = 0;
            g_rt[i].stale = 1;
        }
        g_skip = 0;
    } else {
        sync_cpu(0), sync_cpu(1);
    }
    gfx_unlock();
}
