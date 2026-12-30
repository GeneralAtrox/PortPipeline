/* Host handles stay private. Translate rename destinations through the
   same save overlay as CreateFileW, never passing guest handles or paths. */
#include "w64.h"
#include <windows.h>
#include <io.h>
#include <fcntl.h>

FILE *w_save_open(const wchar_t *path,u32 mode)
{
    HANDLE h=CreateFileW(path,GENERIC_READ|GENERIC_WRITE|DELETE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,mode,FILE_ATTRIBUTE_NORMAL,NULL);
    if(h==INVALID_HANDLE_VALUE) return NULL;
    int fd=_open_osfhandle((intptr_t)h,_O_RDWR|_O_BINARY);
    if(fd<0){CloseHandle(h);return NULL;}
    FILE *f=_wfdopen(fd,L"rb+");
    if(!f) _close(fd);
    return f;
}

/* A directory handle answers queries only. Reads from its stream fail. */
FILE *w_directory_open(const wchar_t *path,int remove)
{
    HANDLE h=CreateFileW(path,FILE_READ_ATTRIBUTES|(remove?DELETE|FILE_WRITE_ATTRIBUTES:0),FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                         NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,NULL);
    if(h==INVALID_HANDLE_VALUE) return NULL;
    int fd=_open_osfhandle((intptr_t)h,_O_RDONLY|_O_BINARY);
    if(fd<0){CloseHandle(h);return NULL;}
    FILE *f=_wfdopen(fd,L"rb");
    if(!f) _close(fd);
    return f;
}

static u64 error_code(Machine *m,u32 error){PUT(m->d.scratch+48,4,error);return 0;}

static u64 rename_save(Machine *m,HANDLE h,u64 data,u32 length,wchar_t *guest)
{
    const u32 offset=offsetof(FILE_RENAME_INFO,FileName);
    if(length<offset || GET(data+8,8)) return error_code(m,87);
    u32 bytes=(u32)GET(data+16,4);
    if(!bytes || bytes>length-offset || bytes>512 || bytes%2) return error_code(m,87);
    wchar_t src[260],dst[260],full[1024];
    memcpy(src,R(data+offset,bytes),bytes);src[bytes/2]=0;
    if(wcslen(src)!=bytes/2) return error_code(m,87);
    const wchar_t *path=!wcsncmp(src,L"\\\\?\\G:\\",7)?src+4:src;
    u64 copy=w_copy(m,path,2*(wcslen(path)+1));
    if(!copy) return error_code(m,8);
    int ok=w_path(m,copy,1,dst);
    w_free(m,copy);
    const wchar_t *name=ok?w_saved(m,dst):NULL;
    if(!name || !_wfullpath(full,dst,1024)) return error_code(m,123);
    DWORD size=(DWORD)(2*wcslen(full));
    FILE_RENAME_INFO *info=calloc(1,sizeof *info+size);
    if(!info) return error_code(m,8);
    info->ReplaceIfExists=(BOOLEAN)!!GET(data,1);
    info->FileNameLength=size;
    memcpy(info->FileName,full,size);
    ok=SetFileInformationByHandle(h,FileRenameInfo,info,(DWORD)sizeof *info+size);
    DWORD err=GetLastError();
    free(info);
    if(!ok) return error_code(m,err);
    wcscpy(guest,L"G:\\");wcscat(guest,name);
    return 1;
}

/* The name below the saves folder, the only place the guest may change. */
const wchar_t *w_saved(Machine *m,const wchar_t *path)
{
    const wchar_t *root=*m->saves?m->saves:L"saves";
    size_t n=wcslen(root);
    return !wcsncmp(path,root,n) && path[n]=='\\'?path+n+1:NULL;
}
/* Play keeps the guest's files in the host's data folder, which moves an old
   "saves" there. A folder beside the EXE is named from it, to stay short. */
int w_save_root(Machine *m,const char *data)
{
    wchar_t *root=m->saves;
    wchar_t here[260];
    if(!MultiByteToWideChar(CP_UTF8,0,data,-1,root,250)) return 0;
    DWORD n=GetCurrentDirectoryW(260,here);
    if(n && n<260 && !_wcsnicmp(root,here,n) && root[n]=='\\')
        memmove(root,root+n+1,2*wcslen(root+n));
    wcscat(root,L"\\saves");
    return 1;
}
/* Play shows the disk's own file times, so saves list in order. A check gives
   every file the start of the guest clock: new saves differ on each run. */
void w_times(Machine *m,void *out,u32 n)
{
    static const u64 start=133444736000000000ull;
    if(m->steady) for(u32 i=0;i<n;i++) memcpy((u8 *)out+8*i,&start,8);
}
u64 w_handle_info(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    FILE *f=w_file(m,a);
    if(!f || a<m->d.streams+96) return error_code(m,6);
    u32 j=(u32)((a-m->d.streams)/32);
    if(IS("GetFinalPathNameByHandleW")){
        wchar_t path[272];
        if(U(3)&~(FILE_NAME_OPENED|VOLUME_NAME_NONE)) return error_code(m,87);
        if(U(3)&VOLUME_NAME_NONE) wcscpy(path,m->d.paths[j]+2);
        else{wcscpy(path,L"\\\\?\\");wcscat(path,m->d.paths[j]);}
        size_t n=wcslen(path);
        if(!b || U(2)<=n) return n+1;
        memcpy(M(b,2*(n+1)),path,2*(n+1));return n;
    }
    if(!m->d.writable[j] || !(m->d.open[j]&1) || (m->d.open[j]==1 && fflush(f))) return error_code(m,5);
    if(!c) return error_code(m,87);
    HANDLE h=(HANDLE)_get_osfhandle(_fileno(f));
    FILE_INFO_BY_HANDLE_CLASS kind=(FILE_INFO_BY_HANDLE_CLASS)b;
    DWORD bytes;
    switch(kind){
    case FileRenameInfo:return rename_save(m,h,c,U(3),m->d.paths[j]);
    case FileDispositionInfo:bytes=sizeof(FILE_DISPOSITION_INFO);break;
    case FileBasicInfo:bytes=sizeof(FILE_BASIC_INFO);break;
    case FileEndOfFileInfo:bytes=sizeof(FILE_END_OF_FILE_INFO);break;
    default:return error_code(m,87);
    }
    if(U(3)<bytes) return error_code(m,87);
    if(!SetFileInformationByHandle(h,kind,R(c,bytes),bytes)) return error_code(m,GetLastError());
    return 1;
}
