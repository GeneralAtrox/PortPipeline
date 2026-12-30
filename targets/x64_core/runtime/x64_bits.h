/* Deterministic guest ISA contract. No host feature probing. */
#ifndef X64_BITS_H
#define X64_BITS_H
static inline void xcpuid(X64Cpu *c)
{
    u32 leaf=(u32)c->rax, sub=(u32)c->rcx;
    c->rax=c->rbx=c->rcx=c->rdx=0;
    switch (leaf) {
    case 0:
        c->rax=13; c->rbx=0x756e6547; c->rdx=0x49656e69; c->rcx=0x6c65746e;
        break;
    case 1:
        c->rax=0x306c3; c->rbx=0x10800;
        c->rcx=0x3c983201; /* SSE3, SSSE3, CX16, FMA, SSE4.1/2, POPCNT, XSAVE, AVX, F16C */
        c->rdx=0x07808111;
        break;
    case 7:
        if (!sub) c->rbx=0x128; /* BMI1, AVX2, BMI2. No AVX-512. */
        break;
    case 13:
        if (!sub) { c->rax=7; c->rbx=c->rcx=832; }
        if (sub==2) { c->rax=256; c->rbx=576; }
        break;
    case 0x80000000u: c->rax=0x80000001u; break;
    case 0x80000001u: c->rcx=33; c->rdx=1u<<29; break;
    default: break;
    }
}

static inline int xlength(u64 x)
{
    u64 magnitude=(x>>63) ? 0ull-x : x;
    return magnitude>16 ? 16 : (int)magnitude;
}

static inline void xtrap(X64Cpu *c, u64 pc, u32 vector)
{
    c->rip=pc;
    c->trap=vector+1;
}

static inline u64 xrotate_carry(X64Cpu *c, u32 w, u64 a, u64 count, int left)
{
    u32 n=((u32)count & (w==64 ? 63u : 31u)) % (w+1);
    u32 cf=c->flags&CF;
    if (!n) return a;
    u32 other=left ? (u32)((a>>(w-2))&1) : cf;
    u32 overflow=((u32)(a>>(w-1))^other)*OF;
    for (u32 i=0;i<n;++i) {
        u32 next=(u32)((a>>(left ? w-1 : 0))&1);
        a=left ? ((a<<1)|cf)&xb_lmask(w) : (a>>1)|((u64)cf<<(w-1));
        cf=next;
    }
    xflags(c,CF|OF,cf|overflow);
    return a;
}

static inline u64 xdouble_shift(X64Cpu *c, u32 w, u64 a, u64 b, u64 count, int left)
{
    u32 n=(u32)count & (w==64 ? 63u : 31u);
    if (!n) return a;
    u64 first=left ? a<<1 : b<<(w-1);
    u32 overflow=((first^a)&(1ull<<(w-1))) ? OF : 0;
    if (n>w) { n-=w; u64 t=a; a=b; b=t; }
    u64 v=(left ? (a<<n)|(b>>(w-n)) : (a>>n)|(b<<(w-n))) & xb_lmask(w);
    u32 carry=(u32)((a>>(left ? w-n : n-1)) & 1);
    xflags(c,STATUS,xszp(v,w)|carry|overflow);
    return v;
}

/* REP LODS may fault before the last element. Preserve every access and
   publish the accumulator and index before each callback. */
static inline void xrep_lods(X64Cpu *c,u32 n,int narrow,u64 segment)
{
    if(narrow) c->rcx=(u32)c->rcx;
    while(c->rcx){
        if(c->tick) c->tick(c);
        u64 index=narrow?(u32)c->rsi:c->rsi;
        u64 value=xread(c,segment+index,n);
        xput(&c->rax,n*8,0,value);
        index+=(c->flags&1024)?0ull-n:n;
        c->rsi=narrow?(u32)index:index;
        --c->rcx;
    }
}

static inline u64 xcount(X64Cpu *c, u32 w, u64 a, int leading)
{
    u32 n=0;
    if (a) {
        unsigned long bit;
        if (leading) { _BitScanReverse64(&bit,a); n=w-1-bit; }
        else { _BitScanForward64(&bit,a); n=bit; }
    } else n=w;
    /* Intel clears the undefined OF, SF, AF and PF on both count operations. */
    xflags(c,STATUS,(!a ? CF : 0)|(!n ? ZF : 0));
    return n;
}

enum { B_ANDN, B_BLSI, B_BLSMSK, B_BLSR, B_BEXTR, B_BZHI };
static inline u64 xbmi(X64Cpu *c, u32 w, u32 op, u64 a, u64 b)
{
    u32 n=(u8)b, length=(u8)(b>>8), cf=0;
    u64 v=0;
    switch (op) {
    case B_ANDN: v=~a & b; break;
    case B_BLSI: v=a & (0ull-a); cf=a!=0; break;
    case B_BLSMSK: v=a ^ (a-1); cf=a==0; break;
    case B_BLSR: v=a & (a-1); cf=a==0; break;
    case B_BEXTR:
        if (n<w && length) v=(a>>n) & xb_lmask(length>=w ? w : length);
        break;
    case B_BZHI: cf=n>=w; v=cf ? a : n ? a & xb_lmask(n) : 0; break;
    default: abort();
    }
    v &= xb_lmask(w);
    xflags(c,STATUS,(xszp(v,w)&(SF|ZF))|cf);
    return v;
}

static inline u64 xpermute_bits(u64 a, u64 mask, int deposit)
{
    u64 v=0, bit=1;
    while (mask) {
        u64 low=mask & (0ull-mask);
        if (a & (deposit ? bit : low)) v |= deposit ? low : bit;
        bit<<=1;
        mask&=mask-1;
    }
    return v;
}
#endif
