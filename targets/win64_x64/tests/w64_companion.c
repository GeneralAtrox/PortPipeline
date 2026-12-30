/* Only generated synthetic PC entries are callable. */
#include "w64.h"
#include <assert.h>
#include <windows.h>

int main(void)
{
    static Machine storage;
    Machine *m=&storage;
    FILE *file=fopen("image.bin","rb");
    u64 base=program.base;
    assert(file && program.spans && program.spans[0].length);
    assert(!fseek(file,1,SEEK_SET) && !w_load_file(m,&program,file,base));
    rewind(file);
    assert(w_load_file(m,&program,file,base));fclose(file);
    MEMORY_BASIC_INFORMATION info;
    assert(VirtualQuery(m->image+0x10000000,&info,sizeof info) && info.State==MEM_RESERVE);
    assert(!w_try_ptr(m,base+0x10000000,1,0));
    assert(VirtualQuery(m->image+0x30000000,&info,sizeof info) && info.State==MEM_COMMIT);
    assert(VirtualQuery(m->image+0x1000,&info,sizeof info) && info.Protect==PAGE_READONLY);
    u64 x=base+0x38000000,y=x+0x10000;
    u64 data=y+0x2800,code=y+0x1300,high=base+0x37fff000,bss=base+0x30000ffc;
    assert(GET(high,4)==0x11223344 && !GET(bss,8) && GET(data,8)==123);
    assert(GET(y+0x2080,8)==y+0x1100);
    assert(w_lookup(m,x,7)==data && w_lookup(m,y,7)==data && !w_lookup(m,x,6));
    assert(w_lookup(m,x,w_copy(m,"abc",4))==code && w_lookup(m,y,5)==code);
    for(u64 at=base+0x2160;at<=base+0x2260;at+=256){
        assert(GET(at,8)==code && GET(at+8,8)==data);
        assert(w_call(m,GET(at,8),0,0,0,0)==42);
        assert(w_call(m,GET(at+16,8),0,0,0,0)==1);
    }
    assert(w_call(m,w_lookup(m,x,8),0,0,0,0)==1);
    u32 n=w_size(m);
    assert(n && n<6u<<20);
    u8 *a=malloc(n),*b=malloc(n);
    assert(a && b && w_checkpoint(m,a,0));
    PUT(data,8,456);PUT(high,4,99);PUT(bss,8,987);
    assert(w_checkpoint(m,a,1) && w_checkpoint(m,b,0) && !memcmp(a,b,n));
    for(int j=0;j<3;j++){
        PUT(data,8,0);PUT(high,4,0);PUT(bss,8,0);
        assert(w_restore(m,a,n) && GET(bss,8)==987 && GET(high,4)==99 && GET(data,8)==456);
        assert(w_checkpoint(m,b,0) && !memcmp(a,b,n));
    }
    file=fopen("snap.bin","wb");
    assert(file && fwrite(a,1,n,file)==n && !fclose(file));
    free(a);free(b);w_destroy(m);return 0;
}
