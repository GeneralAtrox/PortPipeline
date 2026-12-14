/* Synthetic PIF transfers and Nead command lists. No cartridge data. */
#include "n64_audio.h"
#include <assert.h>
#include <windows.h>
#include "path_utf8.h"

/* Keep the save round trip inside the test's empty temporary directory. */
int port_move_file(const char *from,const char *to,DWORD flags) {
    return MoveFileExA(from,to,flags);
}

Machine m;
u8 ram[MAX_RAM];
float reverb_gain(void) { return 1; }
float voice_gain(u32 state) { (void)state; return 1; }

static u8 pak(int write,u16 addr,u8 value) {
    memset(ram,0,64);
    ram[0]=write?35:3;
    ram[1]=write?1:33;
    ram[2]=write?3:2;
    put16(ram+3,addr);
    if (write) memset(ram+5,value,32);
    ram[38]=254;
    ram[63]=1;
    si_dma(0);
    si_dma(1);
    assert(!(ram[1]&128));
    if (!write) for (int i=0;i<32;i++) assert(ram[5+i]==value);
    return ram[37];
}

static void accessories(void) {
    m.connected=1;
    pak_format();
    assert(!memcmp(m.pak[0]+32,m.pak[0]+96,32));
    assert(!memcmp(m.pak[0]+256,m.pak[0]+512,256));
    assert(m.pak[0][257]==0x71);
    u8 crc=pak(1,0x7fe0,0xa5);
    assert((m.dirty&2) && crc==pak(0,0x7fe0,0xa5));
    pak(1,0x8000,0x80);
    pak(0,0x8000,0);
    m.rumble=1;
    pak(1,0x8000,0xfe);
    pak(0,0x8000,0);
    pak(1,0x8000,0x80);
    pak(0,0x8000,0x80);
    pak(1,0xc000,1);
    assert(m.motor==1);
    pak(1,0xc000,0);
    assert(!m.motor);
    m.rumble=0;
    assert(save_flush("roundtrip"));
    memset(m.pak,0,sizeof(m.pak));
    save_load("roundtrip");
    pak(0,0x7fe0,0xa5);
}

static void stereo(void) {
    static const u32 commands[]={
        0x14010100,0x100,       /* left */
        0x14010200,0x110,       /* right */
        0x08000000,0x03000010,  /* output and byte count */
        0x0d000000,0x01000200,
        0x15020300,0x200
    };
    for (u32 i=0;i<sizeof(commands)/4;i++) put32(ram+4*i,commands[i]);
    for (int i=0;i<8;i++) {
        put16(ram+0x100+2*i,(u16)(i+1));
        put16(ram+0x110+2*i,(u16)(i+100));
    }
    for (nead=1;nead<=2;nead++) {
        memset(ram+0x200,0,32);
        audio_task(0,sizeof(commands));
        for (int i=0;i<8;i++) {
            assert(be16(ram+0x200+4*i)==i+1);
            assert(be16(ram+0x202+4*i)==i+100);
        }
    }
}
int main(void) {
    m.ram_size=MAX_RAM/2;
    accessories();
    stereo();
    return 0;
}
