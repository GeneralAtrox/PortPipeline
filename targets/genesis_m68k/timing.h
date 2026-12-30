/* Mode 5 VINT is at slot zero of the first inactive line, after
   VBlank has begun. From the V-counter increment (BlastEm vdp.c,
   vdp_next_vint_z80): H40 3420 - 165*16, H32 (148-133 + 256-233)*20
   master clocks. Round up to the next 68000 clock. */
static unsigned vint_cycle(void)
{
    return ((regs[12] & 1 ? 780u : 760u) + 6) / 7;
}

#ifdef GEN_AUDIO
static unsigned audio_clocks, audio_edge, audio_carry;

/* The CPU and VDP keep the full line. Only the sound board's input
 * clock is divided, with a single remainder across all bus accesses. */
static unsigned audio_step(unsigned clocks)
{
    unsigned hz = gen_sim_hz(), own = gen_native_hz();
    if (hz == own) return gen_audio_advance(board, clocks);
    unsigned num = clocks * own + audio_carry;
    audio_carry = num % hz;
    return num >= hz ? gen_audio_advance(board, num / hz) : 0;
}

/* Split at the interrupt even when a stopped CPU or DMA spans the edge.
   Extra simulation fields advance the board but issue no extra interrupts. */
static void audio_until(unsigned end)
{
    if (audio_edge && end >= audio_edge) {
        m68k.cyc += audio_step(audio_edge - audio_clocks);
        audio_clocks = audio_edge;
        audio_edge = 0;
        if (!gen_sim_subtick()) gen_audio_vblank(board, gen_sim_hz() > gen_native_hz());
    }
    if (end > audio_clocks) {
        m68k.cyc += audio_step(end - audio_clocks);
        audio_clocks = end;
    }
}

static void audio_sync(void)
{
    unsigned t = (m68k.cyc - line_start) * 7;
    audio_until(t < 3420 ? t : 3420);
}
#endif

static void update_vint(void)
{
    if (vint_due && m68k.cyc - line_start >= vint_due) {
#ifdef GEN_AUDIO
        audio_sync();
#endif
        vint_due = 0;
        virq = 1;
        gen_event_cyc = line_start + line_cycles;
    }
}

static unsigned total_lines(void)
{
    return io[1] & 64 ? 313 : 262;
}

/* Slot of the vertical increment, discontinuity and H40 HSYNC durations
   from BlastEm vdp.c. H32 uses 171 uniform slots, H40 stretches 17. */
static unsigned hv_counter(void)
{
    static const u8 sync[] = {19,20,20,20,18,20,20,20,18,20,20,20,18,20,20,20,19};
    unsigned v = line, h, t = (m68k.cyc-line_start)*7;
    v = (v + t/3420) % total_lines();
    t %= 3420;
    if (io[1] & 64) {
        if (v >= (active_lines == 240 ? 267u : 259u)) v -= 57;
    } else if (v >= 235) v -= 6;

    if (!(regs[12] & 1)) {
        h = 133 + t/20;
        if (h >= 148) h += 85;
    } else if (t < 304) {
        h = 165 + t/16;
        if (h >= 183) h += 46;
    } else {
        t -= 304;
        for (h=230; h<247 && t>=sync[h-230]; h++) t -= sync[h-230];
        if (h == 247) h += t/16;
    }
    if (double_res) v = ((v << 1) & 254) | ((v >> 7) & 1);
    return (v & 255)<<8 | (h & 255);
}

/* One FIFO entry per word. VRAM needs two successive external slots.
   Slot positions in master clocks from H-int (GX vdp_ctrl.c). */
static unsigned fifo_due[4], fifo_next;

static unsigned next_slot(unsigned clocks)
{
    static const u16 narrow[] = {230,510,810,970,1130,1450,1610,1770,
                                2090,2250,2410,2730,2890,3050,3350,3370};
    static const u16 wide[] = {352,820,948,1076,1332,1460,1588,1844,1972,
                              2100,2356,2484,2612,2868,2996,3124,3364,3380};
    unsigned phase = clocks % 3420, base = clocks - phase;
    if (!(regs[1]&64) || (line + clocks/3420) % total_lines() >= active_lines) {
        unsigned n = regs[12]&1 ? 205 : 167;
        return base + ((phase*n/3420 + 1)*3420 + n-1)/n;
    }
    const u16 *slots = regs[12]&1 ? wide : narrow;
    unsigned slot_count = regs[12]&1 ? 18 : 16;
    for (unsigned i=0; i<slot_count; i++)
        if (slots[i] > phase) return base + slots[i];
    return next_slot(base + 3420);
}

static void drain_fifo(void)
{
    unsigned end = fifo_due[(fifo_next+3)&3];
    if ((m68k.cyc-line_start)*7 < end) m68k.cyc = line_start + (end+6)/7;
}

static void vdp_fifo_push(void)
{
    if ((mode & 3) == 2) return;
    unsigned now = (m68k.cyc - line_start)*7;
    unsigned oldest = fifo_due[fifo_next], newest = fifo_due[(fifo_next+3)&3];
    if (now < oldest) {
        m68k.cyc += (oldest-now+6)/7;
        now = (m68k.cyc - line_start)*7;
    }
    unsigned t = next_slot(newest > now ? newest : now);
    fifo_due[fifo_next] = mode == 1 ? next_slot(t) : t;
    fifo_next = (fifo_next+1)&3;
}

static int early_write(void)
{
    return (m68k.cyc-line_start)*7 < (regs[12]&1 ? 872u : 860u);
}

static unsigned fifo_status(void)
{
    unsigned now = (m68k.cyc-line_start)*7;
    if (now >= fifo_due[(fifo_next+3)&3]) return 0x200;
    return now < fifo_due[fifo_next] ? 0x100 : 0;
}

/* The scheduler starts a line at the vertical counter increment (H interrupt).
   VDP status bit 2 uses master clocks from that edge, seven per 68000 cycle.
   Wrap reads inside an instruction that straddles the next line. */
static u32 hblank_status(void)
{
    u32 clocks = ((m68k.cyc - line_start) % line_cycles) * 7;
    int h40 = regs[12] & 1;
    return clocks >= (h40 ? 228u : 280u) && clocks < (h40 ? 872u : 860u) ? 4 : 0;
}

/* A newly unmasked H interrupt can be sampled before the following
   instruction enables a pending V interrupt. On the acknowledge cycle
   the VDP clears the highest source then asserted, even when the CPU
   has already sampled level 4 (BlastEm vdp_int_ack). */
static unsigned hirq, hint_enabled;
unsigned sampled_hint;

static void service_interrupt(void)
{
    unsigned vertical = virq && (regs[1] & 32);
    unsigned horizontal = hirq && (regs[0] & 16);
    unsigned level = sampled_hint ? 4 : vertical ? 6 : horizontal ? 4 : 0;
    unsigned delay = hint_enabled && !sampled_hint && virq && !vertical;
    hint_enabled = sampled_hint = 0;
    if (level <= ((m68k.sr >> 8) & 7u)) return;
    if (delay && !m68k.stopped) {
        sampled_hint = 1;
        return;
    }
    if (vertical) virq = 0;
    else if (horizontal) hirq = 0;
    m68k.stopped = 0;
    /* VPA synchronizes interrupt acknowledge to the ten-clock E period.
       exception() already charges 54 including the vector and stack. */
    unsigned wait = 5 + (10 - m68k.cyc % 10) % 10;
#ifdef GEN_CAUSAL
    probe_visit(0xfffffffeu);
#endif
    exception(24+level);
    m68k.cyc += wait - 10;
    m68k.sr = (u16)((m68k.sr & ~1792) | (level<<8));
}

/* A 68K DMA owns the bus until the last transfer. Consume only this
   line's bandwidth here. The scheduler resumes the transfer after
   each line event, even across a frame boundary. */
static void data_word(u32 v);
static u32 dma_source, dma_words, half_word;

static void dma_slice(void)
{
    unsigned elapsed = m68k.cyc - line_start;
    if (elapsed >= line_cycles) return;
    int wide = regs[12] & 1;
    unsigned slots = line < active_lines && (regs[1]&64) ? (wide ? 18 : 16) : (wide ? 205 : 167);
    unsigned unit = mode == 1 ? 2 : 1;
    unsigned need = dma_words * unit - half_word;
    unsigned spent = (elapsed * slots + line_cycles - 1) / line_cycles;
    unsigned take = need < slots-spent ? need : slots-spent;
    unsigned words = (take + half_word)/unit;
    half_word = (take + half_word)%unit;
    dma_words -= words;
    m68k.cyc = line_start + ((spent+take)*line_cycles + slots-1)/slots;
    while (words--) {
        data_word(sat_snd_rd(dma_source & 0xffffff, 2));
        dma_source += 2;
    }
}

static void dma_transfer(u32 src, u32 words)
{
    dma_source = src;
    dma_words = words;
    half_word = 0;
    dma_slice();
}

static unsigned hcount, remainder;

static void advance_line(void)
{
    remainder += 3420;
    line_cycles = remainder / 7;
    remainder %= 7;
    for (int i=0; i<4; i++)
        fifo_due[i] = fifo_due[i] > 3420 ? fifo_due[i]-3420 : 0;
#ifdef GEN_AUDIO
    audio_clocks = 0;
    audio_edge = line == active_lines ? vint_cycle() * 7 : 0;
#endif
    if (line == active_lines) vint_due = vint_cycle();
    gen_event_cyc = line_start + (vint_due && vint_due < line_cycles ? vint_due : line_cycles);
#ifdef GEN_HOST
#endif
    if (line >= active_lines) hcount = regs[10];
    else {
#ifdef GEN_CAUSAL
        if (frame + 1 >= probe_start || frame % 60 == 59) draw_line(line);
#elif defined(PLAY)
        draw_line(line);
#else
        if (double_res || frame % 60 == 59) draw_line(line);
#endif
        if (!hcount--) {
            hirq = 1;
            hcount = regs[10];
        }
    }
    if (dma_words) dma_slice();
}

/* Distance from the first real read, not from the later branch. A poll of
   the H byte/word changes too often to skip. The V byte and BUSACK are
   stable to the line boundary. Status may change at either HBlank edge,
   the next FIFO retirement or VINT. The caller also caps at the CPU event. */
u32 gen_poll_distance(u32 a, u32 width, u32 read_cycle)
{
    u32 elapsed = read_cycle - line_start;
    if (elapsed >= line_cycles) return 0;
    u32 end = line_cycles;
    if ((a & ~1u) == 0xc00008 && (width != 1 || (a & 1))) return 0;
    if ((a & ~1u) == 0xc00004) {
        unsigned edges[] = {regs[12]&1 ? 228u : 280u, regs[12]&1 ? 872u : 860u,
                            fifo_due[fifo_next], fifo_due[(fifo_next+3)&3]};
        for (unsigned i=0; i<4; i++) {
            unsigned at = (edges[i]+6)/7;
            if (at > elapsed && at < end) end = at;
        }
    }
    return end-elapsed;
}
