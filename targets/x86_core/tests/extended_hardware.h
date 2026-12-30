/* Additional rows for integer_hardware.c. Never expose an uncontrolled
 * flags word to POPF or use the temporary guest stack across a call. */
static u32 random_word(void)
{
    static u32 seed=956;
    seed^=seed<<13;
    seed^=seed>>17;
    seed^=seed<<5;
    return seed;
}

static void extended(const Op *op)
{
    static const int delta[]={-4,-2,-1,0,1,2,4,64};
    static const u32 fp[]={0,1,0x80000000,0x80800000,0x7f7fffff,0x7f800000,0xff800000,
                          0x7fc12345,0xffa34567,0xfffc0000,0x3fc00000,0xc0200000,0x3fe00000,~0u,2,3};
    State s={0};
    s.si=addr(64); s.di=addr(128);
    s.sp=addr(160); s.bp=addr(224);
    s.restore=_mm_getcsr();
    for (u32 i=0;i<sizeof(s.mem);++i) s.mem[i]=(u8)(i*173+51);
    if (op->kind==VECTOR) {
        for (u32 i=0;i<2048;++i) {
            s.a=edge[i%16]; s.b=~s.a; s.c=0xabcddcba;
            s.flags=flags(i%128);
            s.mx=0x1f80u|((i&3u)<<13)|((i&4u)<<4)|((i&8u)<<12);
            for (u32 j=0;j<3;++j) for (u32 k=0;k<8;++k) {
                u32 idx=(i/16+3*j+5*k)%16;
                s.y[j][k]=i<256 ? fp[idx] : i<512 ? edge[idx] : random_word();
            }
            memcpy(s.mem+64,s.y[1],32);
            compare(op,&s);
        }
    } else if (op->kind==OVERLAP) {
        for (u32 i=0;i<_countof(delta);i++) for (u32 j=0;j<16;j++) for (u32 k=0;k<128;k++) {
            s.pad=(u32)delta[i]; s.di=s.si+s.pad;
            s.flags=flags(k);
            s.c=j%4==3 ? 7 : j%4;
            s.a=edge[(k+j)%16];
            for (u32 n=0;n<sizeof(s.mem);++n) s.mem[n]=(u8)(s.a>>(8*(n%4)));
            if (j&4) memset(s.mem, (int)(u8)s.a, sizeof(s.mem));
            if (j&8) { s.mem[129]^=0x80; s.mem[127]^=1; s.mem[132]^=0xff; }
            if (s.pad==64 && (j==7 || j==15)) {
                /* Stop after two comparisons in either direction at all widths.
                 * REPE sees a mismatch, REPNE sees its first match. */
                u32 width=(op->imm&1) ? (strstr(op->name,"66") ? 2 : 4) : 1;
                u32 next=(s.flags&1024) ? 128-width : 128+width;
                for (u32 n=0;n<sizeof(s.mem);n+=width) memcpy(s.mem+n,&s.a,width);
                s.mem[(j==7 ? next : 128)+width-1]^=0x80;
            }
            compare(op,&s);
        }
    } else if (op->kind==DECIMAL_OP) {
        for (u32 i=0;i<65536;++i) for (u32 j=0;j<4;++j) {
            s.a=0xedcb0000u|i;
            s.flags=flags((i&122u)|(j&1u)|((j&2u)<<1));
            compare(op,&s);
        }
    } else {
        for (u32 k=0;k<128;k++) for (u32 j=0;j<16;j++) {
            u32 word=flags(127-k)|0x202u;
            memcpy(s.mem+160,&word,4);
            s.a=op->kind==CPUID_OP ? j : 0x12345678;
            s.c=op->kind==SHORT_REP ? j<<16 : op->kind==CPUID_OP ? 0 : edge[j];
            s.b=~s.c; s.d=j; s.flags=flags(k);
            compare(op,&s);
        }
    }
}

typedef struct { u32 a,c,si,di,f; u8 mem[256]; } Row;
static int software(void)
{
    FILE *f=NULL;
    u32 i,n=0,strings=0,errors=0;
    if (fopen_s(&f,"software.bin","rb") || !f) return 0;
    low_memory=1;
    while (fread(&i,4,1,f)==1) {
        XbCpu c={0};
        if (i>=_countof(soft)) abort();
        bad_address=0;
        if (i<4) {
            u32 in[5],out[5],zero[4]={0},src=i%2==0;
            if (fread(in,sizeof(in),1,f)!=1 || fread(out,sizeof(out),1,f)!=1) abort();
            c.mxcsr=in[0];
            memcpy(c.xmm[src],in+1,16);
            memset(c.ymm_hi[0],0xff,16);
            soft[i](&c);
            if (c.mxcsr!=out[0] || memcmp(c.xmm[0],out+1,16) || memcmp(c.ymm_hi[0],zero,16)) ++errors;
            ++n;
        } else {
            Row in,out;
            if (fread(&in,sizeof(in),1,f)!=1 || fread(&out,sizeof(out),1,f)!=1) abort();
            c.eax=in.a; c.ecx=in.c; c.esi=in.si; c.edi=in.di;
            c.cf=in.f&1; c.pf=in.f>>2&1; c.af=in.f>>4&1; c.zf=in.f>>6&1;
            c.sf=in.f>>7&1; c.df=in.f>>10&1; c.of=in.f>>11&1;
            memcpy(actual.mem,in.mem,256);
            soft[i](&c);
            in.a=c.eax; in.c=c.ecx; in.si=c.esi; in.di=c.edi;
            in.f=c.cf|(c.pf<<2)|(c.af<<4)|(c.zf<<6)|(c.sf<<7)|(c.df<<10)|(c.of<<11);
            memcpy(in.mem,actual.mem,256);
            if (bad_address || memcmp(&out,&in,sizeof(in))) ++errors;
            ++strings;
        }
    }
    fclose(f);
    printf("xbref EVEX=%u addr16=%u mismatches=%u\n",n,strings,errors);
    return n==4096 && strings==45*128 && errors==0;
}
