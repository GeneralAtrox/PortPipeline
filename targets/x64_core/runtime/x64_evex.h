/* EVEX state operations. No host AVX-512, SHA or polynomial intrinsics. */
#ifndef X64_EVEX_H
#define X64_EVEX_H
#include "x64_evex_fp.h"

enum {
    X_VPCMPEQB, X_VPSHUFB, X_VPMADDUBSW, X_VPXORD, X_VPADDD,
    X_VPTERNLOGD, X_VPMADDWD, X_VPDPBUSD, X_VPSLLD, X_VPSHUFD,
    X_VPERMD, X_VPBROADCASTD, X_VBROADCASTSS, X_VPMOVQD, X_VEXTRACTI32X4,
    X_VINSERTI32X4, X_VPXORQ, X_VPORQ, X_VPMAXSQ, X_VPADDQ, X_VPTERNLOGQ, X_VPSADBW,
    X_VPSRLQ, X_VPBROADCASTQ, X_VEXTRACTI64X4, X_VINSERTI64X4, X_VPCLMULQDQ,
    X_VADDPS, X_VSUBPS, X_VMULPS, X_VFMADD231PS, X_VCVTDQ2PS
};

static inline void xev_commit(X64Vector *dst,const X64Vector *src,u32 n,u32 w,u64 mask,int zero)
{
    if (dst!=src && mask==UINT64_MAX) memcpy(dst,src,n);
    else for (u32 p=0;p<n;p+=w) {
        if ((mask>>(p/w))&1) {
            if (dst!=src) memcpy(dst->b+p,src->b+p,w);
        } else if (zero) memset(dst->b+p,0,w);
    }
    if (n<64) memset(dst->b+n,0,64-n);
}

static inline void xev_load(X64Cpu *c,X64Vector *v,u64 a,u32 n,u32 w,u64 mask,int bc,u32 vl)
{
    if (bc) {
        if (mask & xb_lmask(vl/w)) memcpy(v,c->map(c,a,w,0),w);
    } else if (mask==UINT64_MAX) memcpy(v,c->map(c,a,n,0),n);
    else for (u32 p=0;p<n;p+=w)
        if ((mask>>(p/w))&1) memcpy(v->b+p,c->map(c,a+p,w,0),w);
}

static inline int xev_move(X64Cpu *c,X64Vector *v,u64 a,u32 n,u32 w,u64 mask,
                           int zero,int store,int aligned,u64 pc)
{
    if (aligned && (a&(n-1)) && (mask&xb_lmask(n/w))) {
        xtrap(c,pc,13);
        return 0;
    }
    if (store) {
        if (mask==UINT64_MAX) memcpy(c->map(c,a,n,1),v,n);
        else {
            /* Validate all active elements before the first byte is changed. */
            u8 *to[64];
            for (u32 p=0;p<n;p+=w)
                if ((mask>>(p/w))&1) to[p]=c->map(c,a+p,w,1);
            for (u32 p=0;p<n;p+=w)
                if ((mask>>(p/w))&1) memcpy(to[p],v->b+p,w);
        }
    } else {
        X64Vector data={0};
        xev_load(c,&data,a,n,w,mask,0,n);
        xev_commit(v,&data,n,w,mask,zero);
    }
    return 1;
}

static inline u64 xev_truth(u64 a,u64 b,u64 c,u32 imm)
{
    u64 v=0;
    for (u32 t=0;t<8;++t)
        if ((imm>>t)&1) v |= ((t&4)?a:~a) & ((t&2)?b:~b) & ((t&1)?c:~c);
    return v;
}

static inline void xev_clmul(u64 *out,u64 a,u64 b)
{
    out[0]=(b&1)?a:0;
    out[1]=0;
    for (unsigned j=1;j<64;++j) if ((b>>j)&1) {
        out[0]^=a<<j;
        out[1]^=a>>(64-j);
    }
}

static inline u32 xev_fp(u32 op,u32 x,u32 y,u32 acc)
{
    float a=xb_f(x), b=xb_f(y);
    u32 v;
    switch (op) {
    case X_VCVTDQ2PS: return xb_u((float)(s32)y);
    case X_VSUBPS: v=xb_u(a-b); break;
    case X_VMULPS: v=xb_u(a*b); break;
    case X_VADDPS: v=xb_u(a+b); break;
    default: v=xb_u(fmaf(a,b,xb_f(acc))); break;
    }
    /* Host optimizers can commute ADD/MUL. Keep first-source NaN priority. */
    if (xb_isnan(x)) return x|0x400000u;
    if (xb_isnan(y)) return y|0x400000u;
    if (op==X_VFMADD231PS && xb_isnan(acc)) return acc|0x400000u;
    return v;
}

/* Inputs may alias the old destination. Compute into a separate vector and
   commit once. Mask destinations always zero inactive and out-of-range bits. */
static inline u64 xev_op(X64Cpu *c,u32 op,X64Vector *dst,const X64Vector *a,
                         const X64Vector *b,u32 n,u32 w,u32 imm,u64 mask,int zero,int bc)
{
    X64Vector r={0};
    u64 bits=0;
    u32 saved=op>=X_VADDPS ? xb_mx_begin(&c->fp) : 0;
    for (u32 j=0;j<n/w;++j) {
        if (!((mask>>j)&1)) continue;
        u32 t=bc ? 0 : j;
        switch (op) {
        case X_VPCMPEQB: bits|=(u64)(a->b[j]==b->b[j])<<j; break;
        case X_VPSHUFB:
            if (!(b->b[j]&128)) r.b[j]=a->b[(j&~15u)+(b->b[j]&15)];
            break;
        case X_VPMADDUBSW: {
            s32 v=a->b[2*j]*(s8)b->b[2*j]+a->b[2*j+1]*(s8)b->b[2*j+1];
            r.w[j]=(u16)(v>32767 ? 32767 : v< -32768 ? -32768 : v);
            break;
        }
        case X_VPMADDWD:
            r.d[j]=(u32)((s16)a->w[2*j]*(s16)b->w[2*j])+
                   (u32)((s16)a->w[2*j+1]*(s16)b->w[2*j+1]);
            break;
        case X_VPDPBUSD:
            r.d[j]=dst->d[j];
            for (u32 h=0;h<4;++h) r.d[j]+=(u32)(a->b[j*4+h]*(s8)b->b[t*4+h]);
            break;
        case X_VPSADBW:
            for (u32 h=8*j;h<8*j+8;++h) r.q[j]+=(u32)abs(a->b[h]-b->b[h]);
            break;
        case X_VPXORD: r.d[j]=a->d[j]^b->d[t]; break;
        case X_VPXORQ: r.q[j]=a->q[j]^b->q[t]; break;
        case X_VPORQ: r.q[j]=a->q[j]|b->q[t]; break;
        case X_VPADDD: r.d[j]=a->d[j]+b->d[t]; break;
        case X_VPMAXSQ: r.q[j]=(s64)a->q[j]>(s64)b->q[t] ? a->q[j] : b->q[t]; break;
        case X_VPADDQ: r.q[j]=a->q[j]+b->q[t]; break;
        case X_VPTERNLOGD: r.d[j]=(u32)xev_truth(dst->d[j],a->d[j],b->d[t],imm); break;
        case X_VPTERNLOGQ: r.q[j]=xev_truth(dst->q[j],a->q[j],b->q[t],imm); break;
        case X_VPSLLD: r.d[j]=imm<32 ? b->d[t]<<imm : 0; break;
        case X_VPSRLQ: r.q[j]=imm<64 ? b->q[t]>>imm : 0; break;
        case X_VPSHUFD: r.d[j]=b->d[bc ? 0 : (j&~3u)+((imm>>(2*(j&3)))&3)]; break;
        case X_VPERMD: r.d[j]=b->d[bc ? 0 : a->d[j]&(n/4-1)]; break;
        case X_VPMOVQD: r.d[j]=(u32)b->q[j]; break;
        case X_VPBROADCASTD: case X_VBROADCASTSS: r.d[j]=b->d[0]; break;
        case X_VPBROADCASTQ: r.q[j]=b->q[0]; break;
        case X_VEXTRACTI32X4: r.d[j]=b->d[4*imm+j]; break;
        case X_VEXTRACTI64X4: r.q[j]=b->q[4*(imm&1)+j]; break;
        case X_VINSERTI32X4: r.d[j]=j/4==(imm&(n/16-1)) ? b->d[j&3] : a->d[j]; break;
        case X_VINSERTI64X4: r.q[j]=j/4==(imm&1) ? b->q[j&3] : a->q[j]; break;
        case X_VPCLMULQDQ: xev_clmul(r.q+2*j,a->q[2*j+(imm&1)],b->q[2*j+((imm>>4)&1)]); break;
        default: r.d[j]=xev_fp(op,a->d[j],b->d[t],dst->d[j]); break;
        }
    }
    if (op>=X_VADDPS && xb_mx_end(&c->fp,saved)) abort();
    if (dst) xev_commit(dst,&r,n,w,mask,zero);
    return bits;
}
#endif
