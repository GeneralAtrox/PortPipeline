/* Real Win64 reservations. Two writable extents, a read-only page,
   a reserved hole and a driver-shared allocation. */
#include "rewind64.h"
#include "space.h"

static u64 big_gpu(Machine *m){(void)m;return (5ull<<30)+73;}
static u64 overflow_gpu(Machine *m){(void)m;return UINT64_MAX;}
static void verify_range(const u8 *p,u64 size,u64 marker,u64 value)
{
    static const u8 zero[65536]={0};
    for(u64 i=0;i<size;i+=sizeof zero){
        if(i==marker){
            assert(!memcmp(p+i,&value,8));
            assert(!memcmp(p+i+8,zero,sizeof zero-8));
        }else assert(!memcmp(p+i,zero,sizeof zero));
    }
}

static void wide_test(Machine *m)
{
    WHistory history={0};
    u64 cold=2432ull<<20,hot=128ull<<20,offset=hot-65536;
    u64 base=VSPACE64,high=base+(6ull<<30),key=w_alloc(m,8);
    assert(CORE("VirtualAlloc",base,7ull<<30,MEM_RESERVE,PAGE_READWRITE)==base);
    assert(CORE("VirtualAlloc",base,cold,MEM_COMMIT,PAGE_READWRITE)==base);
    assert(CORE("VirtualAlloc",high,hot,MEM_COMMIT,PAGE_READWRITE)==high);
    PUT(base+cold-65536,8,0x123456789abcdef0ull);
    assert(CORE("VirtualProtect",base,4096,PAGE_READONLY,key));
    u64 shared=w_space_map(m,65536);
    assert(shared>high && !w_try_ptr(m,base+cold,1,0));
    PUT(shared,8,77);PUT(high+offset,8,18);
    u64 committed=w_space_committed(m),size=w_size64(m);
    assert(committed==(2560ull<<20)+65536 && size>committed && size<committed+(16ull<<20));
    m->gpu_size=big_gpu;
    assert(w_size64(m)==size+big_gpu(m) && !w_size(m));
    m->gpu_size=overflow_gpu;assert(!w_size64(m));m->gpu_size=NULL;
    double start=now();
    WPoint *first=w_point_capture(m,&history);
    double full=now()-start;
    assert(first && first->length==size && history.bytes<(16ull<<20));
    u64 *header=(u64 *)history.stage;
    assert(header[1]>0x80000000ull && header[2]==size && header[3]==size);
    assert(!w_restore(m,history.stage,size-1));
    header[1]=UINT64_MAX;
    assert(!w_restore(m,history.stage,size));
    header[1]=32+w_space_bytes(m->vspace);
    u64 *run=(u64 *)(history.stage+48+sizeof(SpaceRegion)*m->vspace->count);
    u64 saved=run[1];run[1]=UINT64_MAX;
    assert(!w_restore(m,history.stage,size) && GET(shared,8)==77);run[1]=saved;
    u64 initial=history.bytes;
    WPoint *last=NULL;
    double total=0;
    unsigned fast=0;
    for(u64 j=1;j<=32;j++){
        PUT(high+offset,8,18+j);
        PUT(key,8,j);
        PUT(shared,8,77+j);
        /* A driver can write without leaving a CPU write-watch mark. */
        assert(!ResetWriteWatch(M(shared,1),65536));
        start=now();
        WPoint *p=w_point_capture(m,&history);
        double elapsed=now()-start;
        total+=elapsed;fast+=elapsed<1;
        assert(p && p->length==size);
        w_point_release(&history,last);last=p;
    }
    assert(history.bytes-initial<(2ull<<20));
    printf("wide committed %llu raw %llu first %llu delta %llu baseline %.3f ms incremental %.4f ms %u/32 under 1 ms\n",
           committed,size,initial,history.bytes-initial,full,total/32,fast);
    assert(CORE("VirtualFree",high,hot,MEM_DECOMMIT,0));
    assert(CORE("VirtualAlloc",high,hot,MEM_COMMIT,PAGE_READWRITE)==high);
    assert(!GET(high+offset,8));
    w_space_unmap(m,shared);
    assert(CORE("VirtualFree",base,0,MEM_RELEASE,0) && !w_space_committed(m));
    FILE *f=fopen("wide.bin","wb");assert(f);
    for(int pass=0;pass<2;pass++){
        start=now();
        assert(w_point_restore(m,&history,pass?first:last));
        printf("wide restore %.3f ms\n",now()-start);
        assert(w_space_committed(m)==committed && !w_try_ptr(m,base,1,1));
        assert(!w_try_ptr(m,base+cold,1,0) && GET(shared,8)==(pass?77:109));
        assert(GET(key,8)==(pass?PAGE_READWRITE:32));
        verify_range(R(base,cold),cold,cold-65536,0x123456789abcdef0ull);
        verify_range(R(high,hot),hot,offset,pass?18:50);
        verify_range(R(shared,65536),65536,0,pass?77:109);
        /* Canonical sparse stream for the cross-compiler byte comparison. */
        WPoint *p=pass?first:last;
        for(u64 i=0;i<p->count;i++) if(p->blocks[i]){
            u64 n=min((u64)W_BLOCK,size-(i<<16));
            assert(fwrite(&i,8,1,f)==1 && fwrite(p->blocks[i]->data,1,n,f)==n);
        }
    }
    assert(!fclose(f));
    w_point_release(&history,first);w_point_release(&history,last);
    assert(!history.bytes && !history.points);
    w_history_clear(&history);
}
