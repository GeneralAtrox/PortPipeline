/* In-process DirectX diagnostics. The guest sees one virtual adapter and
 * the same endpoint as the audio pack. No host hardware enumeration. */
#include "w32_packs.h"
#include "w32_adapter.h"
#include <wchar.h>

#define BAD 0x80070057u
static const u32 dd7[]={0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797};
static const u32 provider[]={0xa65b8071,0x42133bfe,0x1d495b9a,0xa71c46a4};
static const u32 iid[]={0x9c6b4cb0,0x49cc23f8,0xa545eda3,0xd2a60050};
static const u32 container[]={0x7d0f462f,0x48624064,0x3e937fbc,0x0fc15850};
static const u32 adapter[]={0x5a8a5254,0x42314430,0x90183495,0x21321414};

u32 w_detect(WApi api,const u32 *a)
{
    if (api==A_DirectDrawEnumerateExA) {
        if (!a[0]) return BAD;
        u32 args[]={0,w_string(W_ADAPTER_NAME),w_string("\\\\.\\DISPLAY1"),a[1],1};
        w_callback(a[0],args,5,0); return 0;
    }
    if (!a[1] || a[3]) return BAD;
    wr32(a[1],0);
    if (!w_guid(a[2],dd7)) return 0x80004002u;
    w_create(W_DETECT,a[1]); return 0;
}

void w_identify(u32 p)
{
    memset(w_ptr(p,1068,1),0,1068);
    memcpy(w_ptr(p,9,1),"d3d9.dll",9);
    memcpy(w_ptr(p+512,sizeof W_ADAPTER_NAME,1),W_ADAPTER_NAME,sizeof W_ADAPTER_NAME);
    wr32(p+1028,0x90000); wr32(p+1032,0x1414); wr32(p+1036,0x8c);
    memcpy(w_ptr(p+1048,16,1),adapter,16);
}

u32 w_detect_method(WObject *o,u32 slot,const u32 *a)
{
    u32 p=a[1];
    if (!slot) return w_query(o,a,w_guid(p,dd7));
    if (slot==18) {
        if (!o->locked) return 0x88760005u;
        o->locked=0; return 0;
    }
    if (o->locked) return 0x800401f0u; /* DDERR_NOTINITIALIZED */
    if (slot==20 || slot==26) return 0;
    if (slot==27 && p) { w_identify(p); return 0; }
    if (slot==23) {
        if (!w_span(p,16,0) || (!a[2] && !a[3]) ||
            (a[2] && !w_span(a[2],4,1)) || (a[3] && !w_span(a[3],4,1))) return BAD;
        if (a[2]) wr32(a[2],W_VIDEO_MEMORY);
        if (a[3]) wr32(a[3],W_VIDEO_MEMORY);
        return 0;
    }
    if (slot==11) {
        for (u32 i=1;i<=2;++i) if (a[i]) {
            u32 n=rd32(a[i]);
            if (n<140 || n>380) return BAD;
            memset(w_ptr(a[i]+4,n-4,1),0,n-4);
            wr32(a[i]+4,0x04000241); wr32(a[i]+60,W_VIDEO_MEMORY); wr32(a[i]+64,W_VIDEO_MEMORY);
        }
        return 0;
    }
    if (slot==12 && p && rd32(p)==124) {
        memset(w_ptr(p+4,120,1),0,120); wr32(p+4,0x4100e);
        wr32(p+8,w_height); wr32(p+12,w_width); wr32(p+16,w_width*4); wr32(p+24,60);
        wr32(p+72,32); wr32(p+76,64); wr32(p+84,32);
        wr32(p+88,0xff0000); wr32(p+92,0xff00); wr32(p+96,255); return 0;
    }
    return BAD;
}

enum { ROOT,SYSTEM,DISPLAYS,SOUND,DISPLAY,SPEAKERS,DEVICE };
static const struct { u32 parent; const wchar_t *name; } nodes[]={
    {0,L""},{ROOT,L"DxDiag_SystemInfo"},{ROOT,L"DxDiag_DisplayDevices"},
    {ROOT,L"DxDiag_DirectSound"},{DISPLAYS,L"0"},{SOUND,L"DxDiag_SoundDevices"},{SPEAKERS,L"0"}
};
typedef struct { u32 node; const wchar_t *name,*text; u32 value; } Property;
static const Property props[]={
    {SYSTEM,L"dwDirectXVersionMajor",NULL,9},{SYSTEM,L"dwDirectXVersionMinor",NULL,0},
    {SYSTEM,L"szDirectXVersionLetter",L"c",0},{SYSTEM,L"szDirectXVersionEnglish",L"DirectX 9.0c",0},
    {DISPLAY,L"szDescription",L"" W_ADAPTER_NAME,0},{DISPLAY,L"szDeviceName",L"\\\\.\\DISPLAY1",0},
    {DISPLAY,L"szDriverName",L"d3d9.dll",0},{DISPLAY,L"szDriverVersion",L"9.0.0.0",0},
    {DISPLAY,L"szDeviceIdentifier",L"{5A8A5254-4430-4231-9534-189014143221}",0},
    {DISPLAY,L"szVendorId",L"0x1414",0},{DISPLAY,L"szDeviceId",L"0x008C",0},
    {DISPLAY,L"szSubSysId",L"0x00000000",0},{DISPLAY,L"szRevisionId",L"0x0000",0},
    {DISPLAY,L"dwWHQLLevel",NULL,0},{DISPLAY,L"szDisplayMemoryEnglish",L"256.0 MB",0},
    {DEVICE,L"szDescription",L"Virtual Speakers",0},{DEVICE,L"szDriverName",L"dsound.dll",0},
    {DEVICE,L"szDriverVersion",L"9.0.0.0",0},{DEVICE,L"dwWHQLLevel",NULL,0},
    {DEVICE,L"szGuidDeviceID",L"{DEF00000-9C6D-47ED-AAF1-4DDA8F2B5C03}",0}
};

u32 w_provider(u32 cls,u32 riid,u32 out)
{
    static const u32 draw[]={0xd7b70ee0,0x11cf4340,0x200063b0,0x35cdc2af};
    if (w_guid(cls,draw)) {
        if (!w_guid(riid,dd7)) return 0x80004002u;
        w_create(W_DETECT,out)->locked=1; return 0;
    }
    if (!w_guid(cls,provider)) return 0x80040154u;
    if (!w_guid(riid,iid)) return 0x80004002u;
    w_create(W_DIAG,out); return 0;
}

static u32 child(u32 node,const wchar_t *name)
{
    while (*name) {
        size_t n=wcscspn(name,L".");
        u32 i=1;
        for (;i<=DEVICE;++i)
            if (nodes[i].parent==node && wcslen(nodes[i].name)==n && !_wcsnicmp(nodes[i].name,name,n)) break;
        if (i>DEVICE) return UINT32_MAX;
        node=i; name+=n;
        if (*name) ++name;
    }
    return node;
}

static u32 get(const Property *prop,u32 out)
{
    memset(w_ptr(out,16,1),0,16);
    if (!prop->text) { wr16(out,19); wr32(out+8,prop->value); return 0; }
    u32 n=(u32)wcslen(prop->text)*2,alloc[]={64,n+6},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return 0x8007000eu;
    wr32(p,n); memcpy(w_ptr(p+4,n+2,1),prop->text,n+2);
    wr16(out,8); wr32(out+8,p+4); return 0;
}

u32 w_diagnose(WObject *o,u32 slot,const u32 *a)
{
    u32 p=a[1],q=a[2],node=o->data;
    if (!slot) return w_query(o,a,w_guid(p,o->type==W_DIAG ? iid : container));
    if (o->type==W_DIAG) {
        if (!p) return BAD;
        if (slot==3) {
            if (rd32(p)!=16 || rd32(p+4)!=111 || rd32(p+12)) return BAD;
            o->flags=1; return 0;
        }
        if (!o->flags) return 0x8000ffffu;
        w_create(W_CONTAINER,p); return 0;
    }
    if (slot==5) {
        if (!p || !q) return BAD;
        wr32(q,0);
        node=child(node,w_utf16(p));
        if (node==UINT32_MAX || (node>=SOUND && node!=DISPLAY && !w_module("dsound"))) return BAD;
        w_create(W_CONTAINER,q)->data=node; return 0;
    }
    u32 count=0;
    for (u32 i=slot<6 ? 1 : 0;i<(slot<6 ? 7 : sizeof props/sizeof *props);++i) {
        if (slot<6 ? nodes[i].parent!=node || (i==SOUND && !w_module("dsound")) : props[i].node!=node) continue;
        const wchar_t *name=slot<6 ? nodes[i].name : props[i].name;
        if (slot==8 && p && q && !_wcsicmp(name,w_utf16(p))) return get(props+i,q);
        if ((slot==4 || slot==7) && p==count) {
            u32 n=(u32)wcslen(name)+1;
            if (!q || a[3]<n) return BAD;
            memcpy(w_ptr(q,n*2,1),name,n*2); return 0;
        }
        ++count;
    }
    if ((slot==3 || slot==6) && p) { wr32(p,count); return 0; }
    return BAD;
}
