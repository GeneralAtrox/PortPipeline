/* Standalone SCU bus test. Compile this file alone with the port's include
 * paths, /W4 /WX and assertions enabled. The test provides its own bus.
 * Nearest existing: sat_gpu_stubs.c exercises graphics, without the SCU. */
#include <assert.h>
#include <stdio.h>
#include "sat_scu.c"
struct SatSt { int load; ScuDsp data; };
static u32 ram[16];
void sat_st(SatSt *io, void *p, u32 len) {
    assert(len == sizeof io->data);
    if (io->load) memcpy(p, &io->data, len);
    else memcpy(&io->data, p, len);
}
int sat_st_loading(const SatSt *io) { return io->load; }
u32 sat_vblank_count(void) { return 0; }
void sat_map(u32 a,u32 b,const char *n,SatRead r,SatWrite w) {
    assert(a == SCU_LO && b == SCU_HI && n && r == scu_read && w == scu_write);
}
void port_log(const char *fmt, ...) { (void)fmt; assert(0); }
u32 rd32(u32 a) {assert(a < sizeof ram); return ram[a/4];}
u32 sat_dma_rd32(u32 a) {return rd32(a);}
void wr32(u32 a,u32 v) {assert(a < sizeof ram); ram[a/4]=v;}
void wr16(u32 a,u16 v) {(void)a; (void)v; assert(0);}
static void put(u32 port, u32 value) {scu_write(SCU_LO+port,4,value);}
static u32 get(u32 port) {return scu_read(SCU_LO+port,4);}
static u32 mvi(u32 dst, u32 value) { return 0x80000000u | (dst << 26) | value; }
int main(void) {
    SatSt state={0};
    const u32 program[]={
        mvi(6, 1), mvi(7, 8), /* RA0=1, WA0=8 */
        0xc0010002, /* DMA 2 words to M0 */
        0x02400000, /* MC0 -> X */
        0x00080000, /* M0 -> Y */
        0x01020000, /* MUL -> P, clear A */
        0x18043109, /* AD2, ALU -> A and MC1 */
        0x00001d00, /* CT1 = 0 */
        0xc0011101, /* DMA 1 word from M1 */
        0xd000000c, /* delayed jump */
        mvi(2, 5), /* 5 -> MC2 */
        mvi(2, 7), /* skipped */
        0xf8000000  /* ENDI */
    };
    sat_scu_init();
    ram[1]=6; ram[2]=(u32)-7;
    put(0x80,0x8000);
    for (size_t k=0;k<sizeof program/sizeof *program;k++) put(0x84,program[k]);
    sat_scu_dsp_state(&state);
    sat_scu_init();
    state.load=1;
    sat_scu_dsp_state(&state);
    put(0x80,0x18000);
    assert(ram[8]==(u32)-42);
    assert(get(0xa4)==32);
    assert((get(0x80)&(DSP_E|DSP_S))==(DSP_E|DSP_S));
    assert(!(get(0x80)&DSP_E));
    put(0x88,128);
    assert(get(0x8c)==5 && get(0x8c)==0);
    sat_scu_dsp_state(NULL);
    put(0x88,128);
    assert(get(0x8c)==0);
    put(0x80,0x8000);
    put(0x84,mvi(10, 2)); /* LOP = 2 */
    put(0x84,0xe8000000); /* LPS */
    put(0x84,mvi(3, 9)); /* 9 -> MC3 */
    put(0x84,0xf0000000);
    put(0x80,0x18000);
    put(0x88,192);
    for(int j=0;j<3;j++) assert(get(0x8c)==9);
    assert(get(0x8c)==0);
    puts("PASS SCU DSP host, DMA, signed multiply, delay slot, end IRQ, state, loop");
    return 0;
}
