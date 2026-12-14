/* Packet cursor helpers and validation of the current voice buffers. */
static u32 phys_of(u32 addr)
{
    return (addr >= 0x20000000u && addr < 0x70000000u) ? (addr - 0x20000000u) : (addr & 0x1fffffffu);
}

static int xma2(u32 h) { return (h >> 8 & 7u) == 1u; }

static u32 header(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static u32 bit(const Voice *v, u32 at)
{
    return v->win[at / 8u] >> (7u - at % 8u) & 1u;
}

/* Zero means that more data is needed, ~0u means an invalid frame length. */
static u32 frame_end(const Voice *v, u32 pos)
{
    u32 at = pos, len = 0;
    for (u32 k = 0; k < 15u; k++, at++) {
        if (!(at % PACKET_BITS)) at += 32u;
        if (at >= v->n * PACKET_BITS) return 0;
        len = len << 1 | bit(v, at);
    }
    if (len < 15u || len == 0x7fffu) return ~0u;
    while (len > PACKET_BITS - pos % PACKET_BITS) {
        len -= PACKET_BITS - pos % PACKET_BITS;
        pos = (pos / PACKET_BITS + 1u) * PACKET_BITS + 32u;
    }
    return pos + len;
}

static void drop_packet(Voice *v)
{
    v->n--;
    memmove(v->win, v->win + PACKET_BYTES, v->n * PACKET_BYTES);
    memmove(v->packet, v->packet + 1, v->n * sizeof v->packet[0]);
    if (v->held) v->held--;
    v->sync = 1;
    v->pos = 32u;
}

/* XMA1 uses the trailing bit for further frame starts; XMA2 stores a frame count in the header. */
static void advance_frame(Voice *v, u32 end)
{
    u32 h = header(v->win);
    v->pos = end;
    v->left = xma2(h) ? v->left - 1u : end < PACKET_BITS && bit(v, end - 1u);
}

/* Initialize from the first frame advertised by this block. When a guest seeks inside it, count past earlier frames. */
static void sync_packet(Voice *v)
{
    u32 h = header(v->win), first = 32u + (h >> 11 & 0x7fffu), seek = v->pos;
    u32 skip_mask = xma2(h) ? 0xffu : 0x7ffu;
    v->left = first < PACKET_BITS && (h & skip_mask) != skip_mask ? (xma2(h) ? h >> 26 : 1u) : 0;
    v->pos = first;
    while (v->left && v->pos < seek) {
        u32 end = frame_end(v, v->pos);
        if (!end || end >= PACKET_BITS) v->left = 0;
        else advance_frame(v, end);
    }
    v->sync = 0;
}

static int context_live(u32 c, u32 d0, u32 in0, u32 in1, u32 out)
{
    if (!(rd32(c + 4u) & OUTPUT_VALID) || rd32(c + 28u) != out) return 0;
    if ((d0 & (1u << 20)) && rd32(c + 20u) != in0) return 0;
    if ((d0 & (1u << 21)) && rd32(c + 24u) != in1) return 0;
    return 1;
}
