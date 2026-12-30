/* Two distinct rendered backbuffers, WARP on both sides of the shared
   fence. Record the D3D11 consumer's pixels, not just the D3D12 source. */
enum { SAMPLES=120, PIXELS=32*24 };
static ID3D11Texture2D *shots[SAMPLES];
static unsigned taken;

static void consume_frame(Machine *m,void *texture)
{
    assert(!locked && taken<SAMPLES && texture==renderer(m)->shared);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)shots[taken++],(ID3D11Resource *)texture);
}
static void async_frame(Machine *m)
{
    u64 saved=m->cpu.r8;m->cpu.r8=0;
    assert(!d12_gi(m,obj(m,state(m)->one[CHAIN]),8));m->cpu.r8=saved;
}
/* Pre-E1 interactive reference. Complete both queue waits on the CPU. */
static void serial_frame(Machine *m)
{
    State *s=state(m);
    Renderer *h=renderer(m);
    Flight *f=h->ring;
    ID3D12CommandQueue *q=HOST(obj(m,s->one[CHAIN])->parent,QUEUE);
    ID3D12Resource *back=RES(s->back[s->index]);
    assert(SUCCEEDED(d12_begin(m)));
    d12_barrier(h->cmd,back,0,0,D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyResource(h->cmd,f->frame,back);
    d12_barrier(h->cmd,back,0,D3D12_RESOURCE_STATE_COPY_SOURCE,0);
    assert(SUCCEEDED(d12_end(m,q)));
    h->shared=f->shared;
    consume_frame(m,h->shared);
    assert(SUCCEEDED(ID3D11DeviceContext4_Signal(h->ctx,f->done,++f->ticket)));
    ID3D11DeviceContext4_Flush(h->ctx);
    assert(SUCCEEDED(ID3D12Fence_SetEventOnCompletion(f->sync,f->ticket,NULL)));
    s->index=(s->index+1)%2;
}

static double batch(Machine *m,int serial,u32 *out)
{
    LARGE_INTEGER begin,end,freq;
    taken=0;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&begin);
    u32 start=m->d.ms;
    for(int i=0;i<SAMPLES;i++){
        if(serial) serial_frame(m);
        else{
            m->d.ms+=1;
            async_frame(m);
            if(i%3==2) assert(m->d.ms==start+50*((u32)i+1)/3);
        }
    }
    assert(taken==SAMPLES && SUCCEEDED(d12_drain(m)));
    QueryPerformanceCounter(&end);
    for(int i=0;i<SAMPLES;i++){
        D3D11_MAPPED_SUBRESOURCE map;
        ID3D11Resource *tex=(ID3D11Resource *)shots[i];
        assert(SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx,tex,0,D3D11_MAP_READ,0,&map)));
        for(UINT y=0;y<24;y++){
            memcpy(out,(u8 *)map.pData+y*map.RowPitch,128);
            out+=32;
        }
        ID3D11DeviceContext_Unmap(g_gfx.ctx,tex,0);
    }
    return 1000.0*(double)(end.QuadPart-begin.QuadPart)/(double)freq.QuadPart/SAMPLES;
}

static ID3D12Fence *outstanding(Machine *m,u64 *ticket)
{
    Renderer *h=renderer(m);
    Flight *f=h->ring+h->cursor;
    taken=0;async_frame(m);
    *ticket=f->ticket;
    ID3D12Fence_AddRef(f->sync);
    return f->sync;
}
static void drained(ID3D12Fence *f,u64 ticket)
{
    u64 completed=ID3D12Fence_GetCompletedValue(f);
    assert(ticket && completed==ticket);
    DROP(f);
}

static void pacing(Machine *m,u8 *saved,u64 length)
{
    static u32 before[SAMPLES*PIXELS],after[SAMPLES*PIXELS];
    D3D11_TEXTURE2D_DESC d={32,24,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
                            D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
    for(int i=0;i<SAMPLES;i++)
        assert(SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&shots[i])));
    m->post_gpu=consume_frame;
    assert(SUCCEEDED(d12_frame(m)));
    double old=batch(m,1,before);
    assert(memcmp(before,before+PIXELS,4*PIXELS));
    assert(SUCCEEDED(d12_frame(m)));
    Renderer *h=renderer(m);
    State *s=state(m);
    ID3D12CommandQueue *q=HOST(obj(m,s->one[CHAIN])->parent,QUEUE);
    ID3D12Fence *gate=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateFence(DEV,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&gate)));
    assert(SUCCEEDED(ID3D12CommandQueue_Wait(q,gate,1)));
    /* The guest queue cannot complete anything before the CPU releases it.
       A wait for a just-submitted frame would deadlock this test. */
    u64 ticket=h->ticket;
    taken=0;
    for(UINT i=0;i<FLIGHTS;i++){
        async_frame(m);
        assert(h->ring[i].ticket==2 && !ID3D12Fence_GetCompletedValue(h->ring[i].sync));
    }
    assert(h->ticket==ticket && !h->cursor);
    assert(SUCCEEDED(ID3D12Fence_Signal(gate,1)));
    assert(SUCCEEDED(d12_drain(m)));
    DROP(gate);
    s->index^=1; /* Return to the starting backbuffer after three copies. */
    ticket=h->ticket;
    double live=batch(m,0,after);
    assert(h->ticket==ticket+1 && !memcmp(before,after,sizeof after));
    assert(d12_capture(m));
    check(m,1);
    u64 n=w_size64(m);
    u8 *point=malloc(n);
    assert(point && w_checkpoint(m,point,0));
    ID3D12Fence *f=outstanding(m,&ticket);
    assert(w_restore(m,point,n));drained(f,ticket);
    check(m,1);
    assert(d12_capture(m));check(m,1);
    assert(SUCCEEDED(d12_frame(m)));
    batch(m,0,after);
    assert(!memcmp(before,after,sizeof after));
    FILE *file=fopen("present.bin","wb");
    assert(file && fwrite(after,1,sizeof after,file)==sizeof after &&
           fwrite(R(m->d.framebuffer,4*PIXELS),1,4*PIXELS,file)==4*PIXELS && !fclose(file));
    printf("WARP %d frames serial %.6f async %.6f ms/frame; %d blocked submissions\n",
           SAMPLES,old,live,FLIGHTS);
    free(point);
    assert(w_restore(m,saved,length));
    taken=0;until(m,3);
    f=outstanding(m,&ticket);
    until(m,0);
    drained(f,ticket);
    assert(m->d.width==16 && !renderer(m)->cursor);
    assert(w_restore(m,saved,length));
    f=outstanding(m,&ticket);
    w_destroy(m);drained(f,ticket);
    for(int i=0;i<SAMPLES;i++) DROP(shots[i]);
}
