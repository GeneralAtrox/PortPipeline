/* Dreamcast portable history. The reliable state envelope in np_state.c
 * applies XPRESS Huffman if smaller. Collapse repeated full pad sets first,
 * so even a long idle interval costs one run. DCR1 and raw v2 share the
 * count and the hash of the machine at the end of the exact input stream. */
enum { DC_RAW = 2, DC_RUNS = 0x31524344u }; /* DCR1, little endian */
typedef struct PadRun { u32 ticks; Pads value; } PadRun;

static int pack(void *ctx, u8 **out, u32 *bytes)
{
    (void)ctx;
    if (!boot || count + 1 != port_vblank_count()) return 0;
    Header h = {DC_RAW, count, dc_net_hash()};
    u32 raw = count * sizeof(Pads), size = 0;
    *out = malloc(sizeof h + raw);
    if (!*out) return 0;
    u8 *data = *out + sizeof h;
    for (u32 i = 0; i < count;) {
        if (size + sizeof(PadRun) >= raw) {
            memcpy(data, history, raw);
            size = raw;
            break;
        }
        PadRun run = {1, history[i++]};
        while (i < count && !memcmp(&run.value, &history[i], sizeof(Pads))) ++i, ++run.ticks;
        memcpy(data + size, &run, sizeof run);
        size += sizeof run;
    }
    if (size < raw) h.version = DC_RUNS;
    memcpy(*out, &h, sizeof h);
    *bytes = sizeof h + size;
    port_log("dc net: snapshot %u blanks, %u bytes -> %u before transport compression\n", count, raw + sizeof h, *bytes);
    return 1;
}

static int read_history(const Header *h, const u8 *data, u32 bytes, u32 *prefix)
{
    int runs = h->version == DC_RUNS;
    u32 stride = runs ? sizeof(PadRun) : sizeof(Pads);
    if ((!runs && h->version != DC_RAW) || h->count > MAX_TICKS || bytes % stride ||
        (runs ? bytes >= h->count * sizeof(Pads) : bytes != h->count * sizeof(Pads)) ||
        !reserve(h->count)) return 0;
    *prefix = min(count, h->count);
    u32 n = 0;
    for (u32 off = 0; off < bytes; off += stride) {
        PadRun run;
        if (runs) memcpy(&run, data + off, sizeof run);
        else {
            run.ticks = 1;
            memcpy(&run.value, data + off, sizeof(Pads));
        }
        if (!run.ticks || run.ticks > h->count - n ||
            (run.value.mask & ~((1u << room_seats) - 2u)) != 1u) return 0;
        for (u32 j = 0; j < run.ticks; ++j, ++n) {
            if (n < *prefix && memcmp(&history[n], &run.value, sizeof(Pads))) *prefix = 0;
            history[n] = run.value;
        }
    }
    return n == h->count;
}
