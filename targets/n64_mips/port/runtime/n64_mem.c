#include "save_trace.h"
#include "n64.h"
#include "cart.h"
#include "region_guard.h"
Machine m;
u8 ram[MAX_RAM], *rom;
u32 rom_size;
u8 *g_n64_rlut[1<<20], *g_n64_wlut[1<<20];

void n64_map(void) {
    memset(g_n64_rlut,0,sizeof(g_n64_rlut));
    memset(g_n64_wlut,0,sizeof(g_n64_wlut));
    for (u32 base=0x80000;base<=0xa0000;base+=0x20000) {
        for (u32 i=0;i<m.ram_size/4096;i++)
            g_n64_rlut[base+i]=g_n64_wlut[base+i]=ram+4096*i;
        for (u32 i=0;i<rom_size/4096;i++)
            g_n64_rlut[base+0x10000+i]=rom+4096*i;
    }
}

/* Match tools/n64rom.py. A filename says nothing about the byte order. */
static int normalize(u8 *data,u32 length) {
    u32 magic=be32(data);
    if (magic==0x80371240u) return 1;
    if (magic!=0x37804012u && magic!=0x40123780u) return 0;
    u32 mask=magic==0x37804012u?1u:3u;
    for (u32 i=0;i<length;i+=4) {
        u8 word[4];
        memcpy(word,data+i,4);
        for (u32 j=0;j<4;j++) data[i+j]=word[j^mask];
    }
    return 1;
}

int n64_load_cart(const char *path,u8 **data,u32 *length) {
    FILE *f=port_fopen(path,"rb");
    if (!f) return port_media_fail(4,"Cannot open cartridge %s.",path);
    long n=fseek(f,0,SEEK_END)?-1:ftell(f);
    if (n<0 || fseek(f,0,SEEK_SET)) {
        fclose(f);
        return port_media_fail(4,"Cannot read cartridge %s.",path);
    }
    if (n<0x101000 || n>0xfc00000 || (n&3)) {
        fclose(f);
        return port_media_fail(5,"Invalid N64 cartridge size for %s.",path);
    }
    u8 *buf=malloc((size_t)n);
    int ok=buf && fread(buf,1,(size_t)n,f)==(size_t)n;
    fclose(f);
    if (!ok) {
        free(buf);
        return port_media_fail(4,"Cannot read cartridge %s.",path);
    }
    int code=normalize(buf,(u32)n)?n64_verify_cart(buf,(u32)n):
        port_media_fail(5,"%s is not a z64, v64 or n64 cartridge.",path);
    if (code) {
        free(buf);
        return code;
    }
    *data=buf;
    *length=(u32)n;
    return 0;
}

int n64_boot(const char *path,u32 size) {
    if (size!=MAX_RAM && size!=MAX_RAM/2) return port_media_fail(1,"Invalid N64 RAM size.");
    u8 *buf;
    int status=n64_load_cart(path,&buf,&rom_size);
    if (status) return status;
    free(rom);
    rom=buf;
    memset(&m,0,sizeof(m));
    memset(ram,0,size);
    m.ram_size=size;
    n64_map();
    Cpu *c=&m.cpu;
    c->pc=CART_ENTRY;
    u8 *code=span(c->pc,0x100000);
    if (!code) return port_media_fail(1,"Invalid N64 entry point.");
    memcpy(code,rom+4096,0x100000);
    c->r[20]=1;
    c->r[22]=CART_SEED;
    c->r[29]=sx(0xa4001ff0);
    c->r[31]=sx(0xa4001550);
    c->cp[12]=0x34000000;
    c->cp[15]=0xb22;
    c->cp[16]=0x7006e463;
    c->cp[1]=31;
    put32(ram+0x300,1);
    put32(ram+0x308,0xb0000000);
    put32(ram+CART_MEMSIZE_OFFSET,size);
    m.next_vi=VI_PERIOD;
    m.compare=1ull<<32;
    m.mi[1]=0x02020102;
    m.sp[4]=1;
    /* IPL3 leaves these RSP memory words behind. Banjo-Kazooie checks both
     * before its first task and stalls graphics if either differs. */
    put32(m.dmem,0xffffffffu);
    put32(m.dmem+0x1000,0x17d7u);
    /* The 6103 IPL3 also leaves these RDRAM words. Banjo-Kazooie compares
     * them and shrinks its player and alters physics when they differ. */
#if CART_SEED==0x78
    put32(ram+0x1d8,0xac2b0010u);
    put32(ram+0x238,0x10000003u);
    put32(ram+0x310,0x17d7u);
#endif
    m.connected=1;
    pak_format();
    m.ee_size=CART_EEPROM;
    cart_storage=CART_STORAGE;
    cart_pak=CART_PAK;
    if (cart_storage==FLASH_BYTES) memset(m.storage,0xff,FLASH_BYTES);
    return 0;
}

static u8 *slow(Cpu *c,u32 *a,u32 n,int store) {
    *a=tc_translate(c,*a,store);
    if (c->fault) return NULL;
    if (cart_storage==SRAM_BYTES && *a>=0x08000000 && *a-0x08000000<=SRAM_BYTES-n) {
        if (store) SAVE_TRACE("n64", "write", "sram", 4, *a, *a-0x08000000, n, "\"guest_pc\":%u", c->pc);
        if (store) m.dirty|=4;
        return m.storage+(*a-0x08000000);
    }
    if (*a>=0x4000000 && *a<=0x4002000-n) return m.dmem+(*a&8191);
    if (*a>=0x1fc007c0 && *a<=0x1fc00800-n) return m.pif+(*a&63);
    if (!store && *a>=0x10000000 && *a-0x10000000<=rom_size-n) return rom+(*a-0x10000000);
    return span(*a,n);
}
u64 rd(Cpu *c,u32 a,u32 n) {
    u8 *p=g_n64_rlut[a>>12];
    if (p && (a&4095)<=4096-n) p+=a&4095;
    else p=slow(c,&a,n,0);
    if (!p) return c->fault ? 0 : rcp_read(a);
    if (n==4) return be32(p);
    if (n==2) return be16(p);
    if (n==1) return *p;
    return ((u64)be32(p)<<32)|be32(p+4);
}
void wr(Cpu *c,u32 a,u32 n,u64 v) {
    u8 *p=g_n64_wlut[a>>12];
    if (p && (a&4095)<=4096-n) p+=a&4095;
    else p=slow(c,&a,n,1);
    if (!p) { if (!c->fault) rcp_write(a,(u32)v); return; }
    if (n==1) *p=(u8)v;
    else if (n==2) put16(p,(u16)v);
    else if (n==4) put32(p,(u32)v);
    else { put32(p,(u32)(v>>32)); put32(p+4,(u32)v); }
}
u64 reserve(Cpu *c,u32 a,u32 n) {
    c->reserved=a;
    u64 v=rd(c,a,n);
    return n==4?sx(v):v;
}
u64 conditional(Cpu *c,u32 a,u32 n,u64 b) {
    int ok=c->reserved==a;
    c->reserved=UINT32_MAX;
    if (ok) wr(c,a,n,b);
    return (u64)ok;
}
