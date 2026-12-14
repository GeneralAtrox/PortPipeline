/* Both XDKs pass nine arguments. Recorded arrays already start at first. */
static void draw_indexed_up(const TcArgs *a)
{
    static __declspec(thread) u32 gathered, capacity;
    u32 dev = t_snap ? t_snap : (u32)a->r[0];
    u32 first = (u32)a->r[2], nv = (u32)a->r[3], ni = (u32)a->r[4], stride = (u32)a->s[0];
    u32 indices = tc_port_address((u32)a->r[5]), wide;
#ifdef XB_D3D_STATES_3529
    wide = (a->r[6] & 4u) != 0;
#else
    wide = (u32)a->r[6] == 1u; /* XDK 2417, draw.obj + 82315270 */
#endif
    u64 vertices = tc_port_address((u32)a->r[7]) + (t_snap ? 0 : (u64)first * stride);
    u64 bytes = (u64)ni * stride, size = (u64)nv * stride;
    if (!ni || !nv) return;
    if (!stride || bytes > 0x1000000u || size > 0x1000000u || vertices + size > 0x100000000ull ||
        !guest_readable((u32)vertices, (u32)size) || !guest_readable(indices, ni * (wide ? 4u : 2u)))
        xb_stop("d3d_draw", "DrawIndexedVerticesUP with unreadable input", (u32)vertices);
#ifdef XB_D3D_STATES_3529
    draw_state_3529(dev);
    if (!made_shaders_converted()) return;
    patch_fetches_3529(dev, a, stride);
#else
    s_fetch_dev = dev;
#endif
    if (bytes > capacity) {
        capacity = (u32)(bytes * 2u);
        if (capacity < 0x10000u) capacity = 0x10000u;
        gathered = xb_alloc(capacity);
    }
    for (u32 i = 0; i < ni; ++i) {
        u32 index = draw_index_at(indices, i, wide) - first;
        if (index >= nv) xb_stop("d3d_draw", "DrawIndexedVerticesUP references a vertex outside its range", index + first);
        memcpy(tc_base + gathered + i * stride, tc_base + (u32)vertices + index * stride, stride);
    }
    draw_vertices((u32)a->r[1], ni, gathered, stride);
}
