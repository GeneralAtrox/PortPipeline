/* Immutable media uses explicit offsets throughout. Mapping faults never
 * reposition a guest handle or wait on another pending read's event. */
#include "w32_files.h"
#include "w32_threads.h"

int w_media_read(WHandle *h,void *dst,u32 size,u64 offset,DWORD *got)
{
    OVERLAPPED ov={0};
    *got=0;
    if (offset>=h->length) return 1;
    if (size>h->length-offset) size=(u32)(h->length-offset);
    ov.Offset=(DWORD)offset; ov.OffsetHigh=(DWORD)(offset>>32);
    ov.hEvent=CreateEventW(NULL,TRUE,FALSE,NULL);
    if (!ov.hEvent) return 0;
    BOOL ok=ReadFile(h->data,dst,size,NULL,&ov);
    if (ok || GetLastError()==ERROR_IO_PENDING) ok=GetOverlappedResult(h->data,&ov,got,TRUE);
    DWORD error=GetLastError();
    CloseHandle(ov.hEvent);
    SetLastError(error);
    return ok;
}

/* Temporary historical replay can encounter an exclusively opened live
 * file. Duplicate its handle and keep the parked owner's reference intact. */
static WHandle parked[512];

void w_media_park(int park)
{
    if (park) memcpy(parked,handles,sizeof handles);
    else {
        for (u32 i=1;i<512;++i)
            if (handles[i].type==W_FILE && handles[i].data) CloseHandle(handles[i].data);
        memset(parked,0,sizeof parked);
    }
}

void w_media_restore(WHandle *h)
{
    WPath path;
    if (!w_path(&path,h->name,0)) w_fail("restore media path",0);
    HANDLE f=INVALID_HANDLE_VALUE;
    for (u32 i=1;i<512;++i) {
        WHandle *p=parked+i;
        if (p->type==W_FILE && w_media(p) && !_stricmp(p->name,h->name)) {
            HANDLE self=GetCurrentProcess();
            if (!DuplicateHandle(self,p->data,self,&f,0,FALSE,DUPLICATE_SAME_ACCESS))
                w_fail("parked media",i);
            break;
        }
    }
    if (f==INVALID_HANDLE_VALUE)
        f=CreateFileA(path.media,GENERIC_READ,h->share,NULL,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,NULL);
    BY_HANDLE_FILE_INFORMATION info;
    if (f==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(f,&info) ||
        h->length!=(((u64)info.nFileSizeHigh<<32)|info.nFileSizeLow) ||
        memcmp(&h->modified,&info.ftLastWriteTime,8)) w_fail("media changed during replay",0);
    h->data=f;
}
