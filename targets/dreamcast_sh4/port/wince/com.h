/* Each interface in a group has one guest pointer to its vtable.
 * Method tokens are CE offsets. Host function pointers stay private. */
#ifndef DC_CE_COM_H
#define DC_CE_COM_H

typedef u32 (*CeMethod)(u32 index, const PortTcArgs *args);
typedef struct { u32 slots, count; CeMethod call; } CeTable;
static CeTable tables[16];
static u32 table_count;
static const GUID ce_unknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

static u32 com_create(u32 count, u32 methods, CeMethod call)
{
    if (table_count == _countof(tables)) return 0;
    u32 bytes = count * (methods + 1) * 4u;
    u32 base = local_resize(0, bytes, 0);
    if (!base) return 0;
    u32 *objects = ce_span(base, bytes);
    CeTable *table = &tables[table_count++];
    table->slots = base + count * 4u;
    table->count = count * methods;
    table->call = call;
    for (u32 i = 0; i < count; i++) objects[i] = table->slots + i * methods * 4u;
    for (u32 i = 0; i < table->count; i++) objects[count + i] = table->slots + i * 4u;
    return base;
}

static u32 com_query(const u32 *r, const GUID *iid, u32 *refs)
{
    if (!r[1] || !r[2]) return (u32)E_POINTER;
    const GUID *id = ce_span(r[1], sizeof *id);
    u32 *out = ce_span(r[2], 4);
    *out = 0;
    if (memcmp(id, iid, sizeof *id) && memcmp(id, &ce_unknown, sizeof *id)) return (u32)E_NOINTERFACE;
    *out = r[0];
    (*refs)++;
    return 0;
}
#endif
