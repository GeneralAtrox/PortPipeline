/* GEAE8P 8027383c. B2 dataGetSample (296 bytes, MWCC 2.4.2).
 * Keep the guest search, its comparator, and all three observable globals. */
#include "gc_port.h"

#define SAMPLE_DIRS 0x80333430u
#define SAMPLE_COUNT 0x80347d12u
#define SEARCH_KEY 0x80338630u
#define FOUND_SAMPLE 0x80347cf0u
#define FOUND_HEADER 0x80347cecu

void gc_b2_data_get_sample(const TcArgs *a, GcRet *o)
{
    u32 info = a->r[1];
    wr16(SEARCH_KEY, (u16)a->r[0]);
    for (u32 bank = 0; bank < rd16(SAMPLE_COUNT); bank++) {
        u32 dir = SAMPLE_DIRS + 12 * bank;
        TcArgs search = {{SEARCH_KEY, rd32(dir), rd16(dir + 8), 32, 0x8027382cu}, {0}, {0}, {0}};
        u32 rec = gc_call_sp(gc_sp - 32, 0x80283374u, &search);
        wr32(FOUND_SAMPLE, rec);
        if (!rec || rd16(rec + 2) == 0xffffu) continue;

        wr32(FOUND_HEADER, rec + 12);
        wr32(info, rd32(rec + 12));
        wr32(info + 4, rd32(rec + 8));
        wr32(info + 12, 0);
        wr32(info + 20, rd32(rec + 20));
        wr32(info + 16, rd32(rec + 16) & 0xffffffu);
        wr32(info + 24, rd32(rec + 24));
        wr8(info + 28, (u8)(rd32(rec + 16) >> 24));
        u32 offset = rd32(rec + 28);
        if (offset) wr32(info + 8, rd32(dir) + offset);
        o->r3 = 0;
        o->kind = 1;
        return;
    }
    o->r3 = ~0u;
    o->kind = 1;
}

#ifdef GC_B2_PCM
/* Optional GEAE8P SOALHRA1 samples. The DSP still advances retail ADPCM history. */
#include <stdlib.h>
#include <string.h>
#include "gc.h"
#include "gc_hook.h"
#include "host.h"

typedef struct Instrument {
    char bank[13];
    u16 id, level;
    u32 count;
    const u8 *raw;
    s16 *pcm;
} Instrument;

typedef struct Voice {
    u32 base, end, bank, dir, rec;
    Instrument *instrument;
} Voice;

static Voice voices[256];
static u32 next_voice, instruments;
static Instrument *table;
static u8 *pack_data;
static int attempted;

void gc_b2_pcm_reset(void)
{
    memset(voices, 0, sizeof voices);
    next_voice = 0;
}

static void release_pack(void)
{
    for (u32 i = 0; i < instruments; ++i) free(table[i].pcm);
    free(table);
    free(pack_data);
    table = NULL;
    pack_data = NULL;
    instruments = 0;
    gc_b2_pcm_reset();
}

static u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 le32(const u8 *p) { return le16(p) | (u32)le16(p + 2) << 16; }

static int compare_key(const void *left, const void *right)
{
    const Instrument *a = left, *b = right;
    int cmp = strcmp(a->bank, b->bank);
    return cmp ? cmp : (int)a->id - (int)b->id;
}

static int read_pack(FILE *f)
{
    if (fseek(f, 0, SEEK_END)) return 0;
    long bytes = ftell(f);
    if (bytes < 28 || bytes % 2 || fseek(f, 0, SEEK_SET)) return 0;
    size_t size = (size_t)bytes;
    pack_data = malloc(size);
    const u8 *p = pack_data;
    if (!p || fread(pack_data, 1, size, f) != size || memcmp(p, "SOALHRA1", 8) || le32(p + 8) != 1) return 0;
    u32 n = le32(p + 16), samples = le32(p + 20);
    if (!n || n > le32(p + 12) || n > (size - 28) / 20) return 0;
    size_t offsets = 28 + (size_t)n * 20;
    if (samples > (size - offsets) / 8) return 0;
    size_t pcm = offsets + (size_t)samples * 8, words = (size - pcm) / 2;
    table = calloc(n, sizeof *table);
    if (!table) return 0;
    for (u32 i = 0; i < n; ++i) {
        Instrument *s = &table[i];
        const u8 *row = p + 28 + 20 * i;
        u32 index = le16(row + 14);
        s->id = le16(row + 12);
        s->level = le16(row + 16);
        if (!row[0] || index >= samples || !s->level) return 0;
        memcpy(s->bank, row, 12);
        row = p + offsets + 8 * index;
        u32 first = le32(row);
        s->count = le32(row + 4);
        if (!s->count || first > words || s->count > words - first) return 0;
        s->raw = p + pcm + 2 * first;
    }
    qsort(table, n, sizeof *table, compare_key);
    for (u32 i = 1; i < n; ++i)
        if (!compare_key(table + i - 1, table + i)) return 0;
    instruments = n;
    return 1;
}

static void load_pack(void)
{
    char path[1024];
    attempted = 1;
    int n = snprintf(path, sizeof path, "%s/game-addons/high-res-audio/samples.bin", host_data_folder());
    if (n <= 0 || n >= (int)sizeof path) return;
    FILE *f = port_fopen(path, "rb");
    if (!f) return;
    if (!read_pack(f) || atexit(release_pack)) release_pack();
    fclose(f);
}

static Instrument *lookup(u32 bank, u16 id, u32 length)
{
    Instrument key = {0};
    key.id = id;
    u32 n = 0;
    for (u32 k = 0; k < 32; ++k) {
        u8 c = rd8(bank + 20 + k);
        if (!c || c == '.') break;
        if (c == '/' || c == '\\') { n = 0; continue; }
        if (n == 12) return NULL;
        key.bank[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    key.bank[n] = 0;
    Instrument *s = bsearch(&key, table, instruments, sizeof *table, compare_key);
    if (!s || length != s->count + 1) return NULL;
    if (s->pcm) return s;
    s->pcm = malloc(s->count * sizeof(s16));
    if (!s->pcm) return NULL;
    for (u32 i = 0; i < s->count; ++i) {
        s64 v = (s64)(s16)le16(s->raw + 2 * i) * s->level;
        v = (v + (v < 0 ? -5000 : 5000)) / 10000;
        s->pcm[i] = (s16)(v < -32767 ? -32767 : v > 32767 ? 32767 : v);
    }
    return s;
}

static u32 directory(u32 bank)
{
    u32 info = rd32(bank);
    if (!info || !gc_ram_read(info, 6) || (s32)rd32(bank + 16) < 0) return 0;
    return info + 4u * rd16(info + 4);
}

void gc_b2_pcm_data_get_sample(const TcArgs *a, GcRet *o)
{
    gc_b2_data_get_sample(a, o);
    if (o->r3) return;
    if (!attempted) load_pack();
    if (!instruments) return;
    u32 info = a->r[1], rec = rd32(FOUND_SAMPLE), base = rd32(info + 4);
    u32 length = rd32(info + 16), loop = rd32(info + 20), span = rd32(info + 24);
    if (base >= GC_ARAM_SIZE) return;
    Voice *cached = NULL;
    for (u32 i = 0; i < 256; i++) {
        if (voices[i].instrument && voices[i].base == 2 * base) {
            cached = &voices[i];
            cached->instrument = NULL;
            break;
        }
    }
    if (!length || rd8(info + 28) ||
        (span && (loop >= length || span > length - loop))) return;
    for (u32 i = 0; i < 11; i++) {
        u32 bank = 0x80315120u + 60 * i, dir = directory(bank);
        if (!dir || rec < dir || (rec - dir) % 32) continue;
        for (u32 j = 0; j < rd16(SAMPLE_COUNT) && j < 128; j++) {
            u32 entry = SAMPLE_DIRS + 12 * j;
            if (rd32(entry) != dir || (rec - dir) / 32 >= rd16(entry + 8)) continue;
            Instrument *s = lookup(bank, (u16)a->r[0], length);
            if (!s) return;
            u32 last = span ? loop + span - 1 : length;
            u32 end = 2 * base + last / 14 * 16 + 2 + last % 14;
            if (!cached) cached = &voices[next_voice++ % 256];
            *cached = (Voice){2 * base, end, bank, dir, rec, s};
            return;
        }
    }
}

int gc_b2_pcm_sample(u32 cur, u32 end, GcPcmOverride *out)
{
    if (!instruments) return 0;
    for (u32 i = 0; i < 256; ++i) {
        const Voice *v = &voices[i];
        if (!v->instrument || v->end != end || cur < v->base || cur > end) continue;
        if (directory(v->bank) != v->dir || rd32(v->rec + 8) != v->base / 2 ||
            rd16(v->rec) != v->instrument->id || rd16(v->rec + 2) == 0xffff) continue;
        *out = (GcPcmOverride){v->instrument->pcm, v->base, v->instrument->count};
        return 1;
    }
    return 0;
}
#endif
