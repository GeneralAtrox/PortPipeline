/* Standalone Windows Slot A verification. Link with gc_card.c, gc_exi.c and path_utf8.c. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "gc.h"
#include "base.h"

#define SECTOR 0x2000u
#define HEADER 0x40u
#define BLOCKS 3u
enum { csr = 0x6800, mar = csr + 4, length = csr + 8, control = csr + 12, data = csr + 16 };

static u32 s_regs[15];
static u8 s_ram[BLOCKS * SECTOR];
static u8 s_image[GC_CARD_SIZE];
static u8 s_seed[GC_CARD_SIZE];
static u8 s_gci[HEADER + BLOCKS * SECTOR];
static const u8 s_disc[6] = {'T', 'E', 'S', 'T', 'X', 'Y'};
static const char *s_save_dir;
static int s_reads, s_writes, s_saved;
static char s_message[256];

u32 gc_reg(u32 addr, int size) { assert(size == 4); return s_regs[(addr - csr) / 4]; }
void gc_reg_set(u32 addr, u32 value, int size) { assert(size == 4); s_regs[(addr - csr) / 4] = value; }
u8 *gc_ram(u32 addr, u32 count) { return addr == 0 && count <= sizeof s_ram ? s_ram : NULL; }
const u8 *gc_ram_read(u32 addr, u32 count) { return gc_ram(addr, count); }
void gc_mem_dma(u32 addr, u32 count, const char *source) { (void)addr; (void)count; (void)source; }
void gc_irq_level(u32 cause, int on) { assert(cause == GC_PI_EXI); (void)on; }
void gc_irq_raise_later(u32 cause) { gc_irq_level(cause, 1); }
const u8 *gc_disc_header(void) { return s_disc; }
void gc_rewind_barrier(void) {}
const char *mod_profile(void) { return NULL; }
static u32 s_note;
const char *host_arg(const char *name)
{
    if (!strcmp(name, "--card")) return NULL;
    assert(!strcmp(name, "--save-dir"));
    return s_save_dir;
}
void host_set_save_dir(const char *dir) { assert(dir == s_save_dir); }
void port_log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(s_message, sizeof s_message, fmt, args);
    va_end(args);
}

int host_save_read(const char *name, void *buf, u32 size)
{
    if (!strcmp(name, "test.json") && size == sizeof s_note) {
        memcpy(buf, &s_note, size);
        return 1;
    }
    assert(!strcmp(name, "MemoryCardA.raw") && size == sizeof s_seed);
    s_reads++;
    if (s_saved) memcpy(buf, s_seed, size);
    return s_saved;
}

int host_save_write(const char *name, const void *buf, u32 size)
{
    if (!strcmp(name, "test.json") && size == sizeof s_note) {
        memcpy(&s_note, buf, size);
        return 1;
    }
    assert(!strcmp(name, "MemoryCardA.raw") && size == sizeof s_seed);
    memcpy(s_seed, buf, size);
    s_writes++;
    return 1;
}

static u32 word(const u8 *p) { return (u32)p[0] << 8 | p[1]; }

static void check_sum(const u8 *body, u32 size, const u8 *output)
{
    u32 sum = 0;
    for (u32 i = 0; i < size; i += 2) sum += word(body + i);
    const u32 expect = (sum & 0xffffu) % 0xffffu;
    if (word(output) != expect)
        fprintf(stderr, "checksum at 0x%zx: expected %04x, got %04x\n",
                (size_t)(output - s_image), expect, word(output));
    assert(word(output) == expect);
    assert(word(output + 2) == ((0xffffu * (size / 2u) - sum) & 0xffffu) % 0xffffu);
}

static void write_file(const char *path, const void *ptr, size_t size)
{
    FILE *fp;
    assert(fopen_s(&fp, path, "wb") == 0);
    assert(fwrite(ptr, 1, size, fp) == size);
    assert(fclose(fp) == 0);
}

static void send(u32 value, u32 bytes)
{
    gc_reg_set(data, value, 4);
    assert(gc_exi_write(control, ((bytes - 1u) << 4) | 5u, 4));
}

static void read_dma(u32 command, u32 count)
{
    assert(gc_exi_write(csr, 0x80u, 4));
    send(command, 4);
    send(0, 1);
    gc_reg_set(mar, 0, 4);
    gc_reg_set(length, count, 4);
    assert(gc_exi_write(control, 3u, 4));
    assert(gc_exi_write(csr, 0u, 4));
}

static void check_sram(const u8 *flash_id)
{
    u8 reply[13], sum = 0;
    /* IPL SRAM read command at OSSramEx.flashID[0]; its checksum is at 0x3a. */
    assert(gc_exi_write(csr, 0x100u, 4));
    send(0x20000600u, 4);
    for (u32 i = 0; i < 0x27u; i++) {
        assert(gc_exi_write(control, 1u, 4));
        if (i < 12u) {
            reply[i] = (u8)(gc_reg(data, 4) >> 24);
            sum = (u8)(sum + reply[i]);
        }
    }
    reply[12] = (u8)(gc_reg(data, 4) >> 24);
    assert(gc_exi_write(csr, 0u, 4));
    assert(!memcmp(reply, flash_id, 12));
    assert(reply[12] == (u8)~sum);
}

int main(void)
{
    const char *label;
    u8 flash_id[12], mounted_id[12];
    u32 note = 42;
    assert(!gc_card_sidecar("../test.json", &note, sizeof note, 1));
    assert(!gc_card_sidecar("MemoryCardA.raw", &note, sizeof note, 1));
    assert(gc_card_sidecar("test.json", &note, sizeof note, 1));
    note = 0;
    assert(gc_card_sidecar("test.json", &note, sizeof note, 0) && note == 42);
    assert(gc_card_open(s_image, flash_id, &label));
    assert(s_reads == 1 && !strcmp(label, "MemoryCardA.raw"));
    assert(word(s_image + 0x1fc) == 0x1dbdu && word(s_image + 3u * SECTOR + 6) == 59u);
    assert(gc_card_save(s_image) && s_writes == 1);
    s_saved = 1;
    s_seed[6u * SECTOR] = 0xb9;
    assert(gc_card_open(s_image, flash_id, &label) && s_image[6u * SECTOR] == 0xb9 && s_reads == 2);
    gc_card_option("");
    assert(!gc_card_sidecar("test.json", &note, sizeof note, 1));
    assert(!gc_card_open(s_image, mounted_id, &label));
    assert(!strcmp(s_message, "card: --card requires an image path\n"));
    gc_card_option("missing-card.raw");
    assert(!gc_card_open(s_image, mounted_id, &label));
    assert(!strcmp(s_message, "card: could not open missing-card.raw\n"));
    memcpy(s_gci, s_disc, sizeof s_disc);
    memcpy(s_gci + 8, "SLOT0", 6);
    s_gci[0x37] = 180;
    s_gci[0x39] = BLOCKS;
    memset(s_gci + HEADER, 0x77, BLOCKS * SECTOR);
    write_file("slot0.gci", s_gci, sizeof s_gci);
    gc_card_option("slot0.gci,slot0.gci");
    assert(!gc_card_open(s_image, mounted_id, &label));
    write_file("short.gci", s_gci, sizeof s_gci - 1);
    gc_card_option("short.gci");
    assert(!gc_card_open(s_image, mounted_id, &label));
    s_gci[12] = '1';
    memset(s_gci + HEADER, 0x33, BLOCKS * SECTOR);
    write_file("slot1.gci", s_gci, sizeof s_gci);
    gc_card_option("slot0.gci,slot1.gci");
    assert(gc_card_open(s_image, mounted_id, &label) && s_reads == 2);
    assert(!memcmp(flash_id, mounted_id, 12));
    assert(gc_card_save(s_image) && s_writes == 1);
    check_sum(s_image, 0x1fcu, s_image + 0x1fcu);
    for (u32 i = 0; i < 2u; i++) {
        const u8 *dir = s_image + (1u + i) * SECTOR;
        const u8 *bat = s_image + (3u + i) * SECTOR;
        assert(word(dir + 0x36) == 5u && word(dir + HEADER + 0x36) == 8u);
        assert(word(dir + 0x3a) == 0xffffu && word(dir + 0x1ffa) == i);
        check_sum(dir, 0x1ffcu, dir + 0x1ffcu);
        assert(word(bat + 4) == i && word(bat + 6) == 53u && word(bat + 8) == 10u);
        assert(word(bat + 10) == 6u && word(bat + 12) == 7u && word(bat + 14) == 0xffffu);
        assert(word(bat + 16) == 9u && word(bat + 18) == 10u && word(bat + 20) == 0xffffu);
        check_sum(bat + 4, SECTOR - 4u, bat);
    }
    s_image[0] = (u8)(s_image[0] + 1u);
    mounted_id[0] = (u8)(mounted_id[0] + 1u);
    s_image[0x1fc]++;
    s_image[0x1fe]--;
    check_sum(s_image, 0x1fcu, s_image + 0x1fcu);
    write_file("import.raw", s_image, sizeof s_image);
    gc_card_option("import.raw");
    s_save_dir = "test backing";
    assert(gc_card_sidecar("test.json", &note, sizeof note, 1));
    assert(gc_card_open(s_image, flash_id, &label) && !memcmp(flash_id, mounted_id, 12));
    assert(gc_card_save(s_image) && s_writes == 2);
    assert(gc_exi_mount_card());
    check_sram(flash_id);
    read_dma(0x52005000u, (u32)sizeof s_ram);
    for (u32 i = 0; i < sizeof s_ram; i++) assert(s_ram[i] == 0x77);
    read_dma(0x52008000u, (u32)sizeof s_ram);
    for (u32 i = 0; i < sizeof s_ram; i++) assert(s_ram[i] == 0x33);
    puts("PASS: default backing, empty card, missing RAW, invalid GCI, relocation, dual checksums, SRAM and DMA");
    return 0;
}
