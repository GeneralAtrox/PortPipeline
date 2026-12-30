/* Save states: the file (save_state.h). The kit writes and applies its own blocks through its provider; this file
 * never knows a device. The game's own save is never in a state. The slots, the menu and the keys: save_state_slots.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#pragma comment(lib, "cabinet.lib")
#include "play_hitch.h"
#include "save_state.h"
#pragma comment(lib, "bcrypt.lib")

enum { HDR = 280, TRAILER = 32, TAG = 8 };
static const char k_magic[8] = "PGSTATE";

struct SaveStateOut {
    u8 *p;
    u32 n, cap, blocks, open_at; /* open_at: the open block's length field + 4, or 0 */
    int failed;
};
typedef struct {
    char tag[TAG + 1];
    u32 version, len;
    const u8 *p;
} Block;
struct SaveStateIn {
    u8 *data;
    u32 size, n, packed;
    int disk;
    Block *b;
    char note[192]; /* loads, but made by another build of this game */
};

static const SaveStateProvider *g_p;

void save_state_provider(const SaveStateProvider *p) { g_p = p; }
int save_state_has_provider(void) { return g_p != NULL; }

/* ---- writing ---- */
static int grow(SaveStateOut *o, u32 more)
{
    if (o->failed) return 0;
    if (o->n + more > o->cap) {
        u32 cap = o->cap ? o->cap : 1u << 20;
        while (cap < o->n + more) cap *= 2;
        u8 *p = (u8 *)realloc(o->p, cap);
        if (!p) return o->failed = 1, 0;
        o->p = p, o->cap = cap;
    }
    return 1;
}
static int raw(SaveStateOut *o, const void *data, u32 len)
{
    if (!grow(o, len)) return 0;
    if (len) memcpy(o->p + o->n, data, len);
    o->n += len;
    return 1;
}
static void put32_at(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }
static u32 get32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static int raw32(SaveStateOut *o, u32 v)
{
    u8 b[4];
    put32_at(b, v);
    return raw(o, b, 4);
}
static int text(SaveStateOut *o, const char *s, u32 width) /* a fixed field, cut to width - 1, zero-filled */
{
    char f[128] = {0};
    if (s) strncpy_s(f, sizeof f, s, width - 1);
    return raw(o, f, width);
}

int save_state_begin(SaveStateOut *o, const char *tag, u32 version)
{
    char t[TAG] = {0};
    if (o->open_at) save_state_end(o);
    memcpy(t, tag, strlen(tag) < TAG ? strlen(tag) : TAG);
    if (!raw(o, t, TAG) || !raw32(o, version) || !raw32(o, 0)) return 0;
    o->open_at = o->n;
    return 1;
}
int save_state_put(SaveStateOut *o, const void *data, u32 len) { return o->open_at ? raw(o, data, len) : 0; }
u8 *save_state_space(SaveStateOut *o, u32 len)
{
    if (!o->open_at || !grow(o, len)) return NULL;
    o->n += len;
    return o->p + o->n - len;
}
int save_state_end(SaveStateOut *o)
{
    static const u8 zero[4] = {0};
    if (!o->open_at || o->failed) return 0;
    put32_at(o->p + o->open_at - 4, o->n - o->open_at);
    o->open_at = 0, o->blocks++;
    return raw(o, zero, (4 - (o->n & 3)) & 3);
}
int save_state_block(SaveStateOut *o, const char *tag, u32 version, const void *data, u32 len)
{
    return save_state_begin(o, tag, version) && save_state_put(o, data, len) && save_state_end(o);
}

static int sha256(const u8 *data, u32 size, u8 out[32])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    int ok = 0;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return 0;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0))) {
        ok = BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)data, size, 0)) && BCRYPT_SUCCESS(BCryptFinishHash(h, out, 32, 0));
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static const char *identity(void) { return g_p && g_p->identity ? g_p->identity() : ""; }

/* The build's mark: the executable's link stamp, image size and checksum (a rebuild changes it), never 0 */
u32 save_state_this_build(void)
{
    static u32 mark;
    if (!mark) {
        const u8 *base = (const u8 *)GetModuleHandleA(NULL);
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
        u32 w[3] = {nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, nt->OptionalHeader.CheckSum}, h = 2166136261u;
        for (unsigned i = 0; i < sizeof w; i++) h = (h ^ ((const u8 *)w)[i]) * 16777619u;
        mark = h ? h : 1u;
    }
    return mark;
}

static int write_state(int slot, SaveStateStage *stage, int disk)
{
    SaveStateOut o = {stage->data, 0, stage->capacity};
    u8 hash[32];
    stage->size = 0;
    if (!g_p || !g_p->save) return 0;
    raw(&o, k_magic, 8), raw32(&o, SAVE_STATE_FORMAT), raw32(&o, HDR);
    text(&o, port_console.id, 16), text(&o, port_console.game, 64), text(&o, port_console.version, 64);
    text(&o, identity(), 96);
    raw32(&o, (u32)slot), raw32(&o, port_vblank_count());
    u64 now = (u64)time(NULL);
    raw32(&o, (u32)now), raw32(&o, (u32)(now >> 32)), raw32(&o, 0), raw32(&o, save_state_this_build());
    int ok = g_p->save(&o) && !o.failed && (!o.open_at || save_state_end(&o)) && o.n >= HDR;
    if (ok) {
        put32_at(o.p + HDR - 8, o.blocks);
        if (disk) ok = sha256(o.p, o.n, hash) && raw(&o, hash, 32);
    }
    stage->data = o.p, stage->capacity = o.cap;
    if (ok) stage->size = o.n;
    return ok;
}

static int encode(int slot, u8 **data, u32 *size, int disk)
{
    SaveStateStage stage = {0};
    int ok = write_state(slot, &stage, disk);
    if (!ok) free(stage.data);
    *data = ok ? stage.data : NULL, *size = stage.size;
    return ok;
}

int save_state_encode(int slot, u8 **data, u32 *size)
{
    u64 began = hitch_begin();
    int ok = encode(slot, data, size, 1);
    hitch_end(HT_STATE_IO, began);
    return ok;
}

/* ---- reading: whole, checked, before anything is applied ---- */
static int same_field(const u8 *f, const char *want, u32 width)
{
    char w[128] = {0};
    if (want) strncpy_s(w, sizeof w, want, width - 1);
    return memcmp(f, w, width) == 0;
}

/* The header alone (a slot's label reads only this): NULL if it may load, else why not. A load checks the file whole. */
const char *save_state_header_why(const u8 *data, u32 size)
{
    if (size < HDR) return "too short to be a state";
    if (memcmp(data, k_magic, 8)) return "not a save state";
    if (get32(data + 8) != SAVE_STATE_FORMAT || get32(data + 12) != HDR) return "made by another version of the state format";
    if (!same_field(data + 16, port_console.id, 16) || !same_field(data + 32, port_console.game, 64)) return "made by another game";
    if (!same_field(data + 160, identity(), 96)) return SAVE_STATE_OTHER_BUILD;
    return NULL;
}

/* why, in the player's words (the on-screen notice) */
const char *save_state_why_plain(const char *why)
{
    if (!why) return "it could not be read";
    if (!strcmp(why, SAVE_STATE_OTHER_BUILD) || strstr(why, "state format")) return "it was saved by another build of the game; save to it again";
    if (strstr(why, "damaged") || strstr(why, "too short") || strstr(why, "not a save")) return "its file is damaged";
    if (strstr(why, "another game")) return "it holds another game";
    return why;
}

static SaveStateIn *blocks(const u8 *data, u32 size, u8 *owned, const char **why)
{
    u32 want = get32(data + HDR - 8), n = 0, at = HDR, end = size;
    if (want > 4096) return free(owned), *why = "damaged (block count)", NULL;
    SaveStateIn *in = (SaveStateIn *)calloc(1, sizeof *in);
    if (in) in->data = owned ? owned : (u8 *)malloc(size);
    else free(owned);
    if (!in || !in->data || (in->b = (Block *)calloc(want ? want : 1, sizeof(Block))) == NULL) {
        save_state_free(in);
        return *why = "out of memory", NULL;
    }
    if (!owned) memcpy(in->data, data, size);
    in->size = size;
    while (at < end) {
        if (n == want || end - at < TAG + 8) break;
        Block *b = &in->b[n];
        memcpy(b->tag, in->data + at, TAG), b->tag[TAG] = 0;
        b->version = get32(in->data + at + TAG), b->len = get32(in->data + at + TAG + 4);
        at += TAG + 8;
        if (b->len > end - at) break;
        b->p = in->data + at;
        at += b->len + ((4 - (b->len & 3)) & 3);
        n++;
    }
    if (n != want || at != end) {
        save_state_free(in);
        return *why = "damaged (its blocks do not fit the file)", NULL;
    }
    in->n = n;
    { /* another build of this game: loads (its translated code and device layout are this one's), noted */
        u32 mark = get32(data + HDR - 4);
        char was[65] = {0};
        memcpy(was, data + 96, 64);
        if (!same_field(data + 96, port_console.version, 64))
            snprintf(in->note, sizeof in->note, "made by another build of this game (\"%.60s\"); its translated code is this one's, so it loads", was);
        else if (mark && mark != save_state_this_build())
            snprintf(in->note, sizeof in->note, "made by another build of this game (build %08x, this one %08x); its translated code is this one's, so it loads",
                     mark, save_state_this_build());
    }
    return in;
}

/* Private snapshots stay in-process. Transfer ownership of the provider's
 * buffer to the block index. Disk loads always take the checked path below. */
SaveStateIn *save_state_snapshot(size_t *bytes)
{
    u8 *data;
    u32 size;
    const char *why;
    if (!encode(0, &data, &size, 0)) return NULL;
    /* The writer doubles its capacity. Do not keep that slack for a minute. */
    u8 *exact = realloc(data, size);
    if (!exact) { free(data); return NULL; }
    SaveStateIn *in = blocks(exact, size, exact, &why);
    if (in) *bytes = sizeof *in + size + (in->n ? in->n : 1) * sizeof(Block);
    return in;
}

/* Only gameplay history trades CPU time for space. Rollback, manual
 * saves and disk formats retain random access to their block index. */
int save_state_rewind_capture(SaveStateStage *stage)
{
    /* Avoid copying the first multi-MiB snapshot through every growth step. */
    if (!stage->data) {
        stage->data = malloc(8u << 20);
        if (!stage->data) return 0;
        stage->capacity = 8u << 20;
    }
    u64 began = hitch_begin();
    int ok = write_state(0, stage, 0);
    hitch_end(HT_STATE_IO, began);
    return ok;
}

SaveStateIn *save_state_rewind_pack(const SaveStateStage *stage, size_t *bytes)
{
    COMPRESSOR_HANDLE codec;
    u32 size = stage->size;
    if (size < HDR) return NULL;
    if (size >= 4096 && CreateCompressor(COMPRESS_ALGORITHM_XPRESS, NULL, &codec)) {
        SIZE_T n = 0;
        u8 *out = malloc(size);
        int ok = out && Compress(codec, stage->data, size, out, size, &n) && n < size;
        CloseCompressor(codec);
        if (ok) {
            u8 *exact = realloc(out, n);
            if (exact) {
                SaveStateIn *in = calloc(1, sizeof *in);
                if (!in) { free(exact); return NULL; }
                in->size = size, in->packed = (u32)n, in->data = exact;
                *bytes = sizeof *in + n;
                return in;
            }
        }
        free(out);
    }
    /* Incompressible: copy only the used bytes. The writer stays reusable. */
    const char *why;
    SaveStateIn *in = blocks(stage->data, size, NULL, &why);
    if (in) *bytes = sizeof *in + size + (in->n ? in->n : 1) * sizeof(Block);
    return in;
}

SaveStateIn *save_state_rewind_snapshot(size_t *bytes)
{
    SaveStateStage stage = {0};
    SaveStateIn *in = save_state_rewind_capture(&stage) ? save_state_rewind_pack(&stage, bytes) : NULL;
    free(stage.data);
    return in;
}

SaveStateIn *save_state_decode(const u8 *data, u32 size, const char **why)
{
    u8 hash[32];
    const char *dummy, *head;
    if (!why) why = &dummy;
    if (size < HDR + TRAILER) return *why = "too short to be a state", NULL;
    if (!sha256(data, size - TRAILER, hash) || memcmp(hash, data + size - TRAILER, 32)) return *why = "damaged (its hash differs)", NULL;
    if ((head = save_state_header_why(data, size)) != NULL) return *why = head, NULL;
    SaveStateIn *in = blocks(data, size - TRAILER, NULL, why);
    if (in) in->disk = 1;
    return in;
}

void save_state_free(SaveStateIn *in)
{
    if (!in) return;
    free(in->data), free(in->b), free(in);
}

const u8 *save_state_find(const SaveStateIn *in, const char *tag, u32 version, u32 *len)
{
    for (u32 i = 0; in && i < in->n; i++)
        if (!strncmp(in->b[i].tag, tag, TAG) && in->b[i].version == version) {
            if (len) *len = in->b[i].len;
            return in->b[i].p;
        }
    if (len) *len = 0;
    return NULL;
}

/* The provider owns port_vblank_count(). Xbox and GC reconstruct to the
 * header blank by replaying their tape, DC replays from boot, and Saturn
 * and N64 deserialize their clocks. Never advance a replay's clock here.
 * Keep the QA frame history and fixed-clock phase on the same timeline.
 * The standalone codec harness links neither the presenter nor clock.c. */
void frame_diag_truncate(u32 vb);
void state_no_history(u32 vb) { (void)vb; }
void state_no_clock(u64 t) { (void)t; }
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_frame_diag_truncate=_state_no_history")
#pragma comment(linker, "/alternatename:_host_virt_restore=_state_no_clock")
#else
#pragma comment(linker, "/alternatename:frame_diag_truncate=state_no_history")
#pragma comment(linker, "/alternatename:host_virt_restore=state_no_clock")
#endif

static int apply_disk(const SaveStateIn *in)
{
    u32 vb = save_state_vblank(in);
    if (!g_p->load(in)) return 0;
    for (int i = 1; i < __argc; ++i) {
        if (strcmp(__argv[i], "--state-keep-vblank")) continue;
        frame_diag_truncate(vb);
        if (!(port_console.flags & PORT_CONSOLE_STATE_REPLAY) && port_sim_hz() &&
            port_vblank_count() == vb)
            host_virt_restore((u64)vb * VIRT_HZ / port_sim_hz());
        break;
    }
    return 1;
}

int save_state_apply(const SaveStateIn *in)
{
    if (!g_p || !g_p->load || !in) return 0;
    if (in->disk) return apply_disk(in);
    if (!in->packed) return g_p->load(in);
    DECOMPRESSOR_HANDLE codec;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS, NULL, &codec)) return 0;
    SIZE_T n;
    u8 *data = malloc(in->size);
    int ok = data && Decompress(codec, in->data, in->packed, data, in->size, &n) && n == in->size;
    CloseDecompressor(codec);
    if (!ok) { free(data); return 0; }
    const char *why;
    SaveStateIn *expanded = blocks(data, in->size, data, &why);
    ok = expanded && g_p->load(expanded);
    save_state_free(expanded);
    return ok;
}
u32 save_state_vblank(const SaveStateIn *in) { return get32(in->data + HDR - 20); }
const char *save_state_note(const SaveStateIn *in) { return in && in->note[0] ? in->note : NULL; }
