/* Guest readiness depends on the command stream, never host polling speed.
 * Count only real draws. Postprocessing and scrub transfers are outside the
 * query interval. Keep pending D3D11 results until the guest asks for data. */
#include "dx9.h"
#include <dxgi1_2.h>

typedef struct Sample {
    ID3D11Query *gpu;
    struct Sample *next;
} Sample;
static Sample *pending[W_OBJECTS];

static void release_samples(u32 i)
{
    while (pending[i]) {
        Sample *s=pending[i];
        pending[i]=s->next; FF_DROP(s->gpu); free(s);
    }
}

void n_queries_close(void)
{
    for (u32 i=0;i<W_OBJECTS;++i) release_samples(i);
}

void n_query_state(Snapshot *s)
{
    if (s->load) n_queries_close();
    SAVE(pending);
    if (!s->load) memset(pending,0,sizeof pending);
}

/* A finished interval can be read any number of times, so a checkpoint shares
 * the queries still waiting to be read. No GPU wait and no early answer. */
struct NQueries { u32 count; struct { u32 index; ID3D11Query *gpu; } q[1]; };

NQueries *n_queries_share(size_t *bytes)
{
    u32 n=0;
    for (u32 i=0;i<w_object_count;++i) for (Sample *s=pending[i];s;s=s->next) ++n;
    size_t size=sizeof(NQueries)+n*sizeof ((NQueries *)0)->q[0];
    NQueries *set=calloc(1,size);
    if (!set) return NULL;
    *bytes+=size;
    for (u32 i=0;i<w_object_count;++i) for (Sample *s=pending[i];s;s=s->next) {
        ID3D11Query_AddRef(s->gpu);
        set->q[set->count].index=i; set->q[set->count++].gpu=s->gpu;
    }
    return set;
}

void n_queries_restore(const NQueries *set)
{
    n_queries_close();
    for (u32 i=0;i<set->count;++i) {
        Sample *s=calloc(1,sizeof *s);
        if (!s) w_fail("checkpoint query",i);
        s->gpu=set->q[i].gpu; ID3D11Query_AddRef(s->gpu);
        s->next=pending[set->q[i].index]; pending[set->q[i].index]=s;
    }
}

void n_queries_drop(NQueries *set)
{
    if (!set) return;
    for (u32 i=0;i<set->count;++i) FF_DROP(set->q[i].gpu);
    free(set);
}

void n_drop_query(WObject *o)
{
    if (o->locked==1) --nine.active_queries;
    release_samples((u32)(o-w_objects));
}

int n_measure(void)
{
    if (!nine.active_queries) return 1;
    D3D11_QUERY_DESC d={D3D11_QUERY_OCCLUSION,0};
    for (u32 i=0;i<w_object_count;++i) {
        WObject *o=w_objects+i;
        if (!o->refs || o->type!=N_QUERY || o->locked!=1) continue;
        Sample *s=calloc(1,sizeof *s);
        if (!s || FAILED(ID3D11Device_CreateQuery(g_gfx.dev,&d,&s->gpu))) {
            free(s);
            for (u32 j=0;j<i;++j) {
                WObject *v=w_objects+j;
                if (v->refs && v->type==N_QUERY && v->locked==1)
                    ID3D11DeviceContext_End(g_gfx.ctx,(ID3D11Asynchronous *)pending[j]->gpu);
            }
            return 0;
        }
        s->next=pending[i]; pending[i]=s;
        ID3D11DeviceContext_Begin(g_gfx.ctx,(ID3D11Asynchronous *)s->gpu);
    }
    return 1;
}

void n_measure_end(void)
{
    if (!nine.active_queries) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *o=w_objects+i;
        if (o->refs && o->type==N_QUERY && o->locked==1)
            ID3D11DeviceContext_End(g_gfx.ctx,(ID3D11Asynchronous *)pending[i]->gpu);
    }
}

/* A submitted query can outlive a virtual tick. Wait for a GPU signal
 * only on an actual miss. Never spin or advance the guest clock here. */
static HRESULT result(Sample *s,UINT64 *pixels,UINT size)
{
    ID3D11Asynchronous *query=(ID3D11Asynchronous *)s->gpu;
    HRESULT hr=ID3D11DeviceContext_GetData(g_gfx.ctx,query,pixels,size,0);
    if (hr!=S_FALSE) return hr;
    IDXGIDevice2 *device=NULL;
    if (FAILED(ID3D11Device_QueryInterface(g_gfx.dev,&IID_IDXGIDevice2,(void **)&device))) return S_FALSE;
    HANDLE done=CreateEventW(NULL,FALSE,FALSE,NULL);
    if (done) {
        ID3D11DeviceContext_Flush(g_gfx.ctx);
        if (SUCCEEDED(IDXGIDevice2_EnqueueSetEvent(device,done))) {
            /* A busy machine may delay the signal. Only a lost device ends the wait. */
            while (WaitForSingleObject(done,2000)==WAIT_TIMEOUT &&
                   ID3D11Device_GetDeviceRemovedReason(g_gfx.dev)==S_OK) { }
            hr=ID3D11DeviceContext_GetData(g_gfx.ctx,query,pixels,size,0);
        }
        CloseHandle(done);
    }
    FF_DROP(device);
    return hr;
}

u32 n_issue(WObject *o,u32 slot,const u32 *a)
{
    u32 i=(u32)(o-w_objects);
    if (slot==4) return o->flags;
    if (slot==5) return 4;
    if (slot==6) {
        if (a[1]==2 && o->flags==9 && o->locked!=1) {
            release_samples(i); o->locked=1; o->bytes=0; ++nine.active_queries;
            return 0;
        }
        if (a[1]!=1 || (o->flags==9 && o->locked!=1)) return BAD;
        if (o->flags==9) --nine.active_queries;
        else {
            if (!g_gfx.dev && !ff_begin(w_frames,32)) return BAD;
            D3D11_QUERY_DESC d={D3D11_QUERY_EVENT,0};
            Sample *event=calloc(1,sizeof *event);
            if (!event || FAILED(ID3D11Device_CreateQuery(g_gfx.dev,&d,&event->gpu))) { free(event); return OOM; }
            release_samples(i);
            pending[i]=event;
            ID3D11DeviceContext_End(g_gfx.ctx,(ID3D11Asynchronous *)event->gpu);
        }
        o->locked=2; o->d3d9.owner=w_ms;
        return 0;
    }
    if (a[3]>1 || (a[2] && (a[2]!=4 || !w_span(a[1],4,1)))) return BAD;
    /* A query starts out signalled. A guest can wait on its frame fence before the first one is issued. */
    if (!o->locked) { if (a[2]) wr32(a[1],o->flags==8); return 0; }
    if (o->locked!=2) return 1;
    /* A non-flushing poll may yield until the next virtual tick. This is
     * independent of GPU load and WARP scheduling during historical replay. */
    if (pending[i] && !a[3] && o->d3d9.owner==w_ms) return 1;
    if (pending[i]) {
        u64 sum=0;
        for (Sample *s=pending[i];s;s=s->next) {
            UINT64 pixels=0;
            UINT size=o->flags==8 ? sizeof(BOOL) : sizeof pixels;
            HRESULT hr=result(s,&pixels,size);
            if (hr==S_FALSE) return 1;
            if (FAILED(hr)) return BAD;
            sum+=pixels;
        }
        o->bytes=sum>UINT32_MAX ? UINT32_MAX : (u32)sum;
        release_samples(i);
    }
    if (a[2]) wr32(a[1],o->bytes);
    return 0;
}
