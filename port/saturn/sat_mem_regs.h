/* ---- plain register files: store, return, and log each distinct register's first access */
#define REGFILE 0x40
typedef struct {
    u32 lo;
    const char *name;
    u8 mem[0x10000];
    u8 seen[0x10000 / 4];
} RegFile;
static RegFile *g_rf[8];
static u32 g_rf_lo[8], g_rf_hi[8];
static int g_nrf;

static RegFile *rf_of(u32 phys)
{
    for (int i = 0; i < g_nrf; i++)
        if (phys >= g_rf_lo[i] && phys < g_rf_hi[i]) return g_rf[i];
    return NULL;
}

static u32 rf_read(u32 phys, u32 size)
{
    RegFile *f = rf_of(phys);
    u32 o = (phys - f->lo) & 0xffffu, v = 0;
    if (!(f->seen[o >> 2] & 1u)) {
        f->seen[o >> 2] |= 1u;
        port_log("hw: read %s %08x (%u)\n", f->name, phys, size);
    }
    for (u32 i = 0; i < size; i++) v = (v << 8) | f->mem[(o + i) & 0xffffu];
    return v;
}

static void rf_write(u32 phys, u32 size, u32 value)
{
    RegFile *f = rf_of(phys);
    u32 o = (phys - f->lo) & 0xffffu;
    if (!(f->seen[o >> 2] & 2u)) {
        f->seen[o >> 2] |= 2u;
        port_log("hw: write %s %08x (%u) = %x\n", f->name, phys, size, value);
    }
    for (u32 i = 0; i < size; i++) f->mem[(o + i) & 0xffffu] = (u8)(value >> (8u * (size - 1u - i)));
}

void sat_map_regs(u32 lo, u32 hi, const char *name)
{
    RegFile *f = (RegFile *)calloc(1, sizeof *f);
    if (!f || g_nrf >= 8) return;
    f->lo = lo & ~0xffffu;
    f->name = name;
    g_rf[g_nrf] = f;
    g_rf_lo[g_nrf] = lo;
    g_rf_hi[g_nrf] = hi;
    g_nrf++;
    sat_map(lo, hi, name, rf_read, rf_write);
}
