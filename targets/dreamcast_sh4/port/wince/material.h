/* IDirect3DMaterial3. D3DMATERIAL contains a size, four RGBA colours,
 * specular power, texture handle and ramp size. */
#ifndef DC_CE_MATERIAL_H
#define DC_CE_MATERIAL_H

enum { MATERIAL_SLOTS = 6, MATERIAL_COUNT = 16 };
static u32 material_base;
static struct CeMaterial {
    u32 refs, desc[20], handle;
} materials[MATERIAL_COUNT];

static int valid_material(u32 handle)
{
    u32 off = handle - material_base;
    return handle && !(off & 3u) && off / 4u < MATERIAL_COUNT && materials[off / 4u].handle == handle;
}

static u32 material_method(u32 index, const PortTcArgs *args)
{
    static const GUID iid = {0xca9c46f4, 0xd3c5, 0x11d1, {0xb7, 0x5a, 0, 0x60, 8, 0x52, 0xb3, 0x12}};
    const u32 *r = args->r;
    u32 which = index / MATERIAL_SLOTS, method = index % MATERIAL_SLOTS;
    struct CeMaterial *m = &materials[which];
    if (!m->refs || r[0] != material_base + which * 4u) {
        port_exit("invalid Direct3D material", PORT_EXIT_FAILED);
        return 0;
    }
    switch (method) {
    case 0: return com_query(r, &iid, &m->refs);
    case 1: return ++m->refs;
    case 2:
        if (!--m->refs) m->handle = 0;
        return m->refs;
    case 3: /* SetMaterial */
    case 4: { /* GetMaterial */
        u32 *desc = ce_span(r[1], sizeof m->desc);
        if (desc[0] != sizeof m->desc) return (u32)E_INVALIDARG;
        if (method == 3) memcpy(m->desc, desc, sizeof m->desc);
        else memcpy(desc, m->desc, sizeof m->desc);
        return 0;
    }
    case 5: /* GetHandle */
        if (!device3_refs || r[1] != device3 || !r[2]) return (u32)E_INVALIDARG;
        m->handle = r[0];
        *(u32 *)ce_span(r[2], 4) = m->handle;
        return 0;
    }
    return (u32)E_NOTIMPL;
}

static u32 create_material(u32 result, u32 outer)
{
    if (!result || outer) return (u32)E_INVALIDARG;
    if (!material_base) material_base = com_create(MATERIAL_COUNT, MATERIAL_SLOTS, material_method);
    if (!material_base) return (u32)E_OUTOFMEMORY;
    for (u32 i = 0; i < MATERIAL_COUNT; i++) {
        struct CeMaterial *m = &materials[i];
        if (m->refs) continue;
        memset(m, 0, sizeof *m);
        m->desc[0] = sizeof m->desc;
        m->refs = 1;
        *(u32 *)ce_span(result, 4) = material_base + i * 4u;
        return 0;
    }
    return (u32)E_OUTOFMEMORY;
}
#endif
