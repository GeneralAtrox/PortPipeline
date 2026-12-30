#include "save_trace.h"
#include "n64.h"
#include <windows.h>
#include "path_utf8.h"

u32 cart_storage, cart_pak=1;

/* A fresh one-bank Controller Pak has four redundant ID blocks and
 * two copies of the page allocation table. Pages 0..4 are reserved. */
void pak_format(void) {
    static const int id_pages[]={1,3,4,6};
    for (u32 ch=0;ch<4;ch++) {
        u8 *pak=m.pak[ch],id[32]={0};
        put32(id+8,0x4e363400+ch);
        put16(id+24,1);
        id[26]=1;
        u32 sum=0;
        for (int j=0;j<28;j+=2) sum+=be16(id+j);
        put16(id+28,(u16)sum);
        put16(id+30,(u16)(14*65535-sum));
        for (int j=0;j<4;j++) memcpy(pak+32*id_pages[j],id,sizeof(id));
        for (int j=5;j<128;j++) put16(pak+256+2*j,3);
        pak[257]=(123*3)&255;
        memcpy(pak+512,pak+256,256);
    }
}

static int persist(const char *path,const char *suffix,void *data,u32 size,int load) {
    char file[1024],tmp[1032];
    if (snprintf(file,sizeof(file),"%s%s",path,suffix)>=(int)sizeof(file)) return 0;
    snprintf(tmp,sizeof(tmp),"%s.tmp",file);
    FILE *f=fopen(load?file:tmp,load?"rb":"wb");
    if (!f) return 0;
    int ok;
    if (load) {
        fseek(f,0,SEEK_END);
        ok=ftell(f)==(long)size;
        rewind(f);
        if (ok) ok=fread(data,1,size,f)==size;
    } else ok=fwrite(data,1,size,f)==size;
    if (fclose(f) || !ok) return 0;
    SAVE_TRACE("n64", load ? "load" : "flush", suffix, 4, 0, 0, size, "");
    return load || port_move_file(tmp,file,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
void save_load(const char *path) {
    if (cart_storage && persist(path,cart_storage==SRAM_BYTES?".sra":".fla",m.storage,cart_storage,1))
        printf("Loaded %u cartridge save bytes\n",cart_storage);
    if (m.ee_size && persist(path,".eep",m.eeprom,m.ee_size,1)) printf("Loaded %u EEPROM bytes\n",m.ee_size);
    persist(path,".mpk",m.pak,sizeof(m.pak),1);
}
int save_flush(const char *path) {
    if ((m.dirty&4) && !persist(path,cart_storage==SRAM_BYTES?".sra":".fla",m.storage,cart_storage,0)) return 0;
    if ((m.dirty&1) && !persist(path,".eep",m.eeprom,m.ee_size,0)) return 0;
    if ((m.dirty&2) && !persist(path,".mpk",m.pak,sizeof(m.pak),0)) return 0;
    m.dirty=0;
    return 1;
}
