/* Persistent page table. Each checkpoint owns its directory,
 * sharing unchanged leaves and 4 KiB contents with its predecessor.
 * Decommit/recommit can erase a write-watch bit, so track zeroing too. */
#include <windows.h>
#include "w32_history.h"

enum { BLOCK=256, GROUP=16, COUNT=(W_PAGES+BLOCK-1)/BLOCK, PAGE=4096 };
typedef struct Bytes { struct Bytes *next; u32 refs; u8 data[PAGE]; } Bytes;
typedef struct {
    u32 allocation,generation;
    u8 prot,text,dirty,lazy;
} Entry;
/* A store changes neither protection nor allocation. Share that metadata
 * even within a dirty block, and fork only the affected 64 KiB groups. */
typedef struct { u32 refs; Entry page[BLOCK]; } Map;
typedef struct { u32 refs; Bytes *page[GROUP]; } Span;
typedef struct { u32 refs; Map *map; Span *span[BLOCK/GROUP]; } Leaf;
static u32 groups[COUNT];

static Bytes *contents(Leaf *l,u32 j)
{
    Span *s=l->span[j/GROUP];
    return s ? s->page[j%GROUP] : NULL;
}

static void mark(u32 k)
{
    groups[k/BLOCK]|=1u<<((k%BLOCK)/GROUP);
}

typedef struct WPages { Leaf *table[COUNT]; } WPages;
static u8 mapped[COUNT],changed[COUNT],zero[W_PAGES],written[W_PAGES];
static void *addresses[W_PAGES];
static size_t held;
static WPages *baseline;
/* Fresh heap pages fault on first touch, which costs more than the copy.
 * Released contents are reused, and quiet frames top the store up. */
static Bytes *spare;
/* Contents taken ahead of a checkpoint, valid while the page stays unwritten
 * and is not zeroed. Only what changed after that is copied in the stall. */
static Bytes *early[W_PAGES];
static u8 orphan[COUNT]; /* blocks whose dropped contents are to be copied again */
static u32 sweep=COUNT;
static u32 passes,frames;
static u32 spares,wanted,copied;
static u64 scan_us,copy_us;

void w_pages_report(void)
{
    fprintf(stderr," copied=%u scan=%llu copy=%llu\n",copied,scan_us,copy_us);
}

size_t w_pages_bytes(void) { return held; }

/* One copy of guest memory, which every checkpoint shares. */
size_t w_pages_base(void)
{
    size_t n=0;
    for (u32 k=0;k<W_PAGES;++k) n+=w_prot[k] && !w_lazy[k];
    return n*sizeof(Bytes);
}

static void *create(size_t n)
{
    void *p=calloc(1,n);
    if (!p) w_fail("checkpoint allocation",(u32)n);
    held+=n;
    return p;
}

static Bytes *take(void)
{
    Bytes *b=spare;
    if (b) { spare=b->next; --spares; }
    else b=malloc(sizeof *b);
    if (!b) w_fail("checkpoint allocation",sizeof *b);
    b->refs=1;
    held+=sizeof *b;
    return b;
}

static void prepare(void)
{
    enum { PER_FRAME=256, FREED=1024 };
    /* A file change drops the whole history. Freeing it at once is a hitch. */
    for (u32 i=0;i<FREED && spares>2*wanted;++i,--spares) {
        Bytes *b=spare;
        spare=b->next; free(b);
    }
    for (u32 i=0;i<PER_FRAME && spares<wanted;++i,++spares) {
        Bytes *b=malloc(sizeof *b);
        if (!b) return;
        memset(b,0,sizeof *b);
        b->next=spare; spare=b;
    }
}

static void release(Bytes *b)
{
    if (!b || --b->refs) return;
    held-=sizeof *b;
    b->next=spare; spare=b; ++spares;
}

void w_page_change(u32 first,u32 n,int discard)
{
    if (!n) {
        memset(changed,0,sizeof changed);
        memset(groups,0,sizeof groups);
        memset(orphan,0,sizeof orphan);
        memset(zero,0,sizeof zero);
        memset(written,0,sizeof written);
        for (u32 k=0;k<W_PAGES;++k) if (early[k]) { release(early[k]); early[k]=NULL; }
        sweep=COUNT; passes=0;
        if (ResetWriteWatch(w_ram,W_LIMIT)) w_fail("checkpoint reset",0);
        return;
    }
    if (discard) { memset(zero+first,1,n); memset(written+first,0,n); }
    memset(changed+first/BLOCK,1,(first+n-1)/BLOCK-first/BLOCK+1);
}

WPages *w_pages_new(WPages *previous)
{
    WPages *p=create(sizeof *p);
    /* The first capture already has every map operation in changed[] and
     * every written byte in the OS watch. A fork from a different page
     * directory must first account for the live baseline's clean pages. */
    if (baseline && previous!=baseline) {
        for (u32 i=0;i<COUNT;++i) {
            Leaf *l=baseline->table[i];
            if (!l && (!previous || !previous->table[i])) continue;
            changed[i]=1;
            for (u32 j=0;j<BLOCK && i*BLOCK+j<W_PAGES;++j) {
                u32 k=i*BLOCK+j;
                if (early[k] && !zero[k]) continue; /* complete without the baseline */
                if (!zero[k] && l && contents(l,j)) written[k]=1;
                else zero[k]=1;
            }
        }
    }
    if (previous) {
        for (u32 i=0;i<COUNT;++i) {
            p->table[i]=previous->table[i];
            if (p->table[i]) ++p->table[i]->refs;
        }
    }
    return p;
}

void w_pages_drop(WPages *p)
{
    for (u32 i=0;i<COUNT;++i) {
        Leaf *l=p->table[i];
        if (!l) continue;
        if (p==baseline) {
            changed[i]=orphan[i]=1;
            for (u32 j=0;j<BLOCK && i*BLOCK+j<W_PAGES;++j)
                if (!zero[i*BLOCK+j] && contents(l,j)) written[i*BLOCK+j]=1;
        }
        if (--l->refs) continue;
        if (!--l->map->refs) { held-=sizeof(Map); free(l->map); }
        for (u32 j=0;j<BLOCK/GROUP;++j) {
            Span *s=l->span[j];
            if (!s || --s->refs) continue;
            for (u32 a=0;a<GROUP;++a) release(s->page[a]);
            held-=sizeof *s;
            free(s);
        }
        held-=sizeof *l;
        free(l);
    }
    if (baseline==p) baseline=NULL;
    held-=sizeof *p;
    free(p);
}

static Bytes *copy_page(u32 k)
{
    DWORD old;
    u8 *ptr=w_ram+k*PAGE;
    Bytes *b=take();
    ++copied;
    int hidden=!(w_prot[k]&0xee);
    if (hidden && !VirtualProtect(ptr,PAGE,PAGE_READONLY,&old)) w_fail("checkpoint read",k);
    memcpy(b->data,ptr,PAGE);
    if (hidden && !VirtualProtect(ptr,PAGE,PAGE_NOACCESS,&old)) w_fail("checkpoint guard",k);
    return b;
}

static void map(u32 i)
{
    mapped[i]=0;
    for (u32 k=i*BLOCK;k<(i+1)*BLOCK && k<W_PAGES;++k)
        if (w_prot[k] && !w_lazy[k]) { mapped[i]=1; return; }
}

static ULONG_PTR watch(u32 start,u32 pages)
{
    ULONG_PTR n=pages;
    DWORD unit=0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET,w_ram+start*PAGE,(size_t)pages*PAGE,addresses,&n,&unit) || unit!=PAGE)
        w_fail("checkpoint write watch",unit);
    return n;
}

static u32 fetch(u32 k)
{
    if (!w_prot[k] || w_lazy[k]) return 0;
    release(early[k]);
    early[k]=copy_page(k);
    written[k]=zero[k]=0;
    return 1;
}

/* One pass over the arena late in each checkpoint interval, a bounded part
 * per frame. A page read here is clean again until its next write. A level
 * load outlasts the interval, and its first pages are rewritten by the time
 * the last are read, so a long pass is followed by another. */
enum { FRAMES=24, PASSES=4 };
static int swept(void) { return passes && sweep==COUNT && (frames<=FRAMES || passes==PASSES); }

static void scan(void)
{
    /* Skip large reserve-only holes. Query adjacent populated blocks
     * together. A view is clean by construction and never needs a scan. */
    for (u32 i=0;i<COUNT;++i) if (changed[i]) map(i);
    for (u32 i=0;i<COUNT;) {
        if (!mapped[i]) { ++i; continue; }
        u32 start=i++*BLOCK;
        while (i<COUNT && mapped[i]) ++i;
        ULONG_PTR n=watch(start,(i*BLOCK<W_PAGES ? i*BLOCK : W_PAGES)-start);
        for (size_t j=0;j<n;++j) {
            u32 k=(u32)(((u8 *)addresses[j]-w_ram)/PAGE);
            written[k]=1; mark(k);
        }
    }
}

/* A load can also start after the pass, so count what is left to copy. */
int w_pages_settled(void)
{
    enum { MOST=4096 };
    if (!swept()) return 0;
    if (passes==PASSES) return 1;
    scan();
    u32 n=0;
    for (u32 i=0;i<COUNT;++i) if (changed[i] || groups[i])
        for (u32 k=i*BLOCK;k<(i+1)*BLOCK && k<W_PAGES;++k) n+=written[k] && w_prot[k] && !w_lazy[k];
    if (n<=MOST) return 1;
    for (u32 i=0;i<COUNT;++i) if (changed[i] || groups[i]) orphan[i]=1;
    frames=FRAMES+1;
    return 0;
}

void w_pages_ready(u32 left)
{
    enum { PART=512, BLOCKS=96 };
    u32 most=left ? PART : 2*PART; /* overdue */
    prepare();
    if (left<=FRAMES && sweep==COUNT && !swept()) { sweep=0; frames=0; ++passes; }
    if (sweep<COUNT) ++frames;
    for (u32 n=0,seen=0;sweep<COUNT && n<most && seen<BLOCKS;++sweep) {
        u32 i=sweep,start=i*BLOCK;
        if (changed[i]) map(i);
        if (!mapped[i]) continue;
        ++seen;
        ULONG_PTR dirty=watch(start,start+BLOCK<W_PAGES ? BLOCK : W_PAGES-start);
        for (size_t j=0;j<dirty;++j) {
            u32 k=(u32)(((u8 *)addresses[j]-w_ram)/PAGE);
            mark(k);
            written[k]=1;
            if (!orphan[i]) n+=fetch(k);
        }
        for (u32 k=start;orphan[i] && k<start+BLOCK && k<W_PAGES;++k) if (written[k]) n+=fetch(k);
        orphan[i]=0;
    }
}

static void fork_block(WPages *p,u32 i,u32 *allocation)
{
    Leaf *old=p->table[i],*l=create(sizeof *l);
    l->refs=1;
    p->table[i]=l;
    u32 start=i*BLOCK;
    if (!changed[i] && old) {
        l->map=old->map;
        ++l->map->refs;
    } else {
        l->map=create(sizeof(Map));
        l->map->refs=1;
        for (u32 j=0;j<BLOCK && start+j<W_PAGES;++j) {
            u32 k=start+j;
            l->map->page[j]=(Entry){allocation[k],w_generation[k],w_prot[k],w_text_page[k],w_dirty[k],w_lazy[k]};
        }
        groups[i]=UINT32_MAX;
    }
    for (u32 j=0;j<BLOCK/GROUP;++j) {
        Span *prior=old ? old->span[j] : NULL;
        if (!(groups[i]&(1u<<j))) {
            l->span[j]=prior;
            if (prior) ++prior->refs;
            continue;
        }
        Span *s=NULL;
        for (u32 a=0;a<GROUP && start+j*GROUP+a<W_PAGES;++a) {
            u32 k=start+j*GROUP+a;
            Bytes *b=NULL;
            if (w_prot[k] && !w_lazy[k]) {
                if (written[k]) b=copy_page(k);
                else if (!zero[k] && early[k]) { b=early[k]; early[k]=NULL; }
                else if (!zero[k] && prior && prior->page[a]) {
                    b=prior->page[a];
                    ++b->refs;
                }
            }
            if (b) {
                if (!s) { s=create(sizeof *s); s->refs=1; }
                s->page[a]=b;
            }
            zero[k]=written[k]=0;
            if (early[k]) { release(early[k]); early[k]=NULL; }
        }
        l->span[j]=s;
    }
    if (old) --old->refs;
    groups[i]=changed[i]=orphan[i]=0;
}

static void capture(WPages *p,u32 *allocation)
{
    LARGE_INTEGER begin,scanned,end,hz;
    QueryPerformanceCounter(&begin);
    scan();
    QueryPerformanceCounter(&scanned);
    for (u32 i=0;i<COUNT;++i)
        if (changed[i] || groups[i]) fork_block(p,i,allocation);
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&hz);
    scan_us=(scanned.QuadPart-begin.QuadPart)*1000000/hz.QuadPart;
    copy_us=(end.QuadPart-scanned.QuadPart)*1000000/hz.QuadPart;
}

void w_pages_state(WPages *p,int load,u32 *allocation)
{
    baseline=p;
    if (!load) {
        enum { MOST=16384 };
        u32 ahead=copied;
        copied=0;
        capture(p,allocation);
        sweep=COUNT; passes=0;
        ahead+=copied;
        wanted=ahead<MOST ? ahead+ahead/4 : MOST;
        return;
    }
    memset(mapped,0,sizeof mapped);
    memset(allocation,0,W_PAGES*sizeof *allocation);
    memset(w_generation,0,sizeof w_generation);
    memset(w_prot,0,sizeof w_prot);
    memset(w_text_page,0,sizeof w_text_page);
    memset(w_lazy,0,sizeof w_lazy);
    memset(w_dirty,0,sizeof w_dirty);
    for (u32 i=0;i<COUNT;++i) {
        Leaf *l=p->table[i];
        if (!l) continue;
        for (u32 j=0;j<BLOCK && i*BLOCK+j<W_PAGES;++j) {
            u32 k=i*BLOCK+j;
            Entry e=l->map->page[j];
            if (e.prot && !e.lazy) mapped[i]=1;
            allocation[k]=e.allocation; w_generation[k]=e.generation;
            w_prot[k]=e.prot; w_text_page[k]=e.text; w_dirty[k]=e.dirty; w_lazy[k]=e.lazy;
        }
    }
    for (u32 k=0;k<W_PAGES;) {
        if (!w_prot[k] || w_lazy[k]) { ++k; continue; }
        u32 start=k++;
        while (k<W_PAGES && w_prot[k] && !w_lazy[k]) ++k;
        if (!VirtualAlloc(w_ram+start*PAGE,(k-start)*PAGE,MEM_COMMIT,PAGE_READWRITE))
            w_fail("checkpoint commit",start);
        for (u32 j=start;j<k;++j) {
            Bytes *b=contents(p->table[j/BLOCK],j%BLOCK);
            if (b) memcpy(w_ram+j*PAGE,b->data,PAGE);
        }
    }
}
