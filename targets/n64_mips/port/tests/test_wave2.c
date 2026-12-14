/* Synthetic PI, FlashRAM, mapped execution and packed audio checks.
 * Run in a disposable working directory. No cartridge is required. */
#include "n64_audio.h"
#include <assert.h>

Machine m;
u8 ram[MAX_RAM],*rom;
u32 rom_size;
float voice_gain(u32 state) { (void)state; return 1; }
float reverb_gain(void) { return 1; }

static void dma(u32 offset,u32 length,int write) {
    m.mi[2]=0;
    m.pi[0]=0x200;
    m.pi[1]=0x08000000+offset;
    pi_dma(length-1,write);
    assert(m.mi[2]&PI);
}
static void storage(void) {
    cart_storage=SRAM_BYTES;
    put32(ram+0x200,0x10203040);
    dma(SRAM_BYTES-4,4,1);
    assert(m.dirty==4 && !m.pi[4]);
    assert(save_flush("probe") && !m.dirty);
    memset(m.storage,0,sizeof(m.storage));
    save_load("probe");
    put32(ram+0x200,0);
    dma(SRAM_BYTES-4,4,0);
    assert(be32(ram+0x200)==0x10203040);
    dma(SRAM_BYTES-2,4,1);
    assert((m.pi[4]&4) && !m.dirty);
    m.pi[4]=0;

    cart_storage=FLASH_BYTES;
    memset(ram+0x200,0x69,128);
    flash_command(0xb4000000);
    dma(0,128,1);
    assert(!m.dirty);
    flash_command(0xa50003ff);
    flash_command(0xd2000000);
    assert(m.dirty==4 && save_flush("probe"));
    memset(m.storage,0,sizeof(m.storage));
    save_load("probe");
    flash_command(0xf0000000);
    memset(ram+0x200,0,128);
    dma(1023*64,128,0);
    assert(!m.pi[4] && ram[0x200]==0x69 && ram[0x27f]==0x69);
    flash_command(0x4b0003ff);
    flash_command(0x78000000);
    flash_command(0xd2000000);
    assert(m.storage[FLASH_BYTES-1]==255 && m.storage[FLASH_BYTES-129]==0);
    flash_command(0xe1000000);
    dma(0,8,0);
    assert(be32(ram+0x200)==0x11118001);
}
static void packed_stereo(void) {
    const u32 words[]={0x041704e0,0x1000,0x04170650,0x1200,
                       0x0d000000,0,0x062e0000,0x1400};
    nead=3;
    for (u32 j=0;j<sizeof(words)/4;j++) put32(ram+4*j,words[j]);
    for (u32 j=0;j<184;j++) {
        put16(ram+0x1000+2*j,(u16)(j+1));
        put16(ram+0x1200+2*j,(u16)(400-j));
    }
    audio_task(0,sizeof(words));
    for (u32 j=0;j<184;j++)
        assert(be32(ram+0x1400+4*j)==((j+1)<<16 | (400-j)));
}
int main(void) {
    m.ram_size=MAX_RAM;
    storage();
    packed_stereo();
    tc_cp_write(&m.cpu,10,0xe000e000);
    m.cpu.cp[2]=0x87;
    m.cpu.cp[3]=0x147;
    tc_tlb(&m.cpu,2);
    assert(tc_translate(&m.cpu,0xe000e004,0)==0x2004);
    assert(tc_translate(&m.cpu,0xe000f008,1)==0x5008);
    assert(!m.cpu.fault);
    return 0;
}
