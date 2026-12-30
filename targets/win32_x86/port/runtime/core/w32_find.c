#include "w32_files.h"

typedef struct {
    WPath path;
    HANDLE search;
    int media;
    u32 options;
} Search;

void w_find_close(void *data)
{
    Search *s=data;
    if (s->search!=INVALID_HANDLE_VALUE) FindClose(s->search);
    free(s);
}

static int exists(const char *pattern,const char *name,int hidden)
{
    char file[MAX_PATH];
    size_t n=(size_t)(strrchr(pattern,'\\')+1-pattern);
    if (n+strlen(name)>=MAX_PATH) return 1;
    memcpy(file,pattern,n);
    strcpy_s(file+n,MAX_PATH-n,name);
    return hidden ? w_hidden(file) : GetFileAttributesA(file)!=INVALID_FILE_ATTRIBUTES;
}

static int next(Search *s,u32 out)
{
    WIN32_FIND_DATAA d;
    _Static_assert(sizeof d==320,"FIND_DATAA ABI");
    if (s->path.disc && !s->media) s->media=1;
    while (s->media<2) {
        memset(&d,0,sizeof d);
        if (s->search==INVALID_HANDLE_VALUE)
            s->search=FindFirstFileA(s->media ? s->path.media : s->path.save,&d);
        else if (!FindNextFileA(s->search,&d)) {
            FindClose(s->search); s->search=INVALID_HANDLE_VALUE;
        }
        if (s->search==INVALID_HANDLE_VALUE) { ++s->media; continue; }
        if (d.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (!s->media && !_strnicmp(d.cFileName,".w32-registry",13)) continue;
        if (s->path.disc) d.dwFileAttributes|=FILE_ATTRIBUTE_READONLY;
        else if (s->media && (exists(s->path.save,d.cFileName,0) || exists(s->path.media,d.cFileName,1))) continue;
        if ((s->options&2) && !(d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (s->options&1) d.cAlternateFileName[0]=0;
        if (out) memcpy(w_ptr(out,sizeof d,1),&d,sizeof d);
        return 1;
    }
    return 0;
}

u32 w_find(WApi api,const u32 *a)
{
    if (api==A_FindFirstFileA || api==A_FindFirstFileExA) {
        int ex=api==A_FindFirstFileExA;
        if (ex && (a[1]>1 || !a[2] || a[3]>1 || a[4] || (a[5]&~2u))) {
            w_error(87); return UINT32_MAX;
        }
        Search *s=calloc(1,sizeof *s);
        if (!s) { w_error(8); return UINT32_MAX; }
        s->options=ex ? a[1]|(a[3]<<1) : 0;
        s->search=INVALID_HANDLE_VALUE;
        if (!w_path(&s->path,w_str(a[0]),1) || !next(s,a[ex ? 2 : 1])) {
            w_find_close(s); w_error(2); return UINT32_MAX;
        }
        u32 id=w_new(W_FIND,s);
        WHandle *h=w_handle(id,W_FIND);
        const char *pattern=w_str(a[0]);
        if (!_strnicmp(pattern,"LOCAL:",6)) strcpy_s(h->name,sizeof h->name,pattern);
        else if (!w_resolve_file(h->name,pattern)) w_fail("find pattern",id);
        h->access=s->options;
        h->count=1;
        return id;
    }
    WHandle *h=w_handle(a[0],W_FIND);
    if (!h) return w_error(6);
    if (api==A_FindClose) { w_close(a[0]); return 1; }
    if (!next(h->data,a[1])) return w_error(18);
    ++h->count;
    return 1;
}

/* Resume an enumeration without writing the guest's last find record. */
void w_find_resume(WHandle *h)
{
    Search *s=calloc(1,sizeof *s);
    if (!s || !w_path(&s->path,h->name,1)) w_fail("restore search",0);
    s->search=INVALID_HANDLE_VALUE;
    s->options=h->access;
    for (u32 i=0;i<h->count;++i) if (!next(s,0)) w_fail("changed directory",i);
    h->data=s;
}
