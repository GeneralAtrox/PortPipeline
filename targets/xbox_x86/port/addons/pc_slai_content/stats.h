/* BUY/SELL MODULE: the retail scroller converts CP932 into its own 512
 * glyph buffer at be287. Prefix the original help at selection time. */
#include <math.h>

static u32 pc_scratch;
static float pc_float(u32 address)
{
    float value;
    memcpy(&value, xbp_ram(address, 4), 4);
    return value;
}

/* Integration's weapon_reach.cpp, in 60 Hz record units. */
static double pc_range(u32 record, u32 stats)
{
    double start = pc_float(stats + 16), top = pc_float(stats + 20);
    double life = pc_float(stats + 12), acceleration = pc_float(stats + 24);
    if (rd8(record + 28) == 6) return 15;
    if (rd8(record + 28) == 5) return top;
    if (record >= 0x1be9a8 && rd8(record + 29) == 1) {
        double angle = pc_float(stats + 4);
        double reach = sin(angle) < 0 ? 10 : fabs(sin(2 * angle) * start * start * 900 / 24.5);
        return reach + pc_float(stats + 44) + 5;
    }
    if (!acceleration) return start * life;
    double rise = fmin(life, (top - start) / acceleration);
    return 0.5 * acceleration * rise * rise + start * rise + (life - rise) * top;
}

static void pc_stats_prepare(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr;
    (void)ctx;
    u32 site = rd32(cpu->esp);
    if (site != 0x24b7b && site != 0x24eb1) return;
    u32 kind = rd32(cpu->esi + 0x30), id = rd32(cpu->ebp - 4);
    if (!((kind == 2 && id < 76) || (kind == 3 && id < 69))) return;
    u32 record = (kind == 2 ? 0x1bae48u : 0x1be9a8u) + 200 * id;
    u32 level = rd32(cpu->ebp - (site == 0x24b7b ? 24u : 20u));
    XbCpu saved = *cpu;
    u32 args[] = {pc_scratch, record, level};
    xbp_guest_call(cpu, 0x92a07, 3, args);
    *cpu = saved;
    double interval = pc_float(pc_scratch + 8);
    double spread = rd32(pc_scratch + 36) > 1 ? rd8(record + 56) : 0;
    double homing = pc_float(pc_scratch + 32) * 60.0 / pc_float(0x19f900);
    char rate[32], message[160];
    if (interval > 0 && rd8(record + 28) != 5)
        sprintf_s(rate, sizeof rate, "%.1f/s", 60 / interval);
    else strcpy_s(rate, sizeof rate, "held");
    int len = sprintf_s(message, sizeof message, "Rate %s  Range %.0f  Spread %.0f  Homing %.1f/s   ",
                        rate, pc_range(record, pc_scratch), spread, homing);
    if (len <= 0) return;
    wchar_t wide[160];
    for (int i = 0; i < len; ++i)
        wide[i] = message[i] == ' ' ? 0x3000 : (wchar_t)(0xfee0 + message[i]);
    u32 out = pc_scratch + 128;
    char *text = (char *)xbp_ram(out, 1024);
    int n = WideCharToMultiByte(932, 0, wide, len, text, 1022, NULL, NULL);
    if (n <= 0) return;
    const char *original = (const char *)xbp_ram(rd32(cpu->esp + 20), 1024);
    if (!original) return;
    size_t bytes = strnlen(original, 1022u - (unsigned)n);
    memcpy(text + n, original, bytes);
    text[n + bytes] = 0;
    wr32(cpu->esp + 20, out);
    port_log("pc_shop_stats: %s\n", message);
}

static int pc_stats_start(void)
{
    pc_scratch = xbp_alloc(1152, 4096, 0x10000, XBP_KRES, 1);
    if (pc_scratch == 0xffffffffu) return 0;
    if (pc_bind(0xbe287, pc_stats_prepare, NULL, NULL)) return 1;
    xbp_free(pc_scratch);
    return 0;
}

static const PortAddon pc_shop_stats = {
    "pc_shop_stats", "Extra shop stats", "Show rate, range, spread and homing in module shop help", "Game",
    1, 0, NULL, pc_stats_start, NULL, NULL
};
