#include "n64.h"
#include <math.h>
/* RSP JPEG task (OSTask type 4), the variant Ocarina of Time and Pokemon
 * Stadium run. The CPU has already entropy-decoded each macroblock into
 * 64 signed coefficients per 8x8 block, in zigzag order. The task's data
 * holds {macroblocks, count, mode, Y table, U table, V table}; mode 2 is
 * 4:2:0 (four luma blocks, 16x16 pixels) and mode 0 is 4:2:2 (two luma
 * blocks, 16x8). Each macroblock is replaced in place by its RGBA5551
 * pixels, 16 per row. Written from the JPEG baseline definition. */
enum { BLOCK=64 };
static const u8 zigzag[BLOCK]={
    0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
static float basis[8][8];
static void idct(const u8 *src,const u8 *table,float out[BLOCK]) {
    float f[BLOCK]={0},row[BLOCK];
    for (int i=0;i<BLOCK;i++)
        f[zigzag[i]]=(float)((s16)be16(src+2*i)*(s16)be16(table+2*i));
    for (int y=0;y<8;y++) for (int x=0;x<8;x++) {
        float s=0;
        for (int u=0;u<8;u++) s+=basis[x][u]*f[y*8+u];
        row[y*8+x]=s;
    }
    for (int y=0;y<8;y++) for (int x=0;x<8;x++) {
        float s=0;
        for (int v=0;v<8;v++) s+=basis[y][v]*row[v*8+x];
        out[y*8+x]=s+128;
    }
}
static int clamp8(float v) { return v<0?0:v>255?255:(int)(v+0.5f); }
void jpeg_task(u32 data,u32 size) {
    const u8 *t=size>=24?span(data|0x80000000u,24):NULL;
    if (!t) return;
    if (basis[0][0]==0)
        for (int x=0;x<8;x++) for (int u=0;u<8;u++)
            basis[x][u]=(u?0.5f:0.35355339f)*cosf((float)((2*x+1)*u)*3.14159265f/16);
    u32 addr=be32(t),count=be32(t+4),mode=be32(t+8);
    const u8 *q[3];
    for (int i=0;i<3;i++) if (!(q[i]=span(be32(t+12+4*i)|0x80000000u,2*BLOCK))) return;
    u32 luma=mode==2?4:2,rows=luma*4,parts=luma+2;
    for (u32 n=0;n<count;n++,addr+=parts*2*BLOCK) {
        u8 *mb=span(addr|0x80000000u,parts*2*BLOCK);
        if (!mb) return;
        float px[6][BLOCK];
        for (u32 b=0;b<parts;b++) idct(mb+b*2*BLOCK,q[b<luma?0:b-luma+1],px[b]);
        for (u32 y=0;y<rows;y++) for (u32 x=0;x<16;x++) {
            float l=px[(y/8)*2+x/8][(y%8)*8+x%8];
            u32 c=(mode==2?y/2:y)*8+x/2;
            float cb=px[luma][c]-128,cr=px[luma+1][c]-128;
            int r=clamp8(l+1.402f*cr),g=clamp8(l-0.344136f*cb-0.714136f*cr),b=clamp8(l+1.772f*cb);
            put16(mb+2*(y*16+x),(u16)((r>>3)<<11|(g>>3)<<6|(b>>3)<<1|1));
        }
    }
}
