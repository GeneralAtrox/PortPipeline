/* Never block the kernel timestamp timer on pipe IO. Serialize blank loads with Swap
 * (including scene_dump_poll and pad sampling) and never count time waiting for the client. */
void xb_step_blank(int shown);
static ULONGLONG step_last;
static int stepping;
static DWORD WINAPI step_clock(LPVOID arg)
{
    u64 due = host_ticks(1000000u);
    unsigned carry = 0;
    (void)arg;
    for (;;) {
        u64 now = host_ticks(1000000u);
        if (now > due + 2000000u / xb_target_hz()) due = now, carry = 0;
        due += xb_period(1000000u, xb_target_hz(), &carry);
        while (host_ticks(1000000u) < due) pace_nap_until(due, 0);
        if (!gfx_try_lock()) continue;
        /* While Swap is idle, an explicit fast clock can step on every deadline. */
        u64 idle = xb_high_rate() ? 1000000u : 2000000u;
        if (host_ticks(1000000u) - step_last >= idle / xb_target_hz()) {
            xb_step_blank(0);
            qa_step_vblank();
            xb_pads_poll();
        }
        gfx_unlock();
    }
}
