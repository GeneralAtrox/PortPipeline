/* XDK 3529 command recording. Included by xb_d3d_3529.h. */
enum { RECORD_COUNT_3529 = 3, RECORD_BYTES_3529 = 0x1080 };

/* The SDK clears the three embedded descriptors on every recording, including
 * their segment pointers. Each needs a separate writable cursor until close.
 * Keep their scratch storage with the device, past the advertised ring end.
 * Replays consume the copied calls and constants, never these inline words. */
static u32 record_segment_3529(u32 block)
{
    u32 dev = rd32(block + 0x10u), offset = block - dev - 0x32a0u;
    if (dev && offset < RECORD_COUNT_3529 * 0x14u && offset % 0x14u == 0) {
        u32 ring = rd32(dev + 0x3b30u);
        if (ring) {
            u32 segment = ring + RING_BYTES + offset / 0x14u * RECORD_BYTES_3529;
            memset(tc_base + segment, 0, RECORD_BYTES_3529);
            return segment;
        }
    }
    return xb_alloc(RECORD_BYTES_3529);
}

static void reset_record_cursor_3529(u32 dev)
{
    u32 ring = rd32(dev + 0x3b30u);
    wr32(dev + 0x28u, ring);
    wr32(dev + 0x2cu, ring + RING_BYTES);
    wr32(dev + 0x30u, ring + RING_BYTES - 0x1000u);
    wr32(dev + 0x34c4u, ring);
}

static void release_command_buffer_3529(const TcArgs *a)
{
    u32 buffer = (u32)a->r[0], physical = rd32(buffer + 0x98u);
    TcArgs call = *a;
    xb_d3d_guest_freed(buffer, 4);
    if (physical) {
        /* The native cache flush covers push words. The host submits its own copy. */
        call.r[0] = physical;
        call.r[1] = 0xb1800000u;
        tc_call(0x821574c8u, &call);
    } else {
        u32 lock = rd32(rd32(XB_D3D_DEVICE_HOLDER)) + 0x34f0u;
        call.r[0] = lock;
        tc_call(0x826bec94u, &call);
        call.r[0] = rd32(buffer + 0xa4u);
        tc_call(rd32(buffer + 0xb0u), &call);
        call.r[0] = lock;
        tc_call(0x826bec84u, &call);
    }
}

static void record_tiles_3529(u32 dev, u32 buffer, u32 flags, u32 rects, u32 count)
{
    CbTiles3529 *tiles = &t_rec->tiles;
    memset(tiles, 0, sizeof *tiles);
    if (!(flags & 3u)) return;
    if ((flags & 3u) != 1u || !count || count > sizeof tiles->rect / sizeof tiles->rect[0] ||
        !guest_readable(rects, count * 16u))
        xb_stop("d3d_cb", "invalid or unsupported XDK 3529 tiling description", count);
    tiles->count = count;
    for (u32 i = 0; i < count; ++i) {
        u32 *r = tiles->rect[i];
        for (u32 j = 0; j < 4; ++j) {
            r[j] = rd32(rects + i * 16u + j * 4u);
            wr32(dev + 0x30bcu + i * 16u + j * 4u, r[j]);
        }
        if (r[0] >= r[2] || r[1] >= r[3] || r[2] > 8192u || r[3] > 8192u)
            xb_stop("d3d_cb", "invalid XDK 3529 tile rectangle", i);
        if (r[2] > tiles->width) tiles->width = r[2];
        if (r[3] > tiles->height) tiles->height = r[3];
        wr32(dev + 0x31acu + i * 8u, r[0] & ~31u);
        wr32(dev + 0x31b0u + i * 8u, r[1] & ~31u);
    }
    wr32(dev + 0x30b8u, count);
    wr32(dev + 0x3264u, tiles->width);
    wr32(dev + 0x3268u, tiles->height);
    wr32(dev + 0x326cu, 0);
    wr32(dev + 0x309cu, 2);
    wr8(dev + 0x2a38u, rd8(dev + 0x2a38u) | 0x38u);
    wr32(buffer + 0x6cu, rd32(buffer + 0x6cu) | 0x800u);
    D3D_LOG("d3d XDK 3529 recording %08x: %u tiles, union %ux%u\n", buffer, count, tiles->width, tiles->height);
}

static int begin_record_3529(const TcArgs *a, u64 *r3)
{
    u32 dev = (u32)a->r[0], buffer = (u32)a->r[1], flags = (u32)a->r[2], tags = (u32)a->r[3];
    if (t_rec) xb_stop("d3d_cb", "BeginCommandBuffer while this thread records another", t_rec->cb);
    /* The guest keeps its descriptor, inheritance tags and a writable cursor for the SDK's inline setters. */
    for (unsigned i = 0; i < 10; ++i) {
        u32 tag = tags ? rd32(tags + 4u * i) : 0;
        wr32(buffer + 0x18u + 4u * i, tag);
        wr32(buffer + 0x40u + 4u * i, tag);
        wr32(dev + 4u * i, ~tag);
    }
    wr32(buffer + 8u, 0);
    wr32(buffer + 0x6cu, (rd32(buffer + 0x6cu) & ~0x1c8fu) | ((flags & 0x10u) ? 0x480u : 0) | 2u);
    memset(tc_base + buffer + 0x70u, 0, 0x24u);
    wr32(dev + 0x3354u, buffer);
    wr32(dev + 0x3090u, ~0u);
    wr32(dev + 0x3094u, 0);
    wr32(dev + 0x3098u, 0);
    wr32(dev + 0x2a30u, 0);
    wr32(dev + 0x2a34u, 0);
    memset(tc_base + dev + 0x400u, 0, 0x300u);
    wr8(dev + 0x2a38u, (u8)(rd8(dev + 0x2a38u) & ~0x38u));
    reset_record_cursor_3529(dev);
    int begun = cb_entry(0x82743190u, a, r3);
    record_tiles_3529(dev, buffer, flags, (u32)a->r[5], (u32)a->r[6]);
    return begun;
}
