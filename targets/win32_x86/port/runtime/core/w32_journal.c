/* Replay file results without touching either tree or advancing live
 * handles. Persistent changes fence off earlier commit points. */
#include "w32_files.h"
#include "w32_history.h"
#include "w32_threads.h"

typedef struct {
    WApi api;
    u32 arg,result,error,size,count,overlay;
    u64 offset,times[3];
    u8 *bytes;
} Record;
static Record *rows;
static u32 count,capacity,at;

u32 w_journal_count(void) { return count; }

void w_io_cursor(Snapshot *s)
{
    u32 cursor=count;
    SAVE(cursor);
    if (!s->load) return;
    at=cursor;
    for (u32 i=1;i<512;++i) {
        WHandle *h=handles+i;
        if (h->type==W_FILE || h->type==W_FIND) h->data=NULL;
        if (h->type==W_FILE && w_media(h)) w_media_restore(h);
    }
}

void w_io_reset(int commit)
{
    if (commit) while (count>at) free(rows[--count].bytes);
    at=0;
}

void w_files_resume(void)
{
    for (u32 i=1;i<512;++i) {
        WHandle *h=handles+i;
        if (h->type==W_FIND) w_find_resume(h);
        if (h->type!=W_FILE || h->data) continue;
        if (w_media(h)) { w_media_restore(h); continue; }
        WPath path;
        if (!w_path(&path,h->name,0)) w_fail("restore path",i);
        if ((h->access&GENERIC_WRITE) && (!h->overlay || !w_private_file(path.save)))
            w_fail("restore writable file",i);
        HANDLE f=CreateFileA(h->overlay ? path.save : path.media,h->access,h->share,
                             NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        LARGE_INTEGER offset;
        offset.QuadPart=(s64)h->position;
        if (f==INVALID_HANDLE_VALUE || !SetFilePointerEx(f,offset,NULL,FILE_BEGIN))
            w_fail("restore file",i);
        h->data=f;
    }
}

static u32 replay(WApi api,const u32 *a)
{
    if (at>=count) w_fail("file tape exhausted",api);
    Record *r=rows+at++;
    if (r->api!=api || r->arg!=a[0]) {
        fprintf(stderr,"file tape row %u has call %u(%08x), replay made %u(%08x)\n",at-1,r->api,r->arg,api,a[0]);
        w_fail("file tape mismatch",api);
    }
    u32 result=r->result;
    if ((api==A_CreateFileA || api==A_FindFirstFileA || api==A_FindFirstFileExA) && result!=UINT32_MAX) {
        u32 type=api==A_CreateFileA ? W_FILE : W_FIND;
        if (w_new(type,NULL)!=result) w_fail("replayed file handle",result);
        WHandle *h=w_handle(result,type);
        strcpy_s(h->name,sizeof h->name,w_str(a[0]));
        if (type==W_FIND) {
            if (_strnicmp(h->name,"LOCAL:",6) && !w_resolve_file(h->name,w_str(a[0])))
                w_fail("find replay path",result);
            h->access=api==A_FindFirstFileExA ? a[1]|(a[3]<<1) : 0;
            h->count=1;
        }
        else {
            h->access=r->count;
            h->share=a[2]&7; h->overlay=r->overlay;
            const char *name=w_str(a[0]);
            if (!_strnicmp(name,"LOCAL:",6)) name+=6;
            if (!w_resolve_file(h->name,name)) w_fail("replay path",result);
            h->length=r->times[0]; h->modified=r->times[1];
            if (w_media(h)) w_media_restore(h);
        }
    }
    if (api==A_FindNextFileA && result) {
        WHandle *h=w_handle(a[0],W_FIND);
        if (!h) w_fail("find replay",a[0]);
        ++h->count;
    }
    if (api==A_FindClose && result) w_close(a[0]);
    if (api==A_SetFilePointer || api==A_SetFilePointerEx || api==A_ReadFile || api==A_WriteFile) {
        WHandle *h=w_handle(a[0],W_FILE);
        if (h) h->position=r->offset;
        if (api==A_SetFilePointerEx) {
            if (result && a[3]) memcpy(w_ptr(a[3],8,1),&r->offset,8);
        } else if (api==A_SetFilePointer) {
            if (!r->error && a[2]) wr32(a[2],(u32)(r->offset>>32));
        } else if (a[3]) wr32(a[3],r->count);
    }
    if (api==A_GetFileTime && result)
        for (u32 i=0;i<3;++i) if (a[i+1]) memcpy(w_ptr(a[i+1],8,1),r->times+i,8);
    if ((api==A_CryptGenRandom || api==A_UuidCreate) && r->count!=a[2]) w_fail("random length",a[2]);
    if (r->size) memcpy(w_ptr(a[api==A_FindFirstFileExA ? 2 : 1],r->size,1),r->bytes,r->size);
    w_error(r->error);
    return result;
}

static Record *append(void)
{
    if (count==capacity) {
        capacity+=1024;
        rows=realloc(rows,capacity*sizeof *rows);
        if (!rows) w_fail("file journal",capacity);
    }
    return rows+count++;
}

u32 w_journal(WApi api,const u32 *a,WHandler *fn)
{
    /* Media contents and cursor are deterministic, including relative
     * seeks. No tape entry or payload per read, even for a partial EOF. */
    if ((api==A_ReadFile || api==A_SetFilePointer || api==A_SetFilePointerEx ||
         api==A_GetFileSize || api==A_GetFileSizeEx) && w_media(w_handle(a[0],W_FILE)))
        return fn(api,a);
    if (api==A_CreateFileA) w_clock_due();
    if (w_replaying) return replay(api,a);
    u32 result=fn(api,a);
    Record r={api,a[0],result,rd32(w_thread->teb+52),0,0,0,0,{0},NULL};
    if (api==A_GetFileSize && a[1] && !r.error) r.size=4;
    if (api==A_GetFileSizeEx && result) r.size=8;
    if (api==A_GetFileAttributesExA && result) r.size=sizeof(WIN32_FILE_ATTRIBUTE_DATA);
    if (api==A_GetFileInformationByHandle && result) r.size=sizeof(BY_HANDLE_FILE_INFORMATION);
    if (api==A_CreateFileA && result!=UINT32_MAX) {
        WHandle *h=w_handle(result,W_FILE);
        r.overlay=h->overlay; r.count=h->access;
        r.times[0]=h->length; r.times[1]=h->modified;
        /* "Open or create" of a file the game shipped with changes nothing. */
        if ((h->access&GENERIC_WRITE) || (a[4]!=OPEN_EXISTING && h->overlay)) w_io_barrier();
    }
    if ((api==A_CreateDirectoryA || api==A_DeleteFileA || api==A_MoveFileA || api==A_MoveFileExA ||
         api==A_SetEndOfFile || api==A_WriteFile) && result)
        w_io_barrier();
    if (api==A_SetFilePointer || api==A_SetFilePointerEx || api==A_ReadFile || api==A_WriteFile) {
        WHandle *h=w_handle(a[0],W_FILE);
        if (h) r.offset=h->position;
        if ((api==A_ReadFile || api==A_WriteFile) && a[3]) r.count=rd32(a[3]);
        if (api==A_ReadFile && result) r.size=r.count;
    }
    if (((api==A_FindFirstFileA || api==A_FindFirstFileExA) && result!=UINT32_MAX) ||
        (api==A_FindNextFileA && result)) r.size=320;
    if (api==A_GetFileTime && result)
        for (u32 i=0;i<3;++i) if (a[i+1]) memcpy(r.times+i,w_ptr(a[i+1],8,0),8);
    if (api==A_CryptGenRandom || api==A_UuidCreate) {
        r.count=a[2];
        if (api==A_CryptGenRandom ? result!=0 : !result) r.size=r.count;
    }
    if (r.size) {
        r.bytes=malloc(r.size);
        if (!r.bytes) w_fail("file recording",r.size);
        memcpy(r.bytes,w_ptr(a[api==A_FindFirstFileExA ? 2 : 1],r.size,0),r.size);
    }
    *append()=r;
    return result;
}
