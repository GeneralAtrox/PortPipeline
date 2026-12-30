/* No image required. Independent scalar lane, byte order and phase checks. */
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include "xb_media.h"
#include "xb_clip_plane.h"

#define CHECK(c) do { if (!(c)) { printf("failed at %d\n", __LINE__); return 1; } } while (0)
#define SIZE 65536u
u8 *tc_base;
__declspec(thread) u32 tc_vr[128][4];
int xb_mem_readable(u32 p, u32 n) { return (u64)p+n <= SIZE; }

static u32 bits(float x)
{
    u32 w;
    memcpy(&w, &x, 4);
    return w;
}

static int pixels(void)
{
    /* Every halfword, odd and even means, signed overflow and both clamps. */
    for (u32 x = 0; x < 65536; x += 8) {
        for (u32 i = 0; i < 64; ++i) {
            u32 off = i/8*48 + i%8*2;
            wr16(1024+off, (u16)(x+i%8));
            wr16(2048+off, (u16)((i/8)*9361u));
            wr16(3072+i*2, (u16)(x+i*317u));
        }
        xb_bidir(0,1024,2048,3072,16,0);
        for (u32 i = 0; i < 64; ++i) {
            u32 off = i/8*48 + i%8*2;
            u32 avg = (rd16(1024+off) + rd16(2048+off) + 1u)/2;
            int y = (s16)avg + (s16)rd16(3072+i*2);
            CHECK(rd8(i/8*16+i%8) == (u8)(y < 0 ? 0 : y > 255 ? 255 : y));
            CHECK((u16)(tc_vr[1+i/8][i%8/2] >> (i%2 ? 0 : 16)) == avg);
        }
        for (u32 i = 0; i < 8; ++i) wr16(512+2*i, (u16)(x+i));
        xb_bias(512, 32);
        for (u32 i = 0; i < 8; ++i) {
            int y = (s16)(x+i)+128;
            CHECK(rd16(512+2*i) == (u16)(y > 32767 ? 32767 : y));
        }
        for (u32 i = 0; i < 64; ++i) {
            wr8(2048+i, (u8)(i*3));
            wr16(1024+2*i, (u16)(x+i%8));
        }
        wr32(28,2048);
        wr32(36,8);
        xb_residual(1024,2048,8,0);
        for (u32 i = 0; i < 64; ++i) {
            int y = (s16)(x+i%8)+(int)(i*3);
            CHECK(rd8(2048+i) == (u8)(y < 0 ? 0 : y > 255 ? 255 : y));
        }
    }
    return 0;
}

static int decoder(void)
{
    for (u32 i = 0; i < 65536; ++i) {
        u64 x = 0x9f347bcd104a2001ull*i;
        CHECK(xb_sld(x,i) == ((i&127) >= 64 ? 0 : x << (i&63)));
        CHECK(xb_srd(x,i) == ((i&127) >= 64 ? 0 : x >> (i&63)));
        CHECK(xb_slw(x,i) == (u32)(x << (i&63)));
        u64 raw, left, shifted, got;
        wr64(16,x);
        wr32(24,31);
        u64 result = xb_read_bits(16,i,41,&raw,&left,&shifted,&got);
        CHECK(raw==x && left==31ull-i && rd32(24)==(u32)left);
        CHECK(shifted==xb_sld(x,i) && rd64(16)==shifted);
        CHECK(got==xb_srd(x,64ull-i) && result==41ull+(u32)got);
        u64 v[4];
        for (u32 k = 0; k < 5; ++k) wr16(64+2*k,(u16)(i+k));
        xb_scale_five(68, 130, (u32)x, v, v+1, v+2, v+3);
        for (u32 k = 0; k < 5; ++k) {
            s32 y = (s32)((u64)(s16)(i+k)*x+0x20000) >> 18;
            if (!k) CHECK(rd16(128) == (u16)y);
            else CHECK(v[k-1] == (u64)y);
        }
    }
    for (int i = -3; i <= 3; ++i) for (int j = -3; j <= 3; ++j) for (int k = -3; k <= 3; ++k) {
        wr32(96,(u32)(u16)i*65537u);
        wr32(100,(u32)(u16)j*65537u);
        wr32(104,(u32)(u16)k*65537u);
        int mid = i+j+k-min(min(i,j),k)-max(max(i,j),k);
        for (int count = 0; count <= 3; ++count) {
            xb_motion_vector(0,count);
            CHECK(rd32(80) == (u32)(u16)(count>=2 ? mid : count ? i : 0)*65537u);
        }
    }
    u64 cursor=128,run=0,flags=0,count=9;
    for (u32 i=0;i<8;++i) {
        wr16(128+2*i,(u16)((i<<8) | ((i&1)<<7)));
        wr8(256+i,(u8)(7-i));
        wr8(384+i,(u8)(1u<<i));
    }
    xb_coefficients(&cursor,&run,&flags,&count,123,7,256,384,512);
    CHECK(cursor==144 && run==8 && flags==255 && count==1);
    for (int i=0;i<8;++i) CHECK(rd16(512u+2u*(7u-(u32)i))==(u16)((i*123+7)*(i&1?-1:1)));
    for (u32 i=0;i<144;++i) wr8(1024+i,0);
    for (u32 i=0;i<144;++i) wr8(2048+i,0);
    wr32(1024+32,77);
    wr32(2048+16,99);
    xb_check_rows(1024,2048+128,32);
    CHECK(rd32(32)==7);
    return 0;
}

static int dsp(void)
{
    wr8(52,4);
    wr32(184,1024);
    wrf32(108,0.125f);
    memset(tc_base+1024,0xaa,352);
    CHECK(xb_xma_reset(0,0.5)==3);
    for (u32 i=0;i<3;++i) {
        u32 p=1024+88*i;
        CHECK(rdf32(p+36)==0.125f && rdf32(p+40)==0.125f && rdf32(p+48)==0.5f);
        for(u32 j=0;j<6;++j) CHECK(rd32(p+52+j*4)==0);
    }
    CHECK(rd32(1024+3*88+36)==0xaaaaaaaau);
    if (!xs_fma_ok()) return 0;
    u32 gain[4][4], delta[4], src[12], dst[8];
    for (u32 i=0;i<12;++i) src[i]=2048+1024*i;
    for (u32 i=0;i<8;++i) dst[i]=16384+1024*i;
    for (u32 i=0;i<4;++i) {
        for (u32 j=0;j<4;++j) gain[i][j]=bits((float)(i+1)/16);
        delta[i]=bits(0.25f);
    }
    for (u32 j=0;j<12;++j)
        for (u32 i=0;i<256;++i) wrf32(src[j]+i*4,(float)(j+i)/128);
    CHECK(xb_room_prefix(src,dst,gain[0],gain[1],delta)==31);
    for (u32 j=0;j<4;++j) for (u32 i=0;i<31;++i) for (u32 k=0;k<16;k+=4) {
        u32 off=32*i+k;
        CHECK(rd32(dst[j]+off)==bits(rdf32(src[j]+off)/16));
        CHECK(rd32(dst[j+4]+off)==bits(fmaf(0.125f,rdf32(src[j+4]+off),rdf32(src[j+8]+off)/4)));
    }
    wr32(src[0]+32,0x7fc00001u);
    CHECK(xb_room_prefix(src,dst,gain[0],gain[1],delta)==1);
    for (u32 i=0;i<256;++i) { wrf32(4096+4*i,0.25f); wrf32(8192+4*i,0.5f); }
    CHECK(xb_mix_prefix(4096,8192,delta,gain[0],gain[1],gain[2],gain[3])==15);
    for (u32 i=0;i<240;++i) CHECK(rd32(4096+4*i)==bits(0.25f+(float)(i/4+1)/32));
    CHECK(rd32(4096+960)==bits(0.25f));
    for (u32 i=0;i<4;++i) gain[0][i]=bits(0.5f);
    u32 start[4]={0},end[4],phase[4],result[4];
    for (u32 i=0;i<4;++i) { end[i]=0x40004000; phase[i]=0x40000000u*i; }
    CHECK(!xb_src_interp(result,start,end,phase,gain[0],1));
    for (u32 i=0;i<4;++i) CHECK(result[i]==bits((float)i/16));
    xb_vmx_mode=2;
    CHECK(!xb_mix_prefix(4096,8192,delta,gain[0],gain[1],gain[2],gain[3]));
    xb_vmx_mode=0;
    return 0;
}

static int memory(void)
{
    for (u32 i=0;i<1024;++i) {
        wr8(4096+i,(u8)i);
        wr8(8192+i,(u8)~i);
    }
    CHECK(!xb_swap_prefix(4096,4097,64));
    CHECK(xb_swap_prefix(4096,8192,1024)==1023);
    for (u32 i=0;i<1023;++i) CHECK(rd8(4096+i)==(u8)~i && rd8(8192+i)==(u8)i);
    CHECK(rd8(5119)==255);
    TcArgs a={0};
    u64 result=0;
    a.r[0]=16384;
    a.r[2]=4096;
    CHECK(!ResetWriteWatch(tc_base,SIZE));
    for (u32 i=0;i<6;++i) {
        a.r[1]=i;
        CHECK(xb_clip_plane(&a,&result) && result==16384);
        CHECK(!memcmp(tc_base+16384+0x3230+16*i,tc_base+4096,16));
    }
    CHECK(rd64(16384+48)==0x3f000u);
    a.r[1]=6;
    CHECK(!xb_clip_plane(&a,&result));
    a.r[1]=1;
    a.r[2]=SIZE-15;
    CHECK(!xb_clip_plane(&a,&result));
    void *pages[16];
    ULONG_PTR count=16;
    DWORD granularity;
    CHECK(!GetWriteWatch(0,tc_base,SIZE,pages,&count,&granularity) && count==2);
    return 0;
}

int main(void)
{
    tc_base=VirtualAlloc(NULL,SIZE,MEM_WRITE_WATCH|MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    CHECK(tc_base && !pixels() && !decoder() && !dsp() && !memory());
    printf("Tier 1B kernels passed, FMA=%d\n",xs_fma_ok());
    return 0;
}
