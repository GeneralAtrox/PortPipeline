/* A standard VMU has one monochrome display and one 192-byte block.
 * Each open card keeps its own guest buffer until FreeLcdBuffer. */
#ifndef DC_CE_LCD_H
#define DC_CE_LCD_H
enum { LCD_SLOTS = 9, LCD_BYTES = 48 * 32 / 8 };
static u32 lcd_objects, lcd_refs[2], lcd_buffer[2];
static int lcd_owned[2];

static u32 lcd_method(u32 index, const PortTcArgs *args)
{
    static const GUID iid = {0x7383a1e8, 0x0aca, 0x11d2, {0xb0, 0xf7, 0, 0xc0, 0x4f, 0xc3, 0x24, 0xf3}};
    const u32 *r = args->r;
    u32 socket = index / LCD_SLOTS, id = socket + 1;
    if (r[0] != lcd_objects + 4u * socket || !lcd_refs[socket]) return (u32)E_INVALIDARG;
    switch (index % LCD_SLOTS) {
    case 0: return com_query(r, &iid, &lcd_refs[socket]);
    case 1: return ++lcd_refs[socket];
    case 2:
        if (!--lcd_refs[socket]) lcd_owned[socket] = 0;
        return lcd_refs[socket];
    case 3: return TRUE; /* IsStandardLcd */
    case 5: /* GetLcdBuffer */
        if (r[3] != LCD_BYTES || lcd_owned[socket] || !r[1] || !r[2]) return (u32)E_INVALIDARG;
        if (!lcd_buffer[socket]) lcd_buffer[socket] = local_resize(0, LCD_BYTES, 0);
        if (!lcd_buffer[socket]) return (u32)E_OUTOFMEMORY;
        lcd_owned[socket] = 1;
        *(u32 *)ce_span(r[1], 4) = lcd_buffer[socket];
        *(u32 *)ce_span(r[2], 4) = id;
        return 0;
    case 6: /* FreeLcdBuffer */
        if (r[1] != id || !lcd_owned[socket]) return (u32)E_INVALIDARG;
        lcd_owned[socket] = 0;
        return 0;
    case 7: /* SendLcdBuffer */
        if (r[1] != id || !lcd_owned[socket] || r[2] || (u8)r[3] || args->s[4]) return (u32)E_INVALIDARG;
        if (args->s[5]) {
            u32 slot = args->s[5] - CE_EVENT_BASE;
            if (slot >= _countof(events) || !events[slot].open) return (u32)E_INVALIDARG;
            events[slot].signalled = 1;
        }
        maple_lcd_show(socket, ce_span(lcd_buffer[socket], LCD_BYTES));
        return 0;
    }
    port_exit("unsupported VMU screen operation", PORT_EXIT_FAILED);
    return (u32)E_FAIL;
}

static u32 maple_create(const CeImport *imp, const PortTcArgs *args)
{
    const GUID *id = ce_span(args->r[0], sizeof *id);
    u32 *out = ce_span(args->r[1], 4);
    *out = 0;
    for (u32 socket = 0; socket < 2; socket++) {
        GUID expected = {4, 0xd84d, 0x11d0, {0, 0x10, 5, 0, 0, 1, 0, 0}};
        expected.Data4[4] = (u8)(32u | (4u >> socket));
        if (memcmp(id, &expected, sizeof expected)) continue;
        if (!(maple_card_sockets() & (1u << socket))) return (u32)E_FAIL;
        if (!lcd_objects) lcd_objects = com_create(2, LCD_SLOTS, lcd_method);
        if (!lcd_objects) return (u32)E_OUTOFMEMORY;
        lcd_refs[socket]++;
        *out = lcd_objects + socket * 4u;
        return 0;
    }
    return unsupported(imp, args);
}
#endif
