/* The SH-2s' work RAM as the kit's hot paths see it: the two arrays, the plain read count, and a write generation per
 * 4 KB page. Whatever is worked out from guest memory (which overlay's code is there) stays valid while the stamp of the
 * pages it came from is unchanged.
 * Nearest existing: sat_mem.c - the bus that owns these; this is the part its inline readers and writers share. */
#ifndef SAT_WRAM_H
#define SAT_WRAM_H
#include "sat.h"

enum { SAT_WRAM_PAGE = 12, SAT_WRAM_PAGES = 256 }; /* 4 KB pages, 256 in each bank */

extern u8 sat_wram_h[SAT_WRAM_SIZE], sat_wram_l[SAT_WRAM_SIZE]; /* big-endian; write through wr8/16/32 or sat_ram_h/l */
/* One count per page, high work RAM first: every bus write (either SH-2, the SCU's DMA, the on-chip DMAC) adds one. */
extern u32 sat_wram_gen[2 * SAT_WRAM_PAGES];
/* Raw access: sat_ram_h and sat_ram_l hand out a pointer that may be written through, so each call adds one here. */
extern u32 sat_wram_epoch;
/* Plain reads so far. Every 65,536th is a busy poll (rd32), so an inline reader hands that one to the ordinary accessor.
 * sat_rd_mask is 0xffff, or 0 while --time-trace or --profile want every read in sat_rd_ring. */
extern u32 sat_g_reads, sat_rd_mask;

/* the plain (cached, 0x06... and 0x07...) view of high work RAM, and low work RAM, aligned to width */
#define SAT_PLAIN_H(a, width) (((a) & (0xfe000000u | ((width) - 1u))) == SAT_WRAM_H_BASE)
#define SAT_PLAIN_L(a, width) (((a) & (0xfff00000u | ((width) - 1u))) == SAT_WRAM_L_BASE)
#define SAT_WRAM_AT(a) ((a) & (SAT_WRAM_SIZE - 1u))

/* n plain reads that bring no poll: counted, or 0 when the ordinary accessor must make them */
static __forceinline int sat_read_counts(u32 n)
{
    u32 next = sat_g_reads + n;
    if ((next & sat_rd_mask) < n) return 0;
    sat_g_reads = next;
    return 1;
}

/* The pages a cached answer came from. A write or a raw access moves the stamp; the counts wrap at 2^32, far beyond the
 * writes between two uses of an entry. */
enum { SAT_STAMP_PAGES = 8 };
typedef struct {
    u32 stamp;
    unsigned short n, page[SAT_STAMP_PAGES]; /* n past SAT_STAMP_PAGES: too many to keep */
} SatStamp;

/* the page of a word sat_peek32 reads, or -1 outside work RAM (it reads 0 there, whatever is written) */
static __inline int sat_stamp_page(u32 addr)
{
    u32 p = addr & 0x1fffffffu;
    if (p >> 25 == SAT_WRAM_H_BASE >> 25) return (int)(SAT_WRAM_AT(p) >> SAT_WRAM_PAGE);
    if (p - SAT_WRAM_L_BASE < SAT_WRAM_SIZE) return (int)(SAT_WRAM_PAGES + (SAT_WRAM_AT(p) >> SAT_WRAM_PAGE));
    return -1;
}

static __inline void sat_stamp_byte(SatStamp *s, u32 addr)
{
    int page = sat_stamp_page(addr);
    if (page < 0) return;
    for (u32 i = 0; i < s->n && i < SAT_STAMP_PAGES; i++)
        if (s->page[i] == page) return;
    if (s->n < SAT_STAMP_PAGES) s->page[s->n] = (unsigned short)page;
    s->n++;
}

static __inline void sat_stamp_word(SatStamp *s, u32 addr)
{
    sat_stamp_byte(s, addr);
    if (addr & 3u) sat_stamp_byte(s, addr + 3u); /* it can end in the next page */
}

static __inline u32 sat_stamp_now(const SatStamp *s)
{
    u32 sum = sat_wram_epoch;
    for (u32 i = 0; i < s->n; i++) sum += sat_wram_gen[s->page[i]];
    return sum;
}

/* closes a stamp whose words were all named: 0 when it covers too many pages to be worth keeping */
static __inline int sat_stamp_close(SatStamp *s)
{
    if (s->n > SAT_STAMP_PAGES) return 0;
    s->stamp = sat_stamp_now(s);
    return 1;
}

#endif
