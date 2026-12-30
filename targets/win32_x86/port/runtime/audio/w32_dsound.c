#include "w32_packs.h"
#define INVALID 0x80070057u

u32 w_create_audio(WApi api,const u32 *a)
{
    if (api==A_KsCreatePin) {
        if (a[3]) wr32(a[3],0);
        return 50; /* no kernel streaming pins */
    }
    if (api==A_GetDeviceID) {
        if (!a[0] || !a[1]) return INVALID;
        memmove(w_ptr(a[1],16,1),w_ptr(a[0],16,0),16); return 0;
    }
    if (!a[1] || a[2]) return INVALID;
    w_create(W_DS,a[1])->data=api==A_DirectSoundCreate8;
    return 0;
}

static void focus(u32 on)
{
    if (on) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *o=w_objects+i;
        if (o->refs && o->type==W_BUFFER && !(o->flags&0x8000)) {
            o->audio.playing=0; o->audio.lost=1;
        }
    }
}

/* DirectSound duplicates share storage until the final buffer retires. */
static void drop_buffer(WObject *o)
{
    if (o->audio.device) w_release(w_object(o->audio.device,W_DS));
    if (!o->data || !o->audio.owns_samples) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *b=w_objects+i;
        if (b->refs && b->type==W_BUFFER && b->data==o->data) return;
    }
    w_heap(A_GlobalFree,&o->data);
}

static int samples(WObject *o,u32 size)
{
    u32 a[]={64,size};
    o->data=w_heap(A_GlobalAlloc,a); o->bytes=size;
    o->audio.owns_samples=1;
    return o->data!=0;
}

static u32 create_buffer(WObject *device,const u32 *a)
{
    if (!a[1] || !a[2] || a[3] || rd32(a[1])<20) return INVALID;
    u32 flags=rd32(a[1]+4),size=rd32(a[1]+8),fmt=rd32(a[1]+16);
    if (!(flags&1) && (!size || size>0x4000000 || !fmt)) return INVALID;
    WObject *b=w_create(W_BUFFER,a[2]);
    b->flags=flags; b->audio.gain=65536; b->audio.original=b->audio.rate=22050; b->audio.bits=16; b->audio.channels=2;
    ++device->refs; b->audio.device=device->va; w_spatial_init(b);
    if (flags&1) {
        if (!samples(b,65536)) { w_release(b); wr32(a[2],0); return 0x8007000eu; }
        b->audio.device=device->va; b->audio.write_primary=device->flags==4;
        return 0;
    }
    if (!w_format(b,fmt) || size%w_stride(b)) { w_release(b); wr32(a[2],0); return INVALID; }
    if (!samples(b,size)) { w_release(b); wr32(a[2],0); return 0x8007000eu; }
    if (b->audio.bits==8) memset(w_ptr(b->data,size,1),128,size);
    return 0;
}

u32 w_dsound(WObject *o,u32 slot,const u32 *a)
{
    if (o->type==W_DS) {
        if (!slot) return w_sound_query(o,a);
        if (slot==10) {
            if (!o->locked) return 0x88780082u;
            o->locked=0; return 0;
        }
        if (o->locked) return 0x887800aau; /* DSERR_UNINITIALIZED */
        if (slot==11) { wr32(a[1],1); return 0; }
        if (slot==8) { wr32(a[1],4); return 0; }
        if (slot>6) return 0x80004001u;
        if (slot==3) return create_buffer(o,a);
        if (slot==4) {
            u32 p=a[1];
            if (!p || rd32(p)<96) return INVALID;
            memset(w_ptr(p,96,1),0,96);
            wr32(p,96); wr32(p+4,0xf0f);
            wr32(p+8,1000); wr32(p+12,192000); wr32(p+16,1);
            return 0;
        }
        if (slot==5) {
            if (!a[1] || !a[2]) return INVALID;
            WObject *src=w_object(a[1],W_BUFFER);
            if ((src->flags&1) || src->audio.device!=o->va) return INVALID;
            WObject *b=w_create(W_BUFFER,a[2]);
            b->data=src->data; b->flags=src->flags; b->bytes=src->bytes;
            b->audio=src->audio;
            b->audio.offset=b->audio.length=0;
            if (b->audio.device) ++w_object(b->audio.device,W_DS)->refs;
            b->audio.cursor=b->audio.fraction=b->audio.playing=b->audio.loop=0;
            return 0;
        }
        if (!a[2] || a[2]>4) return INVALID;
        for (u32 i=0;i<w_object_count;++i) {
            WObject *b=w_objects+i;
            if (b->type==W_BUFFER && b->refs && b->audio.device==o->va)
                b->audio.write_primary=a[2]==4;
        }
        o->flags=a[2]; return 0;
    }
    return w_buffer(o,slot,a);
}

static const WClass classes[]={
    {W_FACTORY,w_factory,NULL,{3,1,1,4,2}},
    {W_KS,w_factory,NULL,{3,1,1,8,7,4}},
    {W_GRAPH,w_graph,w_graph_drop,{3,1,1,3,2,2,3,4,3,2,1,3,2,3,4,2,1,1}},
    {W_CONTROL,w_graph,w_graph_drop,{3,1,1,2,4,6,9,1,1,1,3,2,3,2,2,1}},
    {W_EVENT_IF,w_graph,w_graph_drop,{3,1,1,2,4,6,9,2,5,3,2,2,4,4,2,2}},
    {W_VIDEO,w_graph,w_graph_drop,{3,1,1,2,4,6,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,5,5,5,3,3,5,2,2}},
    {W_BASIC,w_graph,w_graph_drop,{3,1,1,2,4,6,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,5,5,1,5,5,1,3,5,3,1,1}},
    {W_AUDIO_IF,w_graph,w_graph_drop,{3,1,1,2,4,6,9,2,2,2,2}},
    {W_SEEK,w_graph,w_graph_drop,{3,1,1,2,2,2,2,2,2,2,2,2,2,6,5,3,3,3,2,2}},
    {W_POSITION,w_graph,w_graph_drop,{3,1,1,2,4,6,9,2,3,2,2,3,2,3,3,2,2,2}},
    {W_SOURCE,w_graph,w_graph_drop,{3,1,1,2,1,1,3,3,2,2,2,3,2,3,2}},
    {W_PIN,w_graph,w_graph_drop,{3,1,1,3,3,1,2,2,2,2,2,2,2,3,1,1,1,7}},
    {W_DS,w_dsound,NULL,{3,1,1,4,2,3,3,1,2,2,2,2}},
    {W_LISTENER,w_spatial,w_spatial_drop,{3,1,1,2,2,2,3,2,2,2,3,3,3,8,5,3,5,1}},
    {W_EMITTER,w_spatial,w_spatial_drop,{3,1,1,2,3,2,2,2,2,2,2,2,3,4,5,3,3,3,3,5,5}},
    {W_BUFFER,w_buffer,drop_buffer,{3,1,1,2,3,4,2,2,2,2,3,8,4,2,2,2,2,2,1,5,1,4,4,5}},
    {0}
};

static u32 ordinal(u32 module,u32 number)
{
    if (module!=w_module("dsound")) return 0;
    if (number==9) return 0x90000000u|A_GetDeviceID;
    if (number==11) return 0x90000000u|A_DirectSoundCreate8;
    return number==1 ? 0x90000000u|A_DirectSoundCreate : 0;
}

static const u32 sound[]={0x47d4d946,0x11cf62e8,0x4544bc93,0x5453};
static const u32 private_id[]={0x11ab3ec0,0x11d125ec,0xc000d8a4,0xca8ac24f};
static const u32 factory_id[]={1,0,0xc0,0x46000000};
static const u32 ks[]={0x31efac30,0x11d0515c,0xaa00aaa9,0x93be6100};

static u32 make_device(int properties,u32 iid,u32 out)
{
    if (!out) return 0x80004003u;
    WObject *o=w_create(properties ? W_KS : W_DS,0);
    o->locked=1;
    u32 args[]={o->va,iid,out};
    u32 hr=properties ? w_query(o,args,w_guid(iid,ks)) : w_sound_query(o,args);
    w_release(o);
    return hr;
}

u32 w_factory(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return w_query(o,a,w_guid(a[1],o->type==W_KS ? ks : factory_id));
    if (o->type==W_KS) {
        static const u32 device[]={0x84624f82,0x11d125ec,0xc000d8a4,0xca8ac24f};
        if (a[2]==7 && w_guid(a[1],device)) {
            if (slot==5 && a[3]) { wr32(a[3],1); return 0; }
            if (slot!=3 || a[6]<8 || !w_span(a[5],8,0) || !w_code_page(rd32(a[5])) ||
                (a[7] && !w_span(a[7],4,1))) return INVALID;
            /* dsconf.h DESCRIPTION_A, with 32-bit guest pointers. */
            u32 desc[]={0,0,0xdef00000,0x47ed9c6d,0xda4df1aa,0x035c2b8f,
                w_string("Virtual Speakers"),w_string("dsound.dll"),w_string("WaveOut"),0};
            u32 args[]={w_alloc(sizeof desc),rd32(a[5]+4)};
            memcpy(w_ptr(args[0],sizeof desc,1),desc,sizeof desc);
            w_callback(rd32(a[5]),args,2,0);
            if (a[7]) wr32(a[7],8);
            return 0;
        }
        if (slot==5 && a[3]) wr32(a[3],0);
        return 0x80070492u; /* No hardware property sets on the virtual endpoint. */
    }
    if (slot==4) return 0;
    return a[1] ? 0x80040110u : make_device((int)o->flags,a[2],a[3]);
}

u32 w_sound_class(WApi api,const u32 *a)
{
    (void)api;
    if (!a[2]) return 0x80004003u;
    wr32(a[2],0);
    int properties=w_guid(a[0],private_id);
    if (!properties && !w_guid(a[0],sound)) return 0x80040111u;
    if (!w_guid(a[1],factory_id)) return 0x80004002u;
    w_create(W_FACTORY,a[2])->flags=(u32)properties;
    return 0;
}

static u32 activate(u32 cls,u32 iid,u32 out)
{
    if (w_guid(cls,sound)) return make_device(0,iid,out);
    return w_graph_create(cls,iid,out);
}

static void tick(u32 ms) { w_audio(ms); w_graph_tick(); }

const WPack w_pack_audio={
    .activate=activate,
    .ordinal=ordinal,
    .classes=classes,.state=w_state_mix,.focus=focus,
    .tick=tick,.pause=w_audio_pause,.close=w_audio_close
};
