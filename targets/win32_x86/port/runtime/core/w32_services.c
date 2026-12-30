#include "w32_loader.h"
#include "w32_history.h"
#include <windows.h>
#include <wincrypt.h>

void w_state_resources(Snapshot *s);

/* Hash-only contexts. No named containers, persisted keys or host handles
 * in the guest. Keep the input in guest memory for replay snapshots. */
u32 w_hash_api(WApi api,const u32 *a)
{
    if (api==A_CryptAcquireContextA) {
        if (!a[0] || a[1] || (a[4]&~(CRYPT_VERIFYCONTEXT|CRYPT_SILENT))) return w_error(87);
        wr32(a[0],w_new(W_PROVIDER,NULL)); return 1;
    }
    WHandle *h=w_handle(a[0],api==A_CryptCreateHash || api==A_CryptReleaseContext ? W_PROVIDER : W_DIGEST);
    if (!h) return w_error(6);
    if (api==A_CryptCreateHash) {
        if (a[2] || a[3] || !a[4]) return w_error(87);
        if (a[1]!=CALG_MD5 && a[1]!=CALG_SHA1 && a[1]!=CALG_SHA_256) return w_error(0x80090008);
        u32 id=w_new(W_DIGEST,NULL);
        w_handle(id,W_DIGEST)->access=a[1]; wr32(a[4],id); return 1;
    }
    if (api==A_CryptReleaseContext || api==A_CryptDestroyHash) { w_close(a[0]); return 1; }
    if (api==A_CryptHashData) {
        if (a[3] || h->manual || a[2]>0x4000000-h->count) return w_error(87);
        if (!a[2]) return 1;
        u32 n=h->count+a[2];
        if (n>h->share) {
            u32 alloc[]={0,n*2},p=w_heap(A_GlobalAlloc,alloc);
            if (!p) return 0;
            if (h->owner) {
                memcpy(w_ptr(p,h->count,1),w_ptr(h->owner,h->count,0),h->count);
                w_heap(A_GlobalFree,&h->owner);
            }
            h->owner=p; h->share=n*2;
        }
        memmove(w_ptr(h->owner+h->count,a[2],1),w_ptr(a[1],a[2],0),a[2]);
        h->count=n; return 1;
    }
    if (!a[3] || a[4] || (a[1]!=HP_ALGID && a[1]!=HP_HASHSIZE && a[1]!=HP_HASHVAL)) return w_error(87);
    u32 size=h->access==CALG_MD5 ? 16 : h->access==CALG_SHA1 ? 20 : 32;
    u32 need=a[1]==HP_HASHVAL ? size : 4,capacity=rd32(a[3]);
    wr32(a[3],need);
    if (!a[2]) return 1;
    if (capacity<need) return w_error(ERROR_MORE_DATA);
    if (a[1]!=HP_HASHVAL) { wr32(a[2],a[1]==HP_ALGID ? h->access : size); return 1; }
    HCRYPTPROV provider=0;
    HCRYPTHASH hash=0;
    DWORD bytes=size;
    BYTE *out=w_ptr(a[2],size,1),*src=h->count ? w_ptr(h->owner,h->count,0) : NULL;
    int ok=CryptAcquireContextA(&provider,NULL,NULL,PROV_RSA_AES,CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider,h->access,0,0,&hash) &&
        (!src || CryptHashData(hash,src,h->count,0)) && CryptGetHashParam(hash,HP_HASHVAL,out,&bytes,0);
    DWORD err=GetLastError();
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider,0);
    if (ok) h->manual=1;
    return ok ? 1 : w_error(err);
}

void w_state_mappings(Snapshot *s);

/* Isolated per-process window properties and input method state. The
 * offline desktop has a private clipboard and an English keyboard. */
typedef struct { u32 hwnd,atom,value; wchar_t name[128]; } Property;
typedef struct { u32 hwnd,context,open,conversion,sentence; } InputContext;
static Property props[128];
static InputContext contexts[32];
static u32 clipboard,clipboard_window,clipboard_owner;
typedef struct { u32 format,handle; } Clip;
static Clip clips[32];
static u32 clip_count,clip_sequence;

static u32 clip(WApi api,u32 format,u32 handle)
{
    if (api==A_CountClipboardFormats) return clip_count;
    if (api==A_GetClipboardOwner) return clipboard_owner;
    u32 i=0;
    while (i<clip_count && clips[i].format!=format) ++i;
    if (api==A_IsClipboardFormatAvailable) return i<clip_count;
    if (clipboard!=w_thread->tid) return w_error(1418);
    if (api==A_EmptyClipboard) {
        while (clip_count) w_heap(A_GlobalFree,&clips[--clip_count].handle);
        ++clip_sequence;
        clipboard_owner=clipboard_window;
        return 1;
    }
    if (api==A_GetClipboardData) return i<clip_count ? clips[i].handle : w_error(13);
    /* Support immediate global memory transfers only. Never share host handles. */
    if (!format || !handle || !w_heap(A_GlobalHandle,&handle)) return w_error(87);
    if (i==32) return w_error(8);
    if (i==clip_count) ++clip_count;
    else if (clips[i].handle!=handle) w_heap(A_GlobalFree,&clips[i].handle);
    ++clip_sequence;
    clips[i]=(Clip){format,handle};
    return handle;
}
int w_attached_context(u32 x) { for (u32 i=0;i<32;++i) if (contexts[i].context==x) return 1; return 0; }

static u32 property(WApi api,u32 hwnd,u32 key,u32 value)
{
    if (!hwnd || !key) return w_error(87);
    wchar_t name[128]={0};
    if (key>65535) {
        if (api==A_GetPropW || api==A_SetPropW || api==A_RemovePropW) {
            const wchar_t *text=w_utf16(key);
            if (wcslen(text)>=128) return w_error(87);
            wcscpy_s(name,128,text);
        } else if (!MultiByteToWideChar(1252,0,w_str(key),-1,name,128)) return w_error(87);
    }
    if (api==A_SetPropW) api=A_SetPropA;
    if (api==A_RemovePropW) api=A_RemovePropA;
    Property *empty=NULL;
    for (u32 i=0;i<128;++i) {
        Property *p=props+i;
        if (!p->hwnd) { empty=p; continue; }
        if (hwnd!=p->hwnd || (key<=65535 ? p->atom!=key : p->atom || _wcsicmp(name,p->name))) continue;
        if (api==A_SetPropA) { p->value=value; return 1; }
        u32 old=p->value;
        if (api==A_RemovePropA) *p=(Property){0};
        return old;
    }
    if (api!=A_SetPropA) return 0;
    if (!empty) return w_error(8);
    empty->hwnd=hwnd; empty->value=value; empty->atom=key>65535 ? 0 : key;
    wcscpy_s(empty->name,128,name); return 1;
}

void w_forget_window(u32 hwnd)
{
    for (u32 i=0;i<128;++i) if (props[i].hwnd==hwnd) props[i]=(Property){0};
    for (u32 i=0;i<32;++i) if (contexts[i].hwnd==hwnd) contexts[i]=(InputContext){0};
}

u32 w_os_ui(WApi api,const u32 *a)
{
    u32 x=a[0],y=a[1];
    switch (api) {
    case A_GetPropW: case A_SetPropW: case A_RemovePropW:
    case A_GetPropA: case A_SetPropA: case A_RemovePropA: return property(api,x,y,a[2]);
    case A_OpenClipboard:
        if (clipboard) return w_error(5);
        clipboard=w_thread->tid; clipboard_window=x; return 1;
    case A_CloseClipboard:
        if (clipboard!=w_thread->tid) return w_error(1418);
        clipboard=clipboard_window=0; return 1;
    case A_GetClipboardSequenceNumber: return clip_sequence;
    case A_RegisterClipboardFormatW: return w_message(A_RegisterWindowMessageW,a);
    case A_GetOpenClipboardWindow: return clipboard_window;
    case A_IsClipboardFormatAvailable: case A_GetClipboardData: case A_EmptyClipboard:
    case A_SetClipboardData: case A_CountClipboardFormats: case A_GetClipboardOwner:
        return clip(api,x,y);
    case A_ImmIsIME: case A_ImmGetIMEFileNameA: case A_ImmGetDefaultIMEWnd: return 0;
    case A_ImmGetCandidateListA: case A_ImmGetCandidateListW: return 0;
    case A_ImmGetCompositionStringA: case A_ImmGetCompositionStringW: return UINT32_MAX;
    case A_ImmGetVirtualKey: return 0xe5;
    case A_ImmSimulateHotKey: return w_error(6);
    case A_ImmGetContext: case A_ImmAssociateContext: case A_ImmReleaseContext:
        if (!x) return 0;
        for (u32 i=0;i<32;++i) {
            InputContext *c=contexts+i;
            if (!c->hwnd || c->hwnd!=x) continue;
            u32 old=c->context;
            if (api==A_ImmAssociateContext) c->context=y;
            return api==A_ImmReleaseContext ? (u32)(old==y) : old;
        }
        if (api==A_ImmReleaseContext) return 0;
        for (u32 i=0;i<32;++i) if (!contexts[i].hwnd) {
            u32 value=api==A_ImmGetContext ? 0x5a000001+i : y;
            contexts[i]=(InputContext){x,value,0,0,0};
            return api==A_ImmGetContext ? value : 0;
        }
        return w_error(8);
    default: break;
    }
    for (u32 i=0;i<32;++i) if (x && x==contexts[i].context) {
        InputContext *c=contexts+i;
        switch (api) {
        case A_ImmSetOpenStatus: c->open=!!y; return 1;
        case A_ImmGetOpenStatus: return c->open;
        case A_ImmSetConversionStatus: c->conversion=y; c->sentence=a[2]; return 1;
        case A_ImmGetConversionStatus:
            if (y) wr32(y,c->conversion);
            if (a[2]) wr32(a[2],c->sentence);
            return 1;
        case A_ImmNotifyIME: return y==0x15 && (a[2]==1 || a[2]==4);
        default: break;
        }
    }
    return w_error(6);
}


/* Journal I/O now, deliver its APC at the issuing thread's alertable wait. */
typedef struct { u32 tid,fn,generation,ov,n; } Pending;
static Pending queue[256];
static u32 pending;
void w_state_reads(Snapshot *s) { SAVE(queue); SAVE(pending); }

u32 w_read_ex(WApi api,const u32 *a)
{
    if (api==A_CancelIo || api==A_GetOverlappedResult) {
        if (!w_handle(a[0],W_FILE)) return w_error(6);
        /* Transfers are complete before returning. Only APC delivery
         * can be outstanding, so cancellation cannot undo the transfer. */
        if (api==A_CancelIo) return 1;
        if (!a[1] || !a[2]) return w_error(87);
        u32 status=rd32(a[1]);
        if (status==0x103) return w_error(ERROR_IO_INCOMPLETE);
        wr32(a[2],rd32(a[1]+4));
        return !status || w_error(status==0xc0000011 ? ERROR_HANDLE_EOF : ERROR_IO_DEVICE);
    }
    int positioned=api==A_ReadFile || api==A_WriteFile;
    if (!positioned && api!=A_ReadFileEx && api!=A_WriteFileEx) {
        int fired=0;
        if (a[api==A_SleepEx ? 1 : 2]) {
            for (u32 i=0;i<pending;) {
                Pending p=queue[i];
                if (p.tid!=w_thread->tid) { ++i; continue; }
                memmove(queue+i,queue+i+1,(--pending-i)*sizeof p);
                w_guard(p.fn,p.generation);
                u32 args[]={0,p.n,p.ov};
                w_callback(p.fn,args,3,0); fired=1;
            }
        }
        if (fired) return WAIT_IO_COMPLETION;
        return api==A_SleepEx ? w_os(A_Sleep,a) : w_sync(A_WaitForSingleObject,a);
    }
    WHandle *h=w_handle(a[0],W_FILE);
    if (!h) return w_error(6);
    u32 ov=a[positioned ? 4 : 3];
    if (!ov || (!positioned && (pending==256 || !w_instance(a[4])))) return w_error(87);
    /* Guest handles are dense. An odd event may itself be valid. */
    u32 event=positioned ? rd32(ov+16) : 0;
    if (event && !w_handle(event,W_EVENT)) event&=~1u;
    if (event && !w_handle(event,W_EVENT)) return w_error(6);
    u64 pos=h->position;
    u32 seek[]={a[0],rd32(ov+8),rd32(ov+12),0,FILE_BEGIN};
    if (!w_journal(A_SetFilePointerEx,seek,w_file)) return 0;
    u32 io[]={a[0],a[1],a[2],ov+4,0};
    int read=api==A_ReadFile || api==A_ReadFileEx;
    u32 ok=w_journal(read ? A_ReadFile : A_WriteFile,io,w_file),error=rd32(w_thread->teb+52);
    seek[1]=(u32)pos; seek[2]=(u32)(pos>>32);
    if (!w_journal(A_SetFilePointerEx,seek,w_file)) return 0;
    u32 n=rd32(ov+4);
    int eof=positioned && ok && read && a[2] && !n;
    wr32(ov,eof ? 0xc0000011u : ok ? 0 : 0xc0000185u);
    if (positioned && a[3]) wr32(a[3],n);
    if (event) w_sync(A_SetEvent,&event);
    if (eof || !ok) return w_error(eof ? ERROR_HANDLE_EOF : error);
    if (!positioned) queue[pending++]=(Pending){w_thread->tid,a[4],w_instance(a[4]),ov,n};
    return 1;
}

u32 w_wide_find(WApi api,const u32 *a)
{
    int ex=api==A_FindFirstFileExW,first=ex || api==A_FindFirstFileW;
    u32 alloc[]={64,320},tmp=w_heap(A_GlobalAlloc,alloc);
    if (!tmp) return first ? UINT32_MAX : 0;
    u32 args[]={a[0],tmp,0,0,0,0};
    if (ex) { memcpy(args,a,24); args[2]=tmp; }
    u32 result=w_journal(ex ? A_FindFirstFileExA : first ? A_FindFirstFileA : A_FindNextFileA,args,w_find);
    u32 dst=a[ex ? 2 : 1];
    if (first ? result!=UINT32_MAX : result!=0) {
        memset(w_ptr(dst,592,1),0,592);
        memcpy(w_ptr(dst,44,1),w_ptr(tmp,44,0),44);
        for (u32 j=0;j<274;++j) wr16(dst+44+2*j,rd8(tmp+44+j));
    }
    w_heap(A_GlobalFree,&tmp); return result;
}

void w_state_views(Snapshot *s)
{
    w_state_reads(s);
    SAVE(clips); SAVE(clip_count); SAVE(clip_sequence); SAVE(clipboard_owner);
    w_state_resources(s);
    w_state_mappings(s); SAVE(props); SAVE(contexts); SAVE(clipboard); SAVE(clipboard_window);
}
