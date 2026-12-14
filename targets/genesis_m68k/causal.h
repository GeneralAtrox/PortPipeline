/* Headless diagnostic only. Use the default (unoptimised) translation passes
   so every guest store crosses the bus and every instruction has a visit. */
static FILE *probe_out, *probe_input;
static u32 probe_pc, probe_pad, probe_start, probe_patch[6], probe_hits;
static int probe_collect;

static void probe_put(const void *p, size_t n)
{
    if (fwrite(p, 1, n, probe_out) != n) exit(20);
}

static void probe_open(void)
{
    probe_input = fopen("probe.in", "rb");
    probe_out = fopen("probe.out", "wb");
    if (!probe_input || !probe_out || fread(&probe_start, 4, 1, probe_input) != 1 ||
        fread(probe_patch, 4, 6, probe_input) != 6) exit(21);
}

static void probe_state(void)
{
    probe_put(ram, sizeof ram);
    probe_put(pixels, 224 * sizeof pixels[0]); /* Fixed-size probe protocol. */
}

static void probe_begin(void)
{
    int pad = fgetc(probe_input);
    if (pad == EOF) exit(22);
    probe_pad = (u32)pad;
    if (frame == probe_start) {
        probe_state();
        probe_collect = 1;
    }
}

void probe_visit(u32 pc)
{
    probe_pc = pc;
    if (probe_collect) probe_put(&pc, 4);
}

/* 24-bit PCs, FFFFFFFF ends a frame, FFFFFFFE denotes interrupt
   entry, 8w00aaaa introduces a w-byte work RAM store and its value. */
static u32 probe_write(u32 a, int size, u32 v)
{
    if (!probe_collect || (a & 0xffffff) < 0xe00000) return v;
    u32 tag = 0x80000000u | ((u32)size << 24) | (a & 65535);
    v &= size == 1 ? 255u : size == 2 ? 65535u : 0xffffffffu;
    if (frame == probe_patch[0] && probe_pc == probe_patch[1] &&
        (a & 65535) == probe_patch[2] && (u32)size == probe_patch[3] &&
        v == probe_patch[4] && !probe_hits) {
        probe_hits++;
        v = probe_patch[5];
    }
    probe_put(&tag, 4);
    probe_put(&v, 4);
    return v;
}

static void probe_end(void)
{
    if (!probe_collect) return;
    u32 end = 0xffffffffu;
    probe_put(&end, 4);
    probe_state();
}

static void probe_close(void)
{
    probe_put(&probe_hits, 4);
    if (fclose(probe_out) || fclose(probe_input)) exit(23);
}
