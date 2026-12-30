/* Guest-only movie completion. All mutable state lives in snapshotted COM
 * objects. A virtual clip lasts 25 guest milliseconds, including on replay.
 * strmiids supplies GUID constants only. No host COM activation or decoder. */
#include <windows.h>
#include <dshow.h>
#include "w32_packs.h"
#include "w32_threads.h"
#pragma comment(lib,"strmiids.lib")

void w_movie_filter(WMovie *s,u32 filter);
void w_movie_connect(WObject *source,u32 pin,const char *name);

#define POINTER ((u32)E_POINTER)
#define INVALID ((u32)E_INVALIDARG)
#define UNSUPPORTED ((u32)E_NOTIMPL)
#define STATE(o) (&(o)->movie)
enum { CLIP_MS=25, TICKS_PER_MS=10000 };
/* Never cleared: a rewind only makes the scan below find nothing. */
static int created;

static int guid(u32 addr,const GUID *id)
{
    return addr && !memcmp(w_ptr(addr,16,0),id,16);
}

static u32 view(WObject *g,u32 type,u32 out)
{
    if (!out) return POINTER;
    w_create(type,out)->data=g->va;
    ++g->refs;
    return 0;
}

static u32 query(WObject *g,u32 iid,u32 out)
{
    if (!out) return POINTER;
    wr32(out,0);
    if (guid(iid,&IID_IUnknown) || guid(iid,&IID_IGraphBuilder) || guid(iid,&IID_IFilterGraph)) {
        ++g->refs; wr32(out,g->va); return 0;
    }
    u32 type=guid(iid,&IID_IMediaControl) ? W_CONTROL :
        guid(iid,&IID_IMediaEvent) || guid(iid,&IID_IMediaEventEx) ? W_EVENT_IF :
        guid(iid,&IID_IVideoWindow) ? W_VIDEO : guid(iid,&IID_IBasicVideo) ? W_BASIC :
        guid(iid,&IID_IMediaSeeking) ? W_SEEK : guid(iid,&IID_IMediaPosition) ? W_POSITION :
        guid(iid,&IID_IBasicAudio) ? W_AUDIO_IF : 0;
    return type ? view(g,type,out) : (u32)E_NOINTERFACE;
}

u32 w_graph_create(u32 cls,u32 iid,u32 out)
{
    if (!guid(cls,&CLSID_FilterGraph)) return (u32)REGDB_E_CLASSNOTREG;
    WObject *g=w_create(W_GRAPH,0);
    created=1;
    u32 result=query(g,iid,out);
    w_release(g);
    return result;
}

void w_graph_drop(WObject *o)
{
    if (o->type!=W_GRAPH) w_release(w_object(o->data,W_GRAPH));
    else {
        w_movie_filter(STATE(o),0);
        if (STATE(o)->event_id) w_close(STATE(o)->event_id);
    }
}

static void reset_event(WMovie *s)
{
    s->complete=0;
    if (s->event_id) w_sync(A_ResetEvent,&s->event_id);
}

static u32 render(WMovie *s,u32 name)
{
    if (!name) return POINTER;
    u32 p=w_narrow(name);
    if (!p) return INVALID;
    const char *ext=strrchr(w_str(p),'.');
    if (!ext || _stricmp(ext,".wmv")) return (u32)VFW_E_UNKNOWN_FILE_TYPE;
    u32 attr=w_extended(A_GetFileAttributesA,(u32[]){p,0,0});
    if (attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_DIRECTORY))
        return (u32)VFW_E_INVALID_FILE_FORMAT;
    s->name=p;
    s->duration=s->stop=CLIP_MS;
    s->status=s->position=0;
    reset_event(s);
    if (w_trace) fprintf(stderr,"WMV virtual clip %s %u ms\n",w_str(p),s->duration);
    return 0;
}

void w_graph_tick(void)
{
    if (!created) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *g=w_objects+i;
        if (!g->refs || g->type!=W_GRAPH) continue;
        WMovie *s=STATE(g);
        if (s->status!=2 || ++s->position<s->stop) continue;
        s->position=s->stop;
        s->status=0;
        s->complete=EC_COMPLETE;
        if (s->event_id) w_sync(A_SetEvent,&s->event_id);
        if (s->window && s->message && !s->disabled)
            w_message(A_PostMessageA,(u32[]){s->window,s->message,0,s->cookie});
        if (w_trace) fprintf(stderr,"WMV event=%u ms=%u\n",s->complete,w_ms);
    }
}

/* The guest pin sees an ordinary upstream output pin while it negotiates. */
static void connect(WObject *g,u32 pin)
{
    if (!STATE(g)->name || (!pin && !STATE(g)->renderer)) return;
    WObject *source=w_create(W_PIN,0);
    source->data=g->va;
    ++g->refs;
    w_movie_connect(source,pin,w_str(STATE(g)->name));
    w_release(source);
}

static u32 output(u32 p,u32 value)
{
    if (!p) return POINTER;
    wr32(p,value);
    return 0;
}

static u32 event_method(WMovie *s,u32 slot,const u32 *a)
{
    u32 p=a[1],q=a[2];
    if (slot==7) {
        if (!p) return POINTER;
        if (!s->event_id) s->event_id=w_sync(A_CreateEventA,(u32[]){0,1,!!s->complete,0});
        return output(p,s->event_id);
    }
    if (slot==8 || slot==9) {
        if (!q || (slot==8 && (!p || !a[3]))) return POINTER;
        u32 start=w_ms,timeout=slot==8 ? a[4] : p;
        while (!s->complete && s->status==2 && w_ms-start<timeout) w_wait();
        if (!s->complete) return (u32)E_ABORT;
        if (slot==9) return output(q,s->complete);
        wr32(p,s->complete); wr32(q,0); wr32(a[3],0);
        reset_event(s);
        return 0;
    }
    if (slot==12) return 0;
    if (slot==13) { s->window=p; s->message=q; s->cookie=a[3]; return 0; }
    if (slot==14) { s->disabled=p; return 0; }
    if (slot==15) return output(p,s->disabled);
    return UNSUPPORTED;
}

static u32 number(u32 p,double value)
{
    if (!p) return POINTER;
    memcpy(w_ptr(p,8,1),&value,8);
    return 0;
}

static u32 ticks(u32 p,u32 ms)
{
    if (!p) return POINTER;
    wr32(p,ms*TICKS_PER_MS); wr32(p+4,0);
    return 0;
}

static u32 seeking(WMovie *s,u32 slot,const u32 *a)
{
    u32 p=a[1],q=a[2];
    const u32 caps=AM_SEEKING_CanSeekAbsolute|AM_SEEKING_CanGetCurrentPos|
        AM_SEEKING_CanGetStopPos|AM_SEEKING_CanGetDuration;
    if (slot==3) return output(p,caps);
    if (slot==4 && p) {
        u32 bits=rd32(p);
        wr32(p,bits&caps);
        return (bits&caps)==bits ? 0 : (bits&caps) ? 1 : (u32)E_FAIL;
    }
    if (slot==5 || slot==8 || slot==9)
        return guid(p,&TIME_FORMAT_MEDIA_TIME) ? 0 : slot==9 ? INVALID : 1;
    if (slot==6 || slot==7) {
        if (!p) return POINTER;
        memcpy(w_ptr(p,16,1),&TIME_FORMAT_MEDIA_TIME,16); return 0;
    }
    if (slot==10) return ticks(p,s->duration);
    if (slot==11) return ticks(p,s->stop);
    if (slot==12) return ticks(p,s->position);
    if (slot==14) {
        u32 next[2]={s->position,s->stop};
        for (u32 i=0;i<2;++i) {
            u32 addr=a[1+2*i],mode=a[2+2*i]&3;
            if (!mode) continue;
            if (!addr) return POINTER;
            if (mode!=1 || rd32(addr+4) || rd32(addr)>s->duration*TICKS_PER_MS) return INVALID;
            next[i]=rd32(addr)/TICKS_PER_MS;
        }
        if (next[0]>next[1]) return INVALID;
        s->position=next[0]; s->stop=next[1]; reset_event(s);
        return 0;
    }
    if (slot==15 || slot==16) {
        if (!p || !q) return POINTER;
        ticks(p,slot==15 ? s->position : 0);
        return ticks(q,slot==15 ? s->stop : s->duration);
    }
    if (slot==17) return !p && q==0x3ff00000 ? 0 : INVALID;
    if (slot==18) return number(p,1);
    if (slot==19) return ticks(p,0);
    return UNSUPPORTED;
}

static u32 position(WMovie *s,u32 slot,const u32 *a)
{
    u32 p=a[1];
    if (slot==7) return number(p,s->duration/1000.0);
    if (slot==9) return number(p,s->position/1000.0);
    if (slot==10) return number(p,s->stop/1000.0);
    if (slot==12) return number(p,0);
    if (slot==15) return number(p,1);
    if (slot==16 || slot==17) return output(p,UINT32_MAX);
    if (slot==8 || slot==11 || slot==14) {
        double t;
        memcpy(&t,a+1,8);
        if (slot==14) return t==1 ? 0 : INVALID;
        if (!(t>=0 && t<=s->duration/1000.0)) return INVALID;
        u32 ms=(u32)(t*1000+0.5);
        if (slot==8) { if (ms>s->stop) return INVALID; s->position=ms; }
        else { if (ms<s->position) return INVALID; s->stop=ms; }
        reset_event(s);
        return 0;
    }
    return UNSUPPORTED;
}

static u32 video(WMovie *s,u32 slot,const u32 *a)
{
    u32 *v=s->video,p=a[1];
    if (slot>=9 && slot<=36) {
        u32 i=(slot-9)/2;
        if (slot<33 ? (slot&1) : !(slot&1)) { v[i]=p; return 0; }
        return output(p,v[i]);
    }
    if (slot==37 || slot==38) return 0;
    if (slot==39) { v[6]=p; v[8]=a[2]; v[7]=a[3]; v[9]=a[4]; return 0; }
    if (slot==40 || slot==43) {
        if (!p || !a[2] || !a[3] || !a[4]) return POINTER;
        wr32(p,v[6]); wr32(a[2],v[8]); wr32(a[3],v[7]); wr32(a[4],v[9]); return 0;
    }
    if (slot==44) { v[14]=p; return 0; }
    if (slot==45) return output(p,v[14]);
    return UNSUPPORTED;
}

u32 w_graph(WObject *o,u32 slot,const u32 *a)
{
    WObject *g=o->type==W_GRAPH ? o : w_object(o->data,W_GRAPH);
    WMovie *s=STATE(g);
    u32 p=a[1],q=a[2];
    if (o->type==W_SOURCE || o->type==W_PIN) {
        if (!slot) return w_query(o,a,guid(p,o->type==W_PIN ? &IID_IPin : &IID_IBaseFilter));
        if (o->type==W_SOURCE && slot==11) return view(g,W_PIN,q);
        if (o->type==W_PIN && slot==9) return output(p,PINDIR_OUTPUT);
        return UNSUPPORTED;
    }
    if (!slot) return query(g,p,q);
    if (o->type==W_EVENT_IF) return event_method(s,slot,a);
    if (o->type==W_GRAPH) {
        /* A guest renderer may precede RenderFile, or the guest may build
         * a source -> output pin -> renderer path explicitly. */
        if (slot==3 || slot==4) {
            if (!p) return POINTER;
            if (slot==3) w_movie_filter(s,p);
            else if (s->renderer==p) w_movie_filter(s,0);
            return 0;
        }
        if (slot==12) {
            if (p) connect(g,0);
            return p ? 0 : POINTER;
        }
        if (slot==11) {
            if (p && q) connect(g,q);
            return p && q ? 0 : POINTER;
        }
        if (slot==13) {
            u32 hr=q ? INVALID : render(s,p);
            if (!hr) connect(g,0);
            return hr;
        }
        if (slot==14) {
            if (!a[3]) return POINTER;
            wr32(a[3],0);
            u32 hr=render(s,p);
            return hr ? hr : view(g,W_SOURCE,a[3]);
        }
    }
    if (o->type==W_CONTROL) {
        if (slot==11) return render(s,p);
        if (slot==10) return output(q,s->status);
        if (slot==7 || slot==8 || slot==9 || slot==15) {
            if (!s->duration) return (u32)VFW_E_WRONG_STATE;
            if (slot==7 && s->status==2) return 0;
            if (slot==7 && s->position>=s->stop) s->position=0;
            if (slot==9 || slot==15) s->position=0;
            reset_event(s);
            s->status=slot==7 ? 2 : slot==8 ? 1 : 0;
            return 0;
        }
    }
    if (o->type==W_SEEK) return seeking(s,slot,a);
    if (o->type==W_POSITION) return position(s,slot,a);
    if (o->type==W_VIDEO) return video(s,slot,a);
    if (o->type==W_AUDIO_IF) {
        if (slot==7) { s->volume=p; return 0; }
        if (slot==8) return output(p,s->volume);
        if (slot==9) { s->balance=p; return 0; }
        if (slot==10) return output(p,s->balance);
    }
    if (o->type==W_BASIC) {
        if (slot==10) return output(p,w_width);
        if (slot==11) return output(p,w_height);
        if (slot==34 && p && q) { wr32(p,w_width); wr32(q,w_height); return 0; }
    }
    return UNSUPPORTED;
}
