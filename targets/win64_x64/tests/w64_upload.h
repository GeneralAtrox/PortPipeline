/* A real WARP queue with an empty closed list isolates submission overhead.
   Fence waits, shadow writes and validation are outside the QPC interval. */
static Object *constant_buffer(Machine *m)
{
    for(UINT i=0;i<state(m)->high;i++){
        Object *o=at(m,i);
        if(o && o->kind==RESOURCE && o->res.maps && o->res.desc.Width==(64ull<<20)) return o;
    }
    abort();
}
static void shared_edges(Machine *m)
{
    /* Two persistent shadows share an allocator page. A nested Unmap
       publishes one byte. Both remaining stores must reach the GPU. */
    Object *buffers[2]={0};
    u64 raw=w_alloc(m,8192),page=(raw+4095)&~4095ull;
    D3D12_RANGE empty={0,0},one={20,21};
    u64 arg=w_copy(m,&empty,sizeof empty);
    assert(raw && arg);
    m->cpu.rdx=0;m->cpu.r8=arg;m->cpu.r9=0;
    for(UINT j=0;j<2;j++){
        Object *o=buffers[j]=d12_new(m,RESOURCE);
        assert(o);
        o->res.desc=constant_buffer(m)->res.desc;
        o->res.desc.Width=512;
        o->res.mem=constant_buffer(m)->res.mem;
        o->value=D3D12_RESOURCE_STATE_GENERIC_READ;
        assert(SUCCEEDED(d12_build(m,o)));
        o->res.shadow=page+512*j;
        assert(!d12_resource(m,o,8));
    }
    assert(!d12_resource(m,buffers[0],8));
    PUT(page+20,1,9);PUT(page+37,1,17);PUT(page+549,1,33);
    memcpy(M(arg,sizeof one),&one,sizeof one);
    assert(!d12_resource(m,buffers[0],9) && buffers[0]->res.maps==1);
    assert(d12_flush(m,1));
    for(UINT j=0;j<2;j++){
        Object *o=buffers[j];
        u8 *bytes=NULL;
        assert(SUCCEEDED(ID3D12Resource_Map(RES(o->va),0,NULL,(void **)&bytes)));
        assert(bytes[37]==(j?33:17) && (j || bytes[20]==9));
        ID3D12Resource_Unmap(RES(o->va),0,&empty);
        memcpy(M(arg,sizeof empty),&empty,sizeof empty);
        assert(!d12_resource(m,o,9));
        o->res.shadow=0;
        d12_drop(m,o->va);
    }
    w_free(m,arg);w_free(m,raw);
}
static void uploads(Machine *m)
{
    Renderer *h=renderer(m);
    Object *cb=constant_buffer(m);
    shared_edges(m);
    Object *queue=d12_new(m,QUEUE),*alloc=d12_new(m,ALLOC),*list=d12_new(m,LIST);
    assert(queue && alloc && list);
    list->parent=hold(m,alloc->va);
    assert(SUCCEEDED(d12_build(m,queue)) && SUCCEEDED(d12_build(m,alloc)));
    assert(SUCCEEDED(d12_build(m,list)) && !d12_list(m,list,9));
    u64 arg=w_copy(m,&list->va,8);
    m->cpu.rdx=1;m->cpu.r8=arg;
    u64 base=(cb->res.shadow+8191)&~4095ull;
    LARGE_INTEGER hz,start,end;
    QueryPerformanceFrequency(&hz);
    assert(d12_flush(m,1)); /* exclude setup of adjacent guest allocations */
    for(UINT width=256;width<=4096;width*=16){
        LONGLONG elapsed=0;
        u64 inspected=0,copied=0;
        for(UINT j=0;j<34;j++){
            u64 a=base+4096ull*((j*487)%16000);
            memset(M(a,width),(int)(j+1+width/256),width);
            h->inspected=h->copied=0;
            QueryPerformanceCounter(&start);
            assert(!d12_queue(m,queue,10));
            QueryPerformanceCounter(&end);
            assert(SUCCEEDED(d12_wait(m,HOST(queue->va,QUEUE))));
            if(j>=2){
                elapsed+=end.QuadPart-start.QuadPart;
                inspected+=h->inspected;copied+=h->copied;
            }
            assert(h->copied==width && h->inspected==4096);
            D3D12_RANGE range={a-cb->res.shadow,a-cb->res.shadow+width},empty={0,0};
            u8 *bytes=NULL;
            assert(SUCCEEDED(ID3D12Resource_Map(RES(cb->va),0,&range,(void **)&bytes)));
            assert(!memcmp(bytes+range.Begin,R(a,width),width));
            ID3D12Resource_Unmap(RES(cb->va),0,&empty);
        }
        printf("upload %u bytes %.3f us/submit inspected %llu copied %llu\n",
               width,1e6*(double)elapsed/(32.0*(double)hz.QuadPart),inspected/32,copied/32);
    }
    h->inspected=h->copied=0;
    assert(d12_flush(m,1) && !h->copied && !h->inspected);
    w_free(m,arg);d12_drop(m,list->va);d12_drop(m,alloc->va);d12_drop(m,queue->va);
}
static void checkpoint_upload(Machine *m,u8 *snap,u32 length)
{
    u64 addr=(constant_buffer(m)->res.shadow+16383)&~4095ull;
    assert(w_checkpoint(m,snap,0));
    memset(M(addr,4096),0x52,4096);
    assert(d12_flush(m,1)); /* submission consumed the arena mark */
    memset(M(addr+8190,256),0x73,256);
    assert(w_checkpoint(m,snap,1)); /* pending unsubmitted write across pages */
    assert(d12_flush(m,1) && GET(addr,1)==0x52);
    memset(M(addr,12288),0x21,12288);
    assert(w_restore(m,snap,length) && GET(addr,1)==0x52 && GET(addr+8190,1)==0x73);
    u8 *again=malloc(length);
    assert(again && w_checkpoint(m,again,0) && !memcmp(snap,again,length));
    free(again);
    assert(d12_flush(m,1) && renderer(m)->copied==256);
}
