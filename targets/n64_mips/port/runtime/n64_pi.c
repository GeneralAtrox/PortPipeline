#include "save_trace.h"
#include "n64.h"

/* PI domain 2. Flash commands select 128-byte pages. The data aperture
 * uses halfword addresses on the original chips and byte addresses on SRAM. */
u32 flash_status(void) {
    switch (m.flash.mode) {
    case 0x78: return 0x11118008;
    case 0xb4: return 0x11118004;
    case 0xf0: return 0x11118004;
    default: return 0x11118001;
    }
}
void flash_command(u32 command) {
    Flash *f=&m.flash;
    switch (command>>24) {
    case 0x4b: case 0xa5: f->page=command&0xffff; break;
    case 0x78: case 0xb4: case 0xe1: case 0xf0: f->mode=command>>24; break;
    case 0xd2:
        if (f->page<FLASH_BYTES/128 && (f->mode==0x78 || f->mode==0xb4)) {
            u8 *page=m.storage+128*f->page;
            if (f->mode==0x78) memset(page,0xff,128);
            else memcpy(page,f->buffer,128);
            SAVE_TRACE("n64", "write", "flash", 5, 0, 128*f->page, 128, "\"guest_pc\":%u", m.cpu.pc);
            m.dirty|=4;
        }
        f->mode=0;
        break;
    }
}
static int transfer(u8 *p,u32 addr,u32 n,int to_cart) {
    if (addr>=0x10000000) {
        u32 src=addr-0x10000000;
        if (to_cart || src>=rom_size || n>rom_size-src) return 0;
        memcpy(p,rom+src,n);
        return 1;
    }
    if (addr<0x08000000 || addr>=0x08020000) return 0;
    addr-=0x08000000;
    if (cart_storage==SRAM_BYTES && addr<SRAM_BYTES && n<=SRAM_BYTES-addr) {
        SAVE_TRACE("n64", to_cart ? "write" : "read", "sram", 4, (u32)(p-ram), addr, n, "\"guest_pc\":%u", m.cpu.pc);
        if (to_cart) { memcpy(m.storage+addr,p,n); m.dirty|=4; }
        else memcpy(p,m.storage+addr,n);
        return 1;
    }
    if (cart_storage!=FLASH_BYTES) return 0;
    if (to_cart) {
        if (m.flash.mode!=0xb4 || n!=128) return 0;
        SAVE_TRACE("n64", "stage", "flash", 5, (u32)(p-ram), addr, n, "\"guest_pc\":%u", m.cpu.pc);
        memcpy(m.flash.buffer,p,n);
    } else if (m.flash.mode==0xf0) {
        if (addr>=FLASH_BYTES/2 || n>FLASH_BYTES-2*addr) return 0;
        memcpy(p,m.storage+2*addr,n);
    } else if (n==8) {
        put32(p,flash_status());
        put32(p+4,0x00c20000);
    } else return 0;
    return 1;
}
void pi_dma(u32 len,int to_cart) {
    u32 n=(len&0xffffff)+1;
    u8 *p=span(m.pi[0]&0xfffffe,n);
    if (!p || !transfer(p,m.pi[1]&0x1ffffffe,n,to_cart)) m.pi[4]|=4;
    m.pi[0]+=n;
    m.pi[1]+=n;
    m.pi_count++;
    m.mi[2]|=PI;
}
