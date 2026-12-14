#include "n64.h"
#include "cart.h"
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

int n64_boot(const char *path,u32 size) {
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    fseek(f,0,SEEK_END);
    long n=ftell(f);
    rewind(f);
    if (n<0x101000 || n>0xfc00000 || (size!=MAX_RAM && size!=MAX_RAM/2)) {
        fclose(f);
        return 0;
    }
    free(rom);
    rom_size=(u32)n;
    rom=malloc(rom_size);
    int ok=rom && fread(rom,1,rom_size,f)==rom_size && be32(rom)==0x80371240;
    fclose(f);
    if (!ok) return 0;
    memset(&m,0,sizeof(m));
    memset(ram,0,size);
    m.ram_size=size;
    n64_map();
    Cpu *c=&m.cpu;
    c->pc=CART_ENTRY;
    u8 *code=span(c->pc,0x100000);
    if (!code) return 0;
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
    return 1;
}

static u8 *slow(Cpu *c,u32 *a,u32 n,int store) {
    *a=tc_translate(c,*a,store);
    if (c->fault) return NULL;
    if (cart_storage==SRAM_BYTES && *a>=0x08000000 && *a-0x08000000<=SRAM_BYTES-n) {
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
