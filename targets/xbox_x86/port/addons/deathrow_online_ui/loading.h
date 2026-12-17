/* 13da80 is called after the real work. Its first wait only interpolates
 * the progress bar (13deb0/13e0d0). Leave the thread handshake intact. */
static void dro_finish_bar(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr; (void)ctx;
    u32 screen = cpu->esi;
    if (screen == 0x26192c || screen == 0x261944)
        wr32(screen + (screen == 0x26192c ? 0x14 : 0x20), rd32(0x2a7adc));
}

static void dro_load(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 frame = xbp_frame_number();
    ULONGLONG start = GetTickCount64();
    orig(cpu);
    port_log("deathrow: loader 13dae0 frame=%u..%u wall=%llu ms\n",
             frame, xbp_frame_number(), GetTickCount64() - start);
}

static void dro_wait(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 site = rd32(cpu->esp);
    if (site == 0x13db32) {
        /* Return through the scheduler so it owns the fiber stack,
         * wake deadlines and priority aging on every peer. */
        for (unsigned i = 0; i < 64 && !rd32(cpu->esi + 4); ++i)
            xbp_thread_yield(XBP_Y_YIELD, 0, 0);
        wr32(cpu->esp + 4, 0);
    }
    /* End the legal screen delay and the timed tip (elapsed float
     * at caller ESP+18, before the sleep argument and return address). */
    if (dro.boot && site == 0x140e90) wr32(cpu->esp + 4, 0);
    if (dro.boot && site == 0x142580) wr32(cpu->esp + 0x20, 0x41200000);
    orig(cpu);
}

/* The loader's final volume interpolation uses GetTickCount. Sample
 * exactly its end time, including the final volume update. */
static void dro_fade(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 site = rd32(cpu->esp);
    orig(cpu);
    if (site == 0x143b95) cpu->eax = cpu->edi;
}

/* 160c70 linearly scans the archive's list once per material. 193545
 * normally tail-calls the ASCII comparison at 1962a0. On a hit keep
 * the guest's virtual AddRef. Let retail handle misses and other locales. */
static void dro_material(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 sp = cpu->esp, site = rd32(sp);
    if ((site == 0xc7b2a || site == 0xc7b86) && !rd32(0x263fd8)) {
        const u8 *name = xbp_ram(rd32(sp + 8), 256);
        u32 node = rd32(rd32(sp + 4) + 0x18);
        for (unsigned i = 0; name && node && i < 4096; ++i, node = rd32(node + 8)) {
            u32 entry = rd32(node);
            if (!entry) break;
            u32 object = rd32(entry + 8);
            const u8 *key = xbp_ram(rd32(object + 8), 256);
            if (!key) break;
            for (unsigned k = 0; k < 256; ++k) {
                unsigned a = name[k], b = key[k];
                if (a >= 'A' && a <= 'Z') a += 32;
                if (b >= 'A' && b <= 'Z') b += 32;
                if (a != b) break;
                if (a) continue;
                cpu->ecx = object;
                xbp_guest_call(cpu, rd32(rd32(object) + 4), 0, NULL);
                cpu->eax = rd32(entry + 8);
                cpu->esp = sp + 24;
                return;
            }
        }
    }
    orig(cpu);
}

/* Diagnostics only. Measure consecutive input boundaries, including
 * transitions, and report the narrower active-play interval separately. */
static void dro_timing(void)
{
    static ULONGLONG last;
    static u32 previous, state;
    if (!desktop.trace) return;
    ULONGLONG now = GetTickCount64();
    u32 frame = xbp_frame_number(), current = dr_match_state();
    if (last && frame == previous + 1 && now - last > 250)
        port_log("deathrow: stall frame=%u wall=%llu ms in_play=%d\n", frame, now-last, state == 8 && current == 8);
    previous = frame;
    last = now;
    state = current;
}
