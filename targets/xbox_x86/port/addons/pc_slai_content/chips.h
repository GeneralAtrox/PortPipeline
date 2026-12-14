/* Retail 1efdf has two adjacent arrays of nine words and 26de3 indexes
 * 96 help objects directly. Keep saved IDs, help and part lookup in range. */
enum {
    PC_CHIP_SIZE = 124, PC_ROW = 308, PC_SHOP = 0x250230,
    PC_CHIPS = 0x1b7fc8, PC_HELP = 0x1dccf0, PC_CONFIG = 0x96cf28
};

typedef struct PcPack {
    const char *file, *sha;
    u32 first, count, offers, memory;
} PcPack;

static PcPack pc_custom = {
    "custom.chips", "32039da808076cdaf7fd5e4370b0ce045db2e3c745baea5c5245a916397ae399", 0, 10, 24, 0
};
static PcPack pc_slai = {
    "slai.chips", "c870ed9b01fa9b41d11303427ea398f6c106d1fd27fe37bb7ad55427f47f99b3", 11, 48, 7000, 0
};

static int pc_path(char path[MAX_PATH], const PcPack *pack)
{
    int n = snprintf(path, MAX_PATH, "%s\\mods\\slai\\%s", host_data_folder(), pack->file);
    return n > 0 && n < MAX_PATH;
}

static int pc_present(const PcPack *pack)
{
    char path[MAX_PATH];
    return pc_path(path, pack) && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static int pc_custom_available(void) { return pc_present(&pc_custom); }
static int pc_slai_available(void) { return pc_present(&pc_slai) || arena_available(); }

static void pc_fail(const char *why)
{
    port_log("STOP pc_addons: %s\n", why);
    port_exit("pc_addons", 3);
}

/* Only known converter outputs. Validate before committing guest RAM or
 * writing a pointer. Guest strings are retained across rewind and reload. */
static void pc_install(PcPack *pack)
{
    u32 size = pack->count * PC_ROW + pack->offers;
    u8 bytes[48 * PC_ROW + 7000], template[PC_CHIP_SIZE];
    FILE *f = NULL;
    char path[MAX_PATH];
    if (!pc_path(path, pack) || fopen_s(&f, path, "rb")) {
        pc_fail(pack->file);
        return;
    }
    int ok = fread(bytes, 1, size, f) == size && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok || !arena_hash(bytes, size, pack->sha)) {
        pc_fail(pack->file);
        return;
    }
    u32 base = xbp_alloc(size, 4096, 0x10000, XBP_KRES, 1);
    if (base == 0xffffffffu) {
        pc_fail("no space for CHIPs");
        return;
    }
    memcpy(xbp_ram(base, size), bytes, size);
    memcpy(template, xbp_ram(PC_CHIPS + 31 * PC_CHIP_SIZE, PC_CHIP_SIZE), PC_CHIP_SIZE);
    for (u32 i = 0; i < pack->count; ++i) {
        u32 id = pack->first + i;
        u32 row = base + i * PC_ROW;
        u8 *dest = xbp_ram(PC_CHIPS + id * PC_CHIP_SIZE, PC_CHIP_SIZE);
        memcpy(dest, bytes + i * PC_ROW, PC_CHIP_SIZE);
        memcpy(dest + 4, template + 4, 4);
        memcpy(dest + 52, template + 52, 8);
        wr32(PC_CHIPS + id * PC_CHIP_SIZE, row + PC_CHIP_SIZE);
        wr32(PC_HELP + id * 4, row + PC_CHIP_SIZE + 24);
    }
    pack->memory = base;
    port_log("pc_chips: %s, %u families, %s\n", pack->file, pack->count, pack->sha);
}

static void pc_shop(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)cpu;
    (void)addr;
    (void)ctx;
    u32 day = (rd32(rd32(PC_CONFIG) + 0x9cc) >> 20) & 1023u;
    u32 lineup = rd32(0x249fa8 + 60 * (day % 60) + 24);
    if (lineup >= 24) return;
    u32 table = PC_SHOP + 72 * lineup;
    if (pc_slai.memory) {
        /* Cycle seven cities on the 100-day PS2 schedule. Rotate which
         * offers fit the Xbox shop on repeat visits. */
        u32 list = pc_slai.memory + pc_slai.count * PC_ROW + 10 * ((day % 100) * 7 + day % 7);
        for (u32 i = 0; i < (pc_custom.memory ? 8u : 9u); ++i) {
            wr32(table + i * 8, rd8(list + (i + day / 7) % 10));
            wr32(table + i * 8 + 4, 0);
        }
    }
    if (pc_custom.memory) {
        wr32(table + 64, rd8(pc_custom.memory + pc_custom.count * PC_ROW + lineup));
        wr32(table + 68, 0);
    }
    port_log("pc_chips: day %u, lineup %u, last offer %u\n", day, lineup, rd32(table + 64));
}
