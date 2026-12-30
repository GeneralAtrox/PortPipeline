#include "w32_files.h"
#include "w32_loader.h"
#include "w32_history.h"
#include "w32_threads.h"

typedef struct { u32 refs; char name[256]; } Atom;
static Atom atoms[256];
void w_state_desktop(Snapshot *s);
void w_state_controls(Snapshot *s);
void w_state_menu(Snapshot *s);
void w_state_classic(Snapshot *s)
{
    SAVE(atoms); w_state_desktop(s); w_state_controls(s); w_state_menu(s);
}

static u32 atom(WApi api,const u32 *a)
{
    u32 id=a[0]-0xc000;
    if (api==A_GlobalAddAtomA || api==A_GlobalFindAtomA) {
        if (a[0]<65536) return a[0]<0xc000 ? a[0] : w_error(87);
        const char *name=w_str(a[0]);
        if (!*name || strlen(name)>255) return w_error(87);
        id=256;
        for (u32 i=0;i<256;++i) {
            if (atoms[i].refs && !_stricmp(atoms[i].name,name)) { id=i; break; }
            if (!atoms[i].refs && id==256) id=i;
        }
        if (api==A_GlobalFindAtomA) return id<256 && atoms[id].refs ? id+0xc000 : w_error(2);
        if (id==256) return w_error(8);
        strcpy_s(atoms[id].name,256,name); ++atoms[id].refs;
        return 0xc000+id;
    }
    if (id>=256 || !atoms[id].refs) return w_error(6);
    if (api==A_GlobalDeleteAtom) { --atoms[id].refs; return 0; }
    if (!a[2]) return 0;
    strncpy_s((char *)w_ptr(a[1],a[2],1),a[2],atoms[id].name,_TRUNCATE);
    return (u32)strlen(w_str(a[1]));
}

static u32 open_legacy(WApi api,const u32 *a)
{
    u32 name=a[0],of=api==A_OpenFile ? a[1] : 0,flags=of ? a[2] : a[1];
    if (of) {
        if (flags&OF_REOPEN) name=of+8;
        else {
            memset(w_ptr(of,136,1),0,136); wr8(of,136); wr8(of+1,1);
            u32 path[]={name,128,of+8,0};
            if (w_path_api(A_GetFullPathNameA,path)>=128) { wr16(of+2,206); return UINT32_MAX; }
        }
        if (flags&OF_PARSE) return 0;
        if (flags&OF_DELETE) return w_journal(A_DeleteFileA,&name,w_file) ? 1 : UINT32_MAX;
    }
    u32 access=flags&OF_CREATE ? GENERIC_READ|GENERIC_WRITE :
        (flags&3)==1 ? GENERIC_WRITE : (flags&3)==2 ? GENERIC_READ|GENERIC_WRITE : GENERIC_READ;
    u32 args[]={name,access,3,0,flags&OF_CREATE ? CREATE_ALWAYS : OPEN_EXISTING,0,0};
    u32 h=w_journal(A_CreateFileA,args,w_file);
    if (h==UINT32_MAX) { if (of) wr16(of+2,rd32(w_thread->teb+52)); }
    else if (flags&OF_EXIST) w_close(h);
    return h;
}

static u32 search(const u32 *a)
{
    const char *name=w_str(a[1]),*ext=a[2] && !strchr(name,'.') ? w_str(a[2]) : "";
    const char *paths=a[0] ? w_str(a[0]) : ".";
    while (*paths) {
        size_t n=strcspn(paths,";");
        char file[260];
        if (n+strlen(name)+strlen(ext)+2>sizeof file) return w_error(206);
        if (strchr(name,':') || *name=='\\') snprintf(file,sizeof file,"%s%s",name,ext);
        else snprintf(file,sizeof file,"%.*s\\%s%s",(int)n,paths,name,ext);
        u32 p=w_string(file),args[]={p,a[3],a[4],a[5]};
        if (w_extended(A_GetFileAttributesA,&p)!=UINT32_MAX) return w_path_api(A_GetFullPathNameA,args);
        paths+=n; if (*paths) ++paths;
    }
    return w_error(2);
}

u32 w_classic(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1];
    switch (api) {
    case A_GlobalFindAtomA: case A_GlobalAddAtomA: case A_GlobalGetAtomNameA: case A_GlobalDeleteAtom: return atom(api,a);
    case A_GetProcessVersion: return 0x40000;
    case A_GetStringTypeExA: return w_nls(A_GetStringTypeA,a);
    case A_IsDBCSLeadByte: return 0; /* CP1252 */
    case A_IsBadStringPtrA: case A_IsBadStringPtrW: {
        u32 step=api==A_IsBadStringPtrA ? 1 : 2;
        while (q--) {
            if (!w_span(p,step,0)) return 1;
            if (!(step==1 ? rd8(p) : rd16(p))) break;
            p+=step;
        }
        return 0;
    }
    case A_lstrcmpA: return (u32)strcmp(w_str(p),w_str(q));
    case A_lstrcpynA:
        if (a[2]) {
            u32 n=(u32)strlen(w_str(q));
            if (n>=a[2]) n=a[2]-1;
            if (n) memmove(w_ptr(p,n,1),w_ptr(q,n,0),n);
            wr8(p+n,0);
        }
        return p;
    case A_GetShortPathNameA: {
        u32 n=(u32)strlen(w_str(p));
        if (n>=a[2]) return n+1;
        memmove(w_ptr(q,n+1,1),w_str(p),n+1); return n;
    }
    case A_SearchPathA: return search(a);
    case A_GetProfileIntA: case A_GetPrivateProfileIntA: case A_WritePrivateProfileStringA:
        return w_profile(api,a);
    case A_OpenFile: case A__lopen: return open_legacy(api,a);
    case A__lread: {
        u32 io[]={p,q,a[2],w_thread->cpu.esp-16,0};
        return w_journal(A_ReadFile,io,w_file) ? rd32(io[3]) : UINT32_MAX;
    }
    case A__llseek: {
        u32 args[]={p,q,0,a[2]};
        return w_journal(A_SetFilePointer,args,w_file);
    }
    case A__lclose:
        if (!w_handle(p,W_FILE)) return UINT32_MAX;
        w_close(p); return 0;
    case A_SuspendThread: {
        WHandle *h=w_handle(p,W_THREAD);
        if (!h || !h->data || h->data==w_thread) return UINT32_MAX;
        WThread *t=h->data;
        return t->suspended<127 ? t->suspended++ : UINT32_MAX;
    }
    case A_WinExec: case A_LoadModule: return 2; /* no child process */
    default: return w_error(120);
    }
}
