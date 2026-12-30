#include "ucrt.h"
#include <windows.h>
#include <sys/stat.h>
#include <direct.h>
#include <io.h>

/* Zero all padding, avoid publishing host device, drive and time metadata. */
static u64 stat_info(Machine *m,const char *name,u64 dst,const wchar_t *path)
{
    s64 length;
    int directory=0;
    if(IS("_fstat64i32")){
        u64 fd=A(0);
        FILE *f=fd>=3 && fd<64?w_file(m,m->d.streams+32*fd):NULL;
        if(!f) return uc_fail(m,EBADF,BAD64);
        fflush(f);length=_filelengthi64(_fileno(f));
    }else{
        WIN32_FILE_ATTRIBUTE_DATA data;
        if(!GetFileAttributesExW(path,GetFileExInfoStandard,&data)) return uc_fail(m,ENOENT,BAD64);
        directory=!!(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY);
        length=(s64)(((u64)data.nFileSizeHigh<<32)|data.nFileSizeLow);
    }
    if(length<0 || (!IS("_stat32i64") && length>INT_MAX)) return uc_fail(m,ERANGE,BAD64);
    u16 mode=(u16)((directory?_S_IFDIR:_S_IFREG)|_S_IREAD|_S_IWRITE);
    if(IS("_stat32i64")){
        struct _stat32i64 st;
        memset(&st,0,sizeof st);
        st.st_size=length;st.st_mode=mode;st.st_nlink=1;
        st.st_atime=st.st_ctime=st.st_mtime=1700000000;
        memcpy(M(dst,sizeof st),&st,sizeof st);
    }else{
        struct _stat64i32 st;
        memset(&st,0,sizeof st);
        st.st_size=(long)length;st.st_mode=mode;st.st_nlink=1;
        st.st_atime=st.st_ctime=st.st_mtime=1700000000;
        memcpy(M(dst,sizeof st),&st,sizeof st);
    }
    return 0;
}

u64 uc_path(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),cap=A(2);
    if(IS("_fstat64i32")) return stat_info(m,name,b,NULL);
    wchar_t x[260],y[260];
    if(IS("_wrmdir")){
        if(!a) return uc_fail(m,EINVAL,BAD64);
        if(w_files(m,"RemoveDirectoryW")) return 0;
        DWORD error=(DWORD)GET(m->d.scratch+48,4);
        return uc_fail(m,error==ERROR_PATH_NOT_FOUND || error==ERROR_FILE_NOT_FOUND?ENOENT:EACCES,BAD64);
    }
    int full=IS("_fullpath"),stat=strstr(name,"stat")!=NULL;
    u64 key=uc_widen(m,full?b:a);
    int ok=key && (full?w_canonical(m,w_wide(m,key),x):w_path(m,key,!stat,x));
    w_free(m,key);
    if(!ok) return uc_fail(m,EINVAL,full?0:BAD64);
    if(full){
        char text[1040];
        int len=WideCharToMultiByte(CP_UTF8,0,x,-1,text,sizeof text,NULL,NULL);
        if(!len || (a && cap<(u32)len)) return uc_fail(m,ERANGE,0);
        if(!a) return w_copy(m,text,(u32)len);
        memcpy(M(a,len),text,(u32)len);return a;
    }
    if(stat) return stat_info(m,name,b,x);
    if(!w_saved(m,x)) return uc_fail(m,EACCES,BAD64);
    if(IS("_mkdir")) ok=!_wmkdir(x);
    else if(IS("_unlink")) ok=!_wremove(x);
    else{
        key=uc_widen(m,b);
        ok=key && w_path(m,key,1,y) && w_saved(m,y) && !_wrename(x,y);
        w_free(m,key);
    }
    return ok?0:uc_fail(m,EACCES,BAD64);
}
