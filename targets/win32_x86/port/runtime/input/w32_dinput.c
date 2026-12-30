#include <windows.h>
#include "w32_history.h"
#include "w32_packs.h"
#include "base.h"

static const u32 di8[][4]={{0xbf798030,0x4da2483a,0x645d99aa,0x009736ed},
                            {0xbf798031,0x4da2483a,0x645d99aa,0x009736ed}};
static const u32 dev8[][4]={{0x54d41080,0x4833dc15,0x8f741ba4,0x7981a373},
                             {0x54d41081,0x4833dc15,0x8f741ba4,0x7981a373}};

static u32 device_guid(u32 p)
{
    if (!w_span(p,16,0) || rd32(p+4)!=0x11cfd5a0 || rd32(p+8)!=0x4544c7bf || rd32(p+12)!=0x5453)
        return 0;
    return rd32(p);
}

static u32 enumerate(WObject *o,const u32 *a)
{
    if (!a[2]) return 0x80070057u;
    const char *labels[]={"Keyboard","Mouse","Gamepad"};
    if (a[4]&0x100) return 0; /* No force feedback devices. */
    u32 p=w_alloc(1100),wide=o->input.wide;
    for (u32 i=0;i<3;++i) {
        if (o->type==W_DI && i==2) break;
        u32 kind=o->type==W_DI ? 3-i : i==2 ? 21 : 19-i;
        if (a[1] && a[1]!=kind && a[1]!=(i==0 ? 3u : i==1 ? 2u : 4u)) continue;
        memset(w_ptr(p,1100,1),0,1100);
        wr32(p,wide ? 1100 : 580);
        wr32(p+4,i==0 ? 0x6f1d2b61 : i==1 ? 0x6f1d2b60 : 0x6f1d2b70);
        wr32(p+8,0x11cfd5a0); wr32(p+12,0x4544c7bf); wr32(p+16,0x5453);
        memcpy(w_ptr(p+20,16,1),w_ptr(p+4,16,0),16);
        wr32(p+36,kind);
        for (u32 j=0;j<2;++j) for (u32 k=0;k<=strlen(labels[i]);++k)
            wr8(p+40+(260*j+k)*(1+wide),(u8)labels[i][k]);
        u32 args[]={p,a[3]};
        if (!w_callback(a[2],args,2,0)) break;
    }
    return 0;
}

static u32 pad_state(u32 p,u32 size)
{
    HostPad pad[HOST_PADS]={0};
    if (!w_headless && !w_replaying) host_pads_read(pad);
    memset(w_ptr(p,size,1),0,size);
    wr32(p,(u32)(128+pad->x)*257); wr32(p+4,(u32)(128+pad->y)*257);
    wr32(p+8,32768u+128u*pad->l-128u*pad->r);
    for (u32 i=0;i<4;++i) wr32(p+32+4*i,UINT32_MAX);
    for (u32 i=0;i<32;++i) wr8(p+48+i,(pad->buttons>>i&1)*128);
    return 0;
}

/* DIPROP_KEYNAME fills a DIPROPSTRING, which is wide in both interfaces.
 * Games print it when they name a bound key. */
static u32 key_name(WObject *o,u32 p)
{
    WCHAR name[260]={0};
    if (!w_span(p,536,1) || rd32(p)!=536 || rd32(p+4)!=16 || (rd32(p+12)!=1 && rd32(p+12)!=2)) return 0x80070057u;
    u32 scan=rd32(p+12)==1 ? rd32(p+8) : (rd32(p+8)>>8)&65535;
    if (o->flags || scan>255 ||
        !GetKeyNameTextW((LONG)((scan&127)<<16|(scan&128)<<17),name,260)) return 0x80070002u;
    memcpy(w_ptr(p+16,520,1),name,520);
    return 0;
}

static const u32 di1[]={0x89521360,0x11cfaa8a,0x4544c7bf,0x5453};
static const u32 di7[]={0x9a4cb684,0x11d3236d,0xc0009d8e,0xae44684f};
static const u32 dev7[]={0x57d7c6bc,0x11d32356,0xc0009d8e,0xae44684f};
static const u32 dev2[]={0x5944e682,0x11cfc92e,0x4544c7bf,0x00005453};

static int device_iid(u32 va) { return w_guid(va,dev7) || w_guid(va,dev2); }

u32 w_create_input(WApi api,const u32 *a)
{
    if (api==A_DirectInput8Create) {
        if (a[1]!=0x800 || !a[3] || a[4]) return 0x80070057u;
        int wide=w_guid(a[2],di8[1]);
        if (!wide && !w_guid(a[2],di8[0])) return 0x80004002u;
        WObject *o=w_create(W_DI8,a[3]);
        o->flags=0x800; o->input.wide=(u32)wide;
        return 0;
    }
    int ex=api==A_DirectInputCreateEx;
    u32 out=a[2+ex];
    if (!out || a[3+ex]) return 0x80070057u;
    if (a[1]!=0x300 && a[1]!=0x700) return 0x8007000au;
    if (ex && !w_guid(a[2],di7)) return 0x80004002u;
    w_create(W_DI,out)->flags=a[1];
    return 0;
}

static u32 activate(u32 cls,u32 iid,u32 out)
{
    static const u32 direct_input[]={0x25e609e0,0x11cfb259,0x4544c7bf,0x5453};
    if (!w_guid(cls,direct_input)) return 0x80040154u; /* no force-feedback provider */
    if (!w_guid(iid,di1) && !w_guid(iid,di7)) return 0x80004002u;
    w_create(W_DI,out);
    return 0;
}

static u32 sequence;
static u8 keyboard[256],mouse_state[20];

void w_input(u32 mouse,u32 offset,u32 value)
{
    if (mouse) {
        if (offset>=20) return;
        if (offset<12) {
            if (offset%4) return;
            u32 old;
            memcpy(&old,mouse_state+offset,4);
            old+=value;
            memcpy(mouse_state+offset,&old,4);
        } else mouse_state[offset]=(u8)value;
    } else {
        if (offset>=256) return;
        keyboard[offset]=(u8)value;
    }
    ++sequence;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *d=w_objects+i;
        if (!d->refs || d->type!=W_DEVICE || d->flags!=mouse || !d->input.acquired || offset>=d->bytes) continue;
        u32 datum=value;
        if (mouse && offset<12) {
            d->input.axis[offset/4]+=value;
            if (d->input.absolute) datum=d->input.axis[offset/4];
        }
        if (!d->input.capacity) continue;
        if (d->input.count==d->input.capacity) {
            d->input.head=(d->input.head+1)%d->input.capacity; --d->input.count; d->input.overflow=1;
        }
        u32 record[]={offset,datum,w_ms,sequence};
        u32 pos=(d->input.head+d->input.count++)%d->input.capacity;
        memcpy(w_ptr(d->input.events+16*pos,16,1),record,sizeof record);
    }
}

static void focus(u32 on)
{
    if (on) return;
    memset(mouse_state,0,sizeof mouse_state);
    memset(keyboard,0,sizeof keyboard);
    for (u32 i=0;i<w_object_count;++i) {
        WObject *o=w_objects+i;
        if (!o->refs) continue;
        if (o->type==W_DEVICE && o->input.acquired && !(o->input.offset&8)) {
            o->input.lost=1; o->input.acquired=o->input.count=o->input.overflow=0;
        }
    }
}

u32 w_dinput(WObject *o,u32 slot,const u32 *a)
{
    const u32 invalid=0x80070057u;
    if (!slot && (o->type==W_DI8 || o->data==0x800))
        return w_query(o,a,w_guid(a[1],o->type==W_DI8 ? di8[o->input.wide] : dev8[o->input.wide]));
    if (!slot) return w_query(o,a,o->type==W_DI ? (w_guid(a[1],di1) || w_guid(a[1],di7)) : device_iid(a[1]));
    if (o->type==W_DI || o->type==W_DI8) {
        if (o->type==W_DI && slot==7) {
            if (o->flags) return 0x80070005u;
            if (a[2]<0x300 || a[2]>0x700) return 0x8007000au;
            o->flags=a[2]; return 0;
        }
        if (o->type==W_DI8 && slot==4) return enumerate(o,a);
        if (o->type==W_DI8 && slot==5) {
            u32 id=device_guid(a[1]);
            return id==0x6f1d2b60 || id==0x6f1d2b61 || id==0x6f1d2b70 ? 0 : 0x80070002u;
        }
        if (o->type==W_DI8 && slot!=3) return 0x80004001u;
        if (slot==4) return (a[4]&0x100) || a[1]==4 ? 0 : enumerate(o,a);
        if (slot==5) return rd32(a[1])==0x6f1d2b60 || rd32(a[1])==0x6f1d2b61 ? 0 : 0x80070002u;
        if (slot==6 || slot==8) return 0x80004001u;
        int ex=slot==9;
        if (!a[1] || !a[2+ex] || a[3+ex]) return invalid;
        if (ex && !device_iid(a[2])) return 0x80004002u;
        u32 guid=o->type==W_DI8 ? device_guid(a[1]) : rd32(a[1]);
        if (guid!=0x6f1d2b60 && guid!=0x6f1d2b61 && !(o->type==W_DI8 && guid==0x6f1d2b70)) return 0x80070002u;
        WObject *d=w_create(W_DEVICE,a[2+ex]);
        d->input.wide=o->input.wide;
        d->flags=guid==0x6f1d2b70 ? 2 : guid==0x6f1d2b60;
        d->data=o->flags;
        d->bytes=d->flags==2 ? 80 : d->flags ? 16 : 256;
        return 0;
    }
    switch (slot) {
    case 3: {
        u32 p=a[1],n=rd32(p);
        if (n!=24 && n!=44) return invalid;
        memset(w_ptr(p+4,n-4,1),0,n-4);
        if (o->flags==2) {
            wr32(p+4,1); wr32(p+8,21); wr32(p+12,3); wr32(p+16,32); return 0;
        }
        wr32(p+4,1); wr32(p+8,(o->flags ? 2u : 3u)+(o->data==0x800 ? 16u : 0u));
        wr32(p+12,o->flags ? 3 : 0); wr32(p+16,o->flags ? 8 : 256);
        return 0;
    }
    case 25: return o->input.acquired ? 1 : o->input.lost ? 0x8007001eu : 0x8007000cu;
    case 5: case 6: {
        u32 p=a[2];
        if (slot==5 && a[1]==20) return key_name(o,p);
        if (!w_span(p,20,slot==5) || rd32(p)!=20 || (a[1]!=1 && a[1]!=2)) return invalid;
        if (o->data==0x800 && (rd32(p+4)!=16 || rd32(p+8) || rd32(p+12))) return invalid;
        if (slot==5) { wr32(p+16,a[1]==1 ? o->input.capacity : !o->input.absolute); return 0; }
        if (o->input.acquired) return 0x800700aau;
        u32 value=rd32(p+16);
        if (a[1]==2) {
            if (value>1 || !o->flags) return invalid;
            o->input.absolute=!value; return 0;
        }
        if (value>4096) return invalid;
        u32 alloc[]={64,value*16};
        u32 events=value ? w_heap(A_GlobalAlloc,alloc) : 0;
        if (value && !events) return 0x8007000eu;
        if (o->input.events) w_heap(A_GlobalFree,&o->input.events);
        o->input.events=events; o->input.capacity=value;
        o->input.head=0; o->input.count=o->input.overflow=0; return 0;
    }
    case 7:
        if (o->input.acquired) return 1;
        if (!w_focused && !(o->input.offset&8)) return 0x80070005u;
        if (o->flags==1) {
            if (o->input.absolute) memcpy(o->input.axis,mouse_state,12);
            else memset(o->input.axis,0,12);
        }
        o->input.lost=0; o->input.acquired=1; return 0;
    case 8: o->input.acquired=o->input.count=o->input.overflow=0; return 0;
    case 9:
        if (!o->input.acquired) return o->input.lost ? 0x8007001eu : 0x8007000cu;
        if (a[1]!=o->bytes || !w_span(a[2],a[1],1)) return invalid;
        if (o->flags==2) return pad_state(a[2],a[1]);
        memcpy(w_ptr(a[2],a[1],1),o->flags ? mouse_state : keyboard,a[1]);
        if (o->flags) {
            memcpy(w_ptr(a[2],12,1),o->input.axis,12);
            if (!o->input.absolute) memset(o->input.axis,0,12);
        }
        return 0;
    case 10: {
        if (!o->input.acquired) return o->input.lost ? 0x8007001eu : 0x8007000cu;
        if ((a[1]!=16 && !(o->data==0x800 && a[1]==20)) || !w_span(a[3],4,1) || (a[4]&~1u)) return invalid;
        if (!o->input.capacity) return 0x80040207u;
        u32 take=rd32(a[3]),over=o->input.overflow;
        if (take>o->input.count) take=o->input.count;
        if (a[2] && take && !w_span(a[2],take*a[1],1)) return invalid;
        if (a[2]) for (u32 i=0;i<take;++i)
        {
            u32 p=a[2]+a[1]*i;
            memcpy(w_ptr(p,16,1),w_ptr(o->input.events+16*((o->input.head+i)%o->input.capacity),16,0),16);
            if (a[1]==20) wr32(p+16,0);
        }
        if (!(a[4]&1)) { o->input.head=(o->input.head+take)%o->input.capacity; o->input.count-=take; o->input.overflow=0; }
        wr32(a[3],take); return over;
    }
    case 11: {
        if (o->input.acquired) return 0x800700aau;
        if (!w_span(a[1],24,0) || rd32(a[1])!=24) return invalid;
        u32 n=rd32(a[1]+12);
        if (o->flags==2) { if (n!=80 && n!=272) return invalid; o->bytes=n; return 0; }
        if (o->flags ? n!=16 && n!=20 : n!=256) return invalid;
        u32 count=o->data>=0x700 ? rd32(a[1]+16) : 0,objects=rd32(a[1]+20);
        if (count && (count!=(o->flags ? n-9 : n) || !w_span(objects,count*16,0) || rd32(a[1]+4)!=16)) return invalid;
        for (u32 i=0;i<count;++i)
            if (rd32(objects+i*16+4)!=(o->flags ? (i<3 ? i*4 : i+9) : i)) return invalid;
        if (o->flags) o->input.absolute=(rd32(a[1]+8)&3)==1;
        o->bytes=n; return 0;
    }
    case 13:
        if (o->input.acquired) return 0x800700aau;
        /* The Fable background-only request has no guest window. */
        if (o->data==0x800 && !a[1] && a[2]==8) { o->input.offset=10; return 0; }
        if (o->data==0x800 && ((a[2]&~31u) || !(a[2]&3) || (a[2]&3)==3 ||
            !(a[2]&12) || (a[2]&12)==12)) return invalid;
        o->input.offset=a[2]; return 0;
    default: {
        static u32 told;
        if (slot<32 && !(told>>slot&1)) { told|=1u<<slot; fprintf(stderr,"input: device method %u is not provided\n",slot); }
        return 0x80004001u;
    }
    }
}

static void state(Snapshot *s)
{
    SAVE(keyboard);
    SAVE(mouse_state);
    SAVE(sequence);
}

static void drop(WObject *o)
{
    if (o->input.events) w_heap(A_GlobalFree,&o->input.events);
}

static const WClass classes[]={
    {W_DI8,w_dinput,NULL,{3,1,1,4,5,2,3,3,4,6,5}},
    {W_DI,w_dinput,NULL,{3,1,1,4,5,2,3,3,4,5}},
    {W_DEVICE,w_dinput,drop,{3,1,1,2,4,3,3,1,1,3,5,2,2,3,4,2,3,4,5,4,3,2,2,4,2,1,5,5,5,4,4,2}},
    {0}
};

const WPack w_pack_input={
    .activate=activate,.classes=classes,.state=state,.focus=focus,.event=w_input
};
