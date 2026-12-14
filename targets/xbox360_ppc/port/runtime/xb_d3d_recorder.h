/* XDK 20764. Guest BeginExport and EndExport still write packets directly.
 * Each recording thread needs a private ring, as does the display device. */
static void init_device_ring(u32 dev)
{
    u32 ring = xb_alloc(RING_BYTES);
    wr32(dev + 0x30u, ring);
    wr32(dev + 0x34u, ring + RING_BYTES);
    wr32(dev + 0x38u, ring + RING_BYTES - 0x1000u);
}

/* Direct3D_CreateDevice type 2 (8291a564) uses no presentation parameters. */
static int create_recorder(u32 output, u64 *r3)
{
    u32 rec = xb_alloc(0x10000);
    wr8(rec + XB_RECORD_DEVICE_FLAG, 0x80);
    init_device_ring(rec);
    wr32(output, rec);
    *r3 = 0;
    return 1;
}
