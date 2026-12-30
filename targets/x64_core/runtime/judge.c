/* Binary stream of exact input / expected-output pairs from x64ref.
   Each translated function dispatches by table index, never by guest pointer. */
#include "x64_cpu.h"
#include <stdio.h>
#include <fcntl.h>
#include <io.h>

typedef void (*Slice)(X64Cpu *);
extern Slice const slices[];
extern const u32 slice_count;

/* Shared environment save/restore is 32-bit only. Never truncate a guest VA. */
u32 rd16(u32 a) { (void)a; abort(); }
u32 rd32(u32 a) { (void)a; abort(); }
void wr16(u32 a,u32 v) { (void)a; (void)v; abort(); }
void wr32(u32 a,u32 v) { (void)a; (void)v; abort(); }

static u64 pages[128];
static u8 data[128][4096];
static u32 count, budget;

void xb_x87_stop(XbCpu *c, const char *why)
{
    (void)c;
    fprintf(stderr, "%s\n", why);
    abort();
}

static u8 *mapped(X64Cpu *c, u64 va, u32 n, int writing)
{
    (void)c;
    (void)writing;
    for (u32 i=0; i<count; ++i) {
        if (va-pages[i] <= 4096u-n) return data[i]+(va-pages[i]);
    }
    fprintf(stderr, "unmapped %llx/%u\n", va, n);
    exit(3);
}

static void tick(X64Cpu *c)
{
    (void)c;
    if (!budget--) exit(4);
}

static void input(void *p, size_t n)
{
    if (fread(p,1,n,stdin) != n) exit(5);
}

static jmp_buf boundary;

static void dispatch(X64Cpu *c)
{
    (void)c;
    longjmp(boundary,1);
}

static void run_slice(u32 idx, X64Cpu *c)
{
    if (!setjmp(boundary)) slices[idx](c);
}

static int judge(u32 idx, u32 seq)
{
    X64Cpu c;
    u64 regs[20], expected[20];
    u8 vec[16][32], patch[4096];
    u32 mask;
    int bad = 0;
    x64_init(&c);
    c.map = mapped;
    c.tick = tick;
    c.dispatch = dispatch;
    budget = 200000;
    input(&mask,4);
    input(regs,sizeof regs);
    input(vec,sizeof vec);
    input(&count,4);
    if (count > 128 || idx >= slice_count) exit(6);
    for (u32 i=0; i<count; ++i) {
        input(pages+i,8);
        input(data[i],4096);
    }
    memcpy(c.r, regs, sizeof c.r);
    c.rip = regs[16];
    c.flags = (u32)regs[17];
    c.fp.mxcsr = (u32)regs[18];
    for (u32 k=0; k<16; ++k) memcpy(c.ymm[k].d,vec[k],32);
    u64 start = c.rip;
    run_slice(idx,&c);
    input(expected,sizeof expected);
    input(vec,sizeof vec);
    memcpy(regs,c.r,sizeof c.r);
    regs[16] = c.rip;
    regs[17] = c.flags;
    regs[18] = c.fp.mxcsr;
    regs[19] = c.trap;
    for (u32 k=0; k<20; ++k) {
        u64 valid = k == 17 ? mask : k == 18 ? 0xffc0u : ~0ull;
        if ((regs[k]^expected[k]) & valid) {
            fprintf(stderr,"%llx #%u r%u %llx != %llx\n",start,seq,k,regs[k],expected[k]);
            bad = 1;
        }
    }
    for (u32 k=0; k<16; ++k) {
        if (memcmp(c.ymm[k].d,vec[k],32)) {
            fprintf(stderr,"%llx #%u ymm%u\n",start,seq,k);
            bad = 1;
        }
    }
    for (u32 i=0; i<count; ++i) {
        input(patch,4096);
        if (memcmp(data[i],patch,4096)) {
            fprintf(stderr,"%llx #%u page %llx\n",start,seq,pages[i]);
            bad = 1;
        }
    }
    return bad;
}

int main(void)
{
    u32 idx, n=0, bad=0;
    _setmode(_fileno(stdin),_O_BINARY);
    while (fread(&idx,4,1,stdin)) bad += (u32)judge(idx,n++);
    printf("%u vectors, %u FAIL\n",n,bad);
    return bad || !n;
}
