/* Private to sat_call.c: which translation an address runs. Answers are kept: one row at an address is always the
 * answer; several (overlays) stay the answer until a page holding the words they were told apart by is written
 * (sat_wram.h's stamps). Nearest existing: sat_call_cpu.h - these were its first functions; the kept answers did not fit. */
#include <intrin.h>
#include "sat_wram.h"

int sat_fn_resident(const SatFn *f)
{
    return (!f->sig || sat_sig_ok(f->sig)) && (!f->guard || sat_resident(f->addr, f->guard[0], f->guard[1], f->guard[2], f->guard[3]));
}

/* --interp-range LO-HI[,LO-HI...] (hex, HI excluded; a bisecting aid, with --fallback on): the translated functions whose
 * address is in a range are treated as untranslated, so the SH-2 interpreter runs them as it runs code with no translation.
 * Halving the ranges finds the translation behind a fault the interpreter does not have. */
static u32 g_ir[16][2], g_oir[16][2];
static int g_nir, g_noir;

/* An address's kept answer: its row + 1, FOUND_NONE, or FOUND_MANY with the rest in g_many at the same slot. */
enum { FOUND_SLOTS = 4096, FOUND_NONE = 0x7fffffff, FOUND_MANY = 0x7ffffffe };
static struct { u32 addr; int row; } g_found[FOUND_SLOTS];
static struct { const SatFn *f; int resident; SatStamp stamp; } g_many[FOUND_SLOTS];

static int parse_ranges(const char *v, u32 r[16][2])
{
    int n = 0;
    while (v && *v && n < 16) {
        char *e;
        u32 lo = (u32)strtoul(v, &e, 16), hi;
        if (*e != '-') break;
        hi = (u32)strtoul(e + 1, &e, 16);
        r[n][0] = lo, r[n][1] = hi, n++;
        v = *e == ',' ? e + 1 : e;
    }
    memset(g_found, 0, sizeof g_found);
    return n;
}
void sat_interp_range_option(const char *v) { g_nir = parse_ranges(v, g_ir); }
/* --ovl-interp LO-HI[,LO-HI...]: the overlay rows (SatFn.ovl) in a range are left out, as the build without translated
 * overlays had them (its interpreter ran that code); the image's rows stay. 0-ffffffff is the live build's table: the same
 * exe then runs as it, the answer key for the overlays' translation, and halving the ranges finds a function that differs. */
void sat_ovl_interp_option(const char *v) { g_noir = parse_ranges(v, g_oir); }
static int ovl_out(const SatFn *f)
{
    for (int i = 0; f->ovl && i < g_noir; i++)
        if (f->addr - g_oir[i][0] < g_oir[i][1] - g_oir[i][0]) return 1;
    return 0;
}

/* the row whose code is in memory now, or NULL; the words it was told by are added to the stamp */
static const SatFn *pick_resident(int row, SatStamp *stamp)
{
    u32 addr = sat_fns[row].addr;
    for (int i = row; i < sat_nfns && sat_fns[i].addr == addr; i++) {
        const SatFn *f = &sat_fns[i];
        if (ovl_out(f)) continue;
        for (u32 k = 0; f->sig && k < f->sig[0]; k++) sat_stamp_word(stamp, f->sig[1u + 2u * k]);
        for (u32 k = 0; f->guard && k < 4u; k++) sat_stamp_word(stamp, (addr & ~3u) + 4u * k);
        if (sat_fn_resident(f)) return f;
    }
    return NULL;
}

/* The table is sorted by address. Overlays that load at the same place (Dragon Force's DF.BIN and FIELD0..7.BIN over /0
 * at 06010000) each have their own translation of an address (gen_saturn.py --overlay): the one whose guard words are in
 * memory now runs; with none of them there, the first, whose guard then hands the call to sat_absent. */
static const SatFn *find_slow(u32 addr)
{
    u32 slot = (addr >> 1) & (FOUND_SLOTS - 1u);
    int lo = 0, hi = sat_nfns, first = -1, n = 0;
    for (int i = 0; i < g_nir; i++)
        if (addr - g_ir[i][0] < g_ir[i][1] - g_ir[i][0]) return NULL;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (sat_fns[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    for (int i = lo; i < sat_nfns && sat_fns[i].addr == addr; i++)
        if (!ovl_out(&sat_fns[i])) n++, first = first < 0 ? i : first;
    g_found[slot].addr = addr;
    g_found[slot].row = n ? first + 1 : FOUND_NONE;
    if (n < 2) return n ? &sat_fns[first] : NULL;

    SatStamp stamp = {0};
    const SatFn *f = pick_resident(lo, &stamp);
    g_found[slot].row = sat_stamp_close(&stamp) ? FOUND_MANY : 0;
    g_many[slot].f = f ? f : &sat_fns[first];
    g_many[slot].resident = f && f->guard; /* sat_resident held, which the interpreter is told each time */
    g_many[slot].stamp = stamp;
    return g_many[slot].f;
}

static __inline const SatFn *find(u32 addr)
{
    u32 slot = (addr >> 1) & (FOUND_SLOTS - 1u);
    int row = g_found[slot].row;
    if (!row || g_found[slot].addr != addr) return find_slow(addr);
    if (row < FOUND_MANY) return &sat_fns[row - 1];
    if (row == FOUND_NONE) return NULL;
    if (sat_stamp_now(&g_many[slot].stamp) != g_many[slot].stamp.stamp) return find_slow(addr);
    if (g_many[slot].resident) sat_interp_resident_seen();
    return g_many[slot].f;
}

const SatFn *sat_find_fn(u32 addr) { return find(addr); }

/* The guard gen_saturn.py --guard puts at the start of a translation of code the game loads at run time (Dragon Force's
 * /0 carries code that runs at 00210000 in work RAM low; DF.BIN and FIELD0..7.BIN load over /0 at 06010000): the translation is
 * that code only while the 16 bytes at its start are the ones it was made from. Another overlay's code there is never run
 * as this one's: it is a STUB until a translation of it (or an interpreter) is there.
 * One address test and one compare of the 16 bytes: a kept answer would have to compare the same 4 words to be found. */
int sat_resident(u32 addr, u32 w0, u32 w1, u32 w2, u32 w3)
{
    u32 a = addr & ~3u, p = a & 0x1fffffffu;
    const u8 *bank = p >> 25 == SAT_WRAM_H_BASE >> 25 ? sat_wram_h : p - SAT_WRAM_L_BASE < SAT_WRAM_SIZE ? sat_wram_l : NULL;
    int held;
    if (bank && SAT_WRAM_AT(p) <= SAT_WRAM_SIZE - 16u) {
        const u32 *w = (const u32 *)(bank + SAT_WRAM_AT(p));
        held = w[0] == _byteswap_ulong(w0) && w[1] == _byteswap_ulong(w1) && w[2] == _byteswap_ulong(w2) && w[3] == _byteswap_ulong(w3);
    } else {
        held = sat_peek32(a) == w0 && sat_peek32(a + 4u) == w1 && sat_peek32(a + 8u) == w2 && sat_peek32(a + 12u) == w3;
    }
    if (held) sat_interp_resident_seen();
    return held;
}

/* Files loaded at one address can start a function with the same 16 bytes and differ after them (Dragon Force's FIELD0..7.BIN
 * at 06010000 share their first 0x64 bytes): such a translation also checks words of its own file the others hold otherwise.
 * The answer is kept until one of those words' pages is written. */
int sat_sig_ok(const u32 *sig)
{
    static struct { const u32 *sig; int ok; SatStamp stamp; } kept[1024];
    u32 slot = (u32)((size_t)sig >> 2) & 1023u;
    if (kept[slot].sig == sig && sat_stamp_now(&kept[slot].stamp) == kept[slot].stamp.stamp) return kept[slot].ok;

    SatStamp stamp = {0};
    int ok = 1;
    for (u32 i = 0; i < sig[0]; i++) sat_stamp_word(&stamp, sig[1 + 2 * i]);
    for (u32 i = 0; i < sig[0] && ok; i++) ok = sat_peek32(sig[1 + 2 * i]) == sig[2 + 2 * i];
    kept[slot].sig = sat_stamp_close(&stamp) ? sig : NULL;
    kept[slot].ok = ok;
    kept[slot].stamp = stamp;
    return ok;
}
