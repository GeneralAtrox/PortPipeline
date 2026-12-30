/* Intel SHA extensions. Dword 0 is the least significant word.
   The legacy instructions leave all bytes above the XMM result intact. */
#ifndef X64_SHA_H
#define X64_SHA_H

typedef struct XSha { u32 d[4]; } XSha;
enum { X_SHA1RNDS4, X_SHA1NEXTE, X_SHA1MSG1, X_SHA1MSG2,
       X_SHA256RNDS2, X_SHA256MSG1, X_SHA256MSG2 };

static inline u32 xsha_rol(u32 v, unsigned n)
{
    return (v << n) | (v >> (32-n));
}

static inline u32 xsha_ch(u32 x, u32 y, u32 z) { return z ^ (x & (y ^ z)); }
static inline u32 xsha_maj(u32 x, u32 y, u32 z) { return (x & y) | (z & (x | y)); }

static inline void xsha(X64Cpu *cpu, unsigned op, unsigned dst, const void *src, unsigned sel)
{
    XSha x, y, out;
    memcpy(&x, cpu->ymm[dst].b, 16);
    memcpy(&y, src, 16);
    switch (op) {
    case X_SHA1RNDS4: {
        static const u32 k[] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
        u32 a=x.d[3], b=x.d[2], c=x.d[1], d=x.d[0], e=0;
        sel &= 3;
        for (unsigned j=0; j<4; ++j) {
            u32 f = sel==0 ? xsha_ch(b,c,d) : sel==2 ? xsha_maj(b,c,d) : b^c^d;
            u32 next = xsha_rol(a,5) + f + k[sel] + e + y.d[3-j];
            e=d; d=c; c=xsha_rol(b,30); b=a; a=next;
        }
        out.d[3]=a; out.d[2]=b; out.d[1]=c; out.d[0]=d;
        break;
    }
    case X_SHA1NEXTE:
        out=y;
        out.d[3]+=xsha_rol(x.d[3],30);
        break;
    case X_SHA1MSG1:
        for (unsigned j=0; j<4; ++j)
            out.d[j]=x.d[j] ^ (j>=2 ? x.d[j-2] : y.d[j+2]);
        break;
    case X_SHA1MSG2:
        for (unsigned j=3; j; --j) out.d[j]=xsha_rol(x.d[j]^y.d[j-1],1);
        out.d[0]=xsha_rol(x.d[0]^out.d[3],1);
        break;
    case X_SHA256RNDS2: {
        u32 a=y.d[3], b=y.d[2], c=x.d[3], d=x.d[2];
        u32 e=y.d[1], f=y.d[0], g=x.d[1], h=x.d[0];
        for (unsigned j=0; j<2; ++j) {
            u32 s1=xsha_rol(e,26)^xsha_rol(e,21)^xsha_rol(e,7);
            u32 s0=xsha_rol(a,30)^xsha_rol(a,19)^xsha_rol(a,10);
            u32 t=h+s1+xsha_ch(e,f,g)+cpu->ymm[0].d[j];
            u32 next=t+s0+xsha_maj(a,b,c);
            h=g; g=f; f=e; e=d+t;
            d=c; c=b; b=a; a=next;
        }
        out.d[3]=a; out.d[2]=b; out.d[1]=e; out.d[0]=f;
        break;
    }
    case X_SHA256MSG1:
        for (unsigned j=0; j<4; ++j) {
            u32 v=j==3 ? y.d[0] : x.d[j+1];
            out.d[j]=x.d[j]+(xsha_rol(v,25)^xsha_rol(v,14)^(v>>3));
        }
        break;
    case X_SHA256MSG2:
        for (unsigned j=0; j<4; ++j) {
            u32 v=j<2 ? y.d[j+2] : out.d[j-2];
            out.d[j]=x.d[j]+(xsha_rol(v,15)^xsha_rol(v,13)^(v>>10));
        }
        break;
    default: abort();
    }
    memcpy(cpu->ymm[dst].b, &out, 16);
}
#endif
