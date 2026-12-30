#include "w32_files.h"
#include "w32_loader.h"
#include "w32_history.h"

/* Resolve paths only against the virtual drive. A relative working
 * directory is included in snapshots and never changes the host CWD. */
static char cwd[260]=GUEST_ROOT;
static u32 unique;
void w_state_cwd(Snapshot *s) { SAVE(cwd); SAVE(unique); }
const char *w_cwd(void) { return cwd; }

static char removed[256][MAX_PATH];

int w_hidden(const char *path)
{
    for (int i=0;i<256;++i) if (!_stricmp(removed[i],path)) return 1;
    return 0;
}

static u32 open_file(WApi api,const u32 *a)
{
    WPath p;
    const char *name=w_str(a[0]);
    if (api==A_CreateFileA && !_strnicmp(name,"\\\\.\\pipe\\",9)) {
        w_error(ERROR_FILE_NOT_FOUND); return UINT32_MAX;
    }
    if (!w_path(&p,name,0)) { w_error(5); return api==A_CreateFileA ? UINT32_MAX : 0; }
    if (p.disc && (api!=A_CreateFileA || a[4]!=OPEN_EXISTING || (a[5]&FILE_FLAG_DELETE_ON_CLOSE) ||
        (a[1]&~(FILE_GENERIC_READ|FILE_GENERIC_EXECUTE|GENERIC_READ|GENERIC_EXECUTE)))) {
        w_error(ERROR_WRITE_PROTECT);
        return api==A_CreateFileA ? UINT32_MAX : 0;
    }
    int media=(p.disc || !w_hidden(p.media)) && GetFileAttributesA(p.media)!=INVALID_FILE_ATTRIBUTES;
    int saved=!p.disc && GetFileAttributesA(p.save)!=INVALID_FILE_ATTRIBUTES;
    int exists=media || saved;
    if (api==A_CreateDirectoryA) {
        if (exists) return w_error(183);
        if (!w_safe(p.save,1)) return w_error(5);
        return CreateDirectoryA(p.save,NULL) ? 1 : w_error(GetLastError());
    }
    if (api==A_DeleteFileA) {
        if (!exists) return w_error(2);
        if (saved && !DeleteFileA(p.save)) return w_error(GetLastError());
        if (media) {
            for (int i=0;i<256;++i) if (!removed[i][0]) {
                strcpy_s(removed[i],MAX_PATH,p.media); return 1;
            }
            return w_error(8);
        }
        return 1;
    }
    if (api==A_MoveFileA || api==A_MoveFileExA) {
        DWORD flags=api==A_MoveFileA ? 0 : a[2];
        if (!a[1] || (flags&~(MOVEFILE_REPLACE_EXISTING|MOVEFILE_COPY_ALLOWED|MOVEFILE_WRITE_THROUGH)))
            return w_error(87);
        WPath dest;
        if (!exists) return w_error(2);
        if (!w_path(&dest,w_str(a[1]),0)) return w_error(5);
        if (dest.disc) return w_error(ERROR_WRITE_PROTECT);
        if (!_stricmp(p.save,dest.save) && api==A_MoveFileExA) return w_error(183);
        int replace=(flags&MOVEFILE_REPLACE_EXISTING)!=0;
        if (replace && GetFileAttributesA(dest.save)!=INVALID_FILE_ATTRIBUTES && !w_private_file(dest.save))
            return w_error(5);
        if (!replace && !w_hidden(dest.media) && GetFileAttributesA(dest.media)!=INVALID_FILE_ATTRIBUTES)
            return w_error(183);
        int slot=0;
        if (media) {
            while (slot<256 && removed[slot][0]) ++slot;
            if (slot==256) return w_error(8);
        }
        if (!(saved ? MoveFileExA(p.save,dest.save,flags) : CopyFileA(p.media,dest.save,!replace)))
            return w_error(GetLastError());
        if (media) strcpy_s(removed[slot],MAX_PATH,p.media);
        return 1;
    }
    u32 mode=a[4],access=a[1]&(GENERIC_READ|GENERIC_WRITE);
    if (p.disc && (a[1]&FILE_READ_DATA)) access=GENERIC_READ;
    if (w_trace || w_headless) fprintf(stderr,"open %s disposition=%u\n",name,mode);
    if (mode<1 || mode>5) { w_error(87); return UINT32_MAX; }
    if (exists && mode==CREATE_NEW) { w_error(80); return UINT32_MAX; }
    if (!exists && (mode==OPEN_EXISTING || mode==TRUNCATE_EXISTING)) { w_error(2); return UINT32_MAX; }
    int writing=(access&GENERIC_WRITE) || mode==CREATE_ALWAYS || mode==TRUNCATE_EXISTING || !exists;
    if (writing && (!w_safe(p.save,1) || (saved && !w_private_file(p.save)))) { w_error(5); return UINT32_MAX; }
    if (writing && media && !saved && mode!=CREATE_ALWAYS) {
        if (!CopyFileA(p.media,p.save,TRUE)) { w_error(GetLastError()); return UINT32_MAX; }
        SetFileAttributesA(p.save,FILE_ATTRIBUTE_NORMAL);
    }
    int overlay=saved || writing;
    if (!writing && mode==OPEN_ALWAYS) mode=OPEN_EXISTING;
    DWORD flags=!overlay && access==GENERIC_READ ? FILE_FLAG_OVERLAPPED : FILE_ATTRIBUTE_NORMAL;
    HANDLE file=CreateFileA(overlay ? p.save : p.media,access,a[2]&7,NULL,mode,flags,NULL);
    if (file==INVALID_HANDLE_VALUE) { w_error(GetLastError()); return UINT32_MAX; }
    u32 id=w_new(W_FILE,file);
    WHandle *h=w_handle(id,W_FILE);
    h->access=access; h->share=a[2]&7; h->overlay=(u32)overlay;
    if (w_media(h)) {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(file,&info)) {
            DWORD error=GetLastError();
            w_close(id); w_error(error); return UINT32_MAX;
        }
        h->length=((u64)info.nFileSizeHigh<<32)|info.nFileSizeLow;
        memcpy(&h->modified,&info.ftLastWriteTime,8);
    }
    if (!_strnicmp(name,"LOCAL:",6)) name+=6;
    if (!w_resolve_file(h->name,name)) w_fail("file identity",id);
    if (w_trace || w_headless) fprintf(stderr,"opened %s %s id=%u\n",overlay ? "overlay" : "media",name,id);
    w_error(exists && (a[4]==CREATE_ALWAYS || a[4]==OPEN_ALWAYS) ? 183 : 0);
    return id;
}

u32 w_file(WApi api,const u32 *a)
{
    if (api==A_CreateFileA || api==A_CreateDirectoryA || api==A_DeleteFileA || api==A_MoveFileA || api==A_MoveFileExA)
        return open_file(api,a);
    WHandle *h=w_handle(a[0],W_FILE);
    if (!h && api==A_WriteFile && (a[0]==2 || a[0]==3)) return w_console(A_WriteConsoleA,a);
    if (api==A_GetFileSize || api==A_GetFileSizeEx) {
        LARGE_INTEGER size;
        if (!h || !GetFileSizeEx(h->data,&size)) {
            w_error(h ? GetLastError() : 6);
            return api==A_GetFileSize ? UINT32_MAX : 0;
        }
        w_error(0);
        if (api==A_GetFileSizeEx) {
            if (!a[1]) return w_error(87);
            memcpy(w_ptr(a[1],8,1),&size,8);
            return 1;
        }
        if (a[1]) wr32(a[1],(u32)size.HighPart);
        return size.LowPart;
    }
    if (!h) { w_error(6); return api==A_SetFilePointer ? UINT32_MAX : 0; }
    if (api==A_FlushFileBuffers || api==A_SetEndOfFile) {
        if (!h->overlay || !(h->access&GENERIC_WRITE)) return w_error(5);
        return (api==A_SetEndOfFile ? SetEndOfFile(h->data) : FlushFileBuffers(h->data)) ? 1 : w_error(GetLastError());
    }
    if (api==A_GetFileInformationByHandle) {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h->data,&info)) return w_error(GetLastError());
        info.dwVolumeSerialNumber=h->name[0]=='D' ? 2 : 1;
        if (h->name[0]=='D') info.dwFileAttributes|=FILE_ATTRIBUTE_READONLY;
        memcpy(w_ptr(a[1],sizeof info,1),&info,sizeof info);
        return 1;
    }
    if (api==A_GetFileTime) {
        FILETIME times[3];
        if (!GetFileTime(h->data,times,times+1,times+2)) return w_error(GetLastError());
        for (u32 i=0;i<3;++i) if (a[i+1]) memcpy(w_ptr(a[i+1],8,1),times+i,8);
        return 1;
    }
    if (api==A_SetFilePointer || api==A_SetFilePointerEx) {
        int ex=api==A_SetFilePointerEx;
        LARGE_INTEGER distance,pos;
        distance.LowPart=a[1];
        distance.HighPart=ex ? (s32)a[2] : a[2] ? (s32)rd32(a[2]) : (s32)a[1]>>31;
        u32 origin=a[ex ? 4 : 3];
        if (w_media(h) && origin==FILE_CURRENT) {
            distance.QuadPart=(s64)((u64)distance.QuadPart+h->position);
            origin=FILE_BEGIN;
        }
        if (!SetFilePointerEx(h->data,distance,&pos,origin)) {
            w_error(GetLastError()); return ex ? 0 : UINT32_MAX;
        }
        if (ex) {
            if (a[3]) memcpy(w_ptr(a[3],8,1),&pos,8);
        } else if (a[2]) wr32(a[2],(u32)pos.HighPart);
        if (w_trace || w_headless) fprintf(stderr,"seek %s %lld\n",h->name,pos.QuadPart);
        h->position=(u64)pos.QuadPart;
        w_error(0); return ex ? 1 : pos.LowPart;
    }
    int read=api==A_ReadFile;
    if (a[4] || !a[3]) return w_error(87);
    wr32(a[3],0);
    if (!(h->access & (read ? GENERIC_READ : GENERIC_WRITE))) return w_error(5);
    if (!a[2]) return 1;
    void *buf=w_ptr(a[1],a[2],read);
    DWORD count;
    if (!(w_media(h) ? w_media_read(h,buf,a[2],h->position,&count) :
          read ? ReadFile(h->data,buf,a[2],&count,NULL) : WriteFile(h->data,buf,a[2],&count,NULL)))
        return w_error(GetLastError());
    h->position+=count;
    wr32(a[3],count);
    if (w_trace || w_headless) fprintf(stderr,"%s %s %lu\n",read ? "read" : "write",h->name,count);
    return 1;
}

#include "w32_profile.h"

/* Changes to the disk that a replay must report again without making. */
static u32 change(WApi api,const u32 *a)
{
    if (api==A_SetFileTime || api==A_LockFile || api==A_UnlockFile) {
        WHandle *h=w_handle(a[0],W_FILE);
        if (!h || !h->data) return w_error(6);
        if (api==A_SetFileTime) {
            if (!h->overlay || !(h->access&GENERIC_WRITE)) return w_error(5);
            FILETIME t[3],*ptr[3]={0};
            for (u32 i=0;i<3;++i) if (a[1+i]) {
                memcpy(t+i,w_ptr(a[1+i],8,0),8); ptr[i]=t+i;
            }
            if (!SetFileTime(h->data,ptr[0],ptr[1],ptr[2])) return w_error(GetLastError());
            w_io_barrier(); return 1;
        }
        if (!h->overlay) return w_error(5);
        BOOL ok=api==A_LockFile ? LockFile(h->data,a[1],a[2],a[3],a[4]) :
            UnlockFile(h->data,a[1],a[2],a[3],a[4]);
        return ok ? 1 : w_error(GetLastError());
    }
    WPath path;
    char full[260];
    if (!w_resolve_file(full,w_str(a[0])) || !full[3] || !w_path(&path,full,0)) return w_error(5);
    if (api==A_RemoveDirectoryA || api==A_RemoveDirectoryW) {
        if (!RemoveDirectoryA(path.save)) return w_error(GetLastError());
    } else if (!w_private_file(path.save)) return w_error(5);
    else if (!SetFileAttributesA(path.save,a[1]&0x27)) return w_error(GetLastError());
    w_io_barrier(); return 1;
}

u32 w_path_api(WApi api,const u32 *a)
{
    WPath path;
    if (api==A_GetPrivateProfileStringA) return w_profile(api,a);
    if (api==A_SetFileTime || api==A_LockFile || api==A_UnlockFile) return w_journal(api,a,change);
    char full[260];
    if (!a[0] || !w_resolve_file(full,w_str(a[0]))) return w_error(123);
    if (api==A_GetFullPathNameA || api==A_GetFullPathNameW) {
        if (full[0]=='D' && full[3] && !w_path(&path,full,1)) return w_error(ERROR_ACCESS_DENIED);
        u32 n=(u32)strlen(full),wide=api==A_GetFullPathNameW;
        if (n>=a[1]) return n+1;
        if (wide) for (u32 i=0;i<=n;++i) wr16(a[2]+2*i,(u8)full[i]);
        else memcpy(w_ptr(a[2],n+1,1),full,n+1);
        u32 part=(u32)(strrchr(full,'\\')+1-full);
        if (a[3]) wr32(a[3],part<n ? a[2]+part*(1+wide) : 0);
        return n;
    }
    if (api==A_GetTempFileNameA) {
        char file[260];
        for (u32 i=0;i<65535;++i) {
            u32 n=a[2] ? a[2]&65535 : (unique=unique%65535+1);
            int len=snprintf(file,sizeof file,"%s%s%.3s%04x.tmp",full,full[3] ? "\\" : "",w_str(a[1]),n);
            if (len<0 || len>=260) return w_error(206);
            memcpy(w_ptr(a[3],(u32)len+1,1),file,(size_t)len+1);
            if (a[2]) return n;
            u32 args[]={a[3],GENERIC_WRITE,0,0,CREATE_NEW,0,0};
            u32 handle=w_journal(A_CreateFileA,args,w_file);
            if (handle!=UINT32_MAX) { w_close(handle); return n; }
            if (rd32(w_thread->teb+52)!=80) return 0;
        }
        return w_error(80);
    }
    if (api==A_SetCurrentDirectoryA || api==A_SetCurrentDirectoryW) {
        if (full[3]) {
            u32 attr=w_extended(A_GetFileAttributesA,(u32[]){a[0],0,0});
            if (attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY)) return w_error(3);
        }
        strcpy_s(cwd,sizeof cwd,full); return 1;
    }
    if (full[0]=='D') return w_error(ERROR_WRITE_PROTECT);
    return w_journal(api,a,change);
}

u32 w_copy_file(WApi api,const u32 *a)
{
    (void)api; u32 p=a[0],q=a[1],r=a[2];
    u32 in[]={p,GENERIC_READ,1,0,3,0,0},out[]={q,GENERIC_WRITE,0,0,r ? 1u : 2u,0,0};
    u32 src=w_journal(A_CreateFileA,in,w_file);
    if (src==UINT32_MAX) return 0;
    u32 dst=w_journal(A_CreateFileA,out,w_file),ok=0;
    if (dst!=UINT32_MAX) {
        u32 alloc[]={0,65536},buf=w_heap(A_GlobalAlloc,alloc);
        u32 io[]={src,buf,65536,w_thread->cpu.esp-16,0};
        while (buf && w_journal(A_ReadFile,io,w_file)) {
            u32 n=rd32(io[3]);
            if (!n) { ok=1; break; }
            u32 put[]={dst,buf,n,io[3],0};
            if (!w_journal(A_WriteFile,put,w_file) || rd32(io[3])!=n) break;
        }
        if (buf) w_heap(A_GlobalFree,&buf);
        w_close(dst);
    }
    w_close(src); return ok;
}
