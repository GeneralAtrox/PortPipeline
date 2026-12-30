/* Confine writes to the existing guest save overlay. */
#include "w64.h"
#include <windows.h>
#include <io.h>
#include <math.h>

static u64 widen(Machine *m,u64 a)
{
    wchar_t path[260];
    int n=MultiByteToWideChar(CP_UTF8,0,STR(a),-1,path,260);
    return n?w_copy(m,path,2ull*n):0;
}
static int path8(Machine *m,u64 a,int writing,wchar_t *path)
{
    u64 temp=widen(m,a);
    int ok=temp && w_path(m,temp,writing,path);
    w_free(m,temp);return ok;
}
static u64 stream(Machine *m,u64 a,u32 flags)
{
    const wchar_t *mode=flags&8?L"ab+":flags&0x200?L"wb+":flags&3?L"rb+":L"rb";
    u64 h=w_open(m,a,mode);
    if(!h && (flags&0x100)) h=w_open(m,a,L"wb+");
    return h?(h-m->d.streams)/32:BAD64;
}
/* The working directory and names relative to it. Both report the size they
   need, including the terminator, when the buffer is too small. */
static u64 full_path(Machine *m,const char *name)
{
    int file=IS("GetFullPathNameA"),wide=IS("GetCurrentDirectoryW");
    u32 cap=file?U(1):U(0);
    u64 out=file?A(2):A(1),in=file?widen(m,A(0)):0;
    wchar_t path[260];
    int ok=w_canonical(m,file?w_wide(m,in):L".",path);
    if(file) w_free(m,in);
    if(!ok){PUT(m->d.scratch+48,4,ERROR_INVALID_NAME);return 0;}
    u32 n=(u32)wcslen(path);
    if(!out || n>=cap) return n+1;
    if(wide) memcpy(M(out,2ull*n+2),path,2ull*n+2);
    else for(u32 i=0;i<=n;i++) PUT(out+i,1,path[i]);
    if(file && A(3)){
        const wchar_t *leaf=wcsrchr(path,'\\');
        PUT(A(3),8,leaf[1]?out+(u64)(leaf+1-path):0);
    }
    return n;
}
static u64 set_directory(Machine *m,u64 a,int wide)
{
    wchar_t path[260],host[260];
    u64 in=a?(wide?a:widen(m,a)):0;
    DWORD kind=in && w_canonical(m,w_wide(m,in),path) && w_path(m,in,0,host)?GetFileAttributesW(host):INVALID_FILE_ATTRIBUTES;
    if(in && !wide) w_free(m,in);
    if(kind==INVALID_FILE_ATTRIBUTES || !(kind&FILE_ATTRIBUTE_DIRECTORY)){
        PUT(m->d.scratch+48,4,ERROR_PATH_NOT_FOUND);return 0;
    }
    u64 old=GET(m->d.scratch+56,8),next=w_copy(m,path,2*wcslen(path)+2);
    if(!next) return 0;
    PUT(m->d.scratch+56,8,next);w_free(m,old);return 1;
}
u64 w_storage(Machine *m,const char *name)
{
    if(!strncmp(name,"SetCurrentDirectory",19)) return set_directory(m,A(0),name[19]=='W');
    u64 a=A(0),b=A(1),c=A(2);
    wchar_t path[260];
    FILE *f=w_file(m,a);
    if(IS("GetFileSizeEx") || IS("GetFileSize")){
        if(!f) return IS("GetFileSize")?BAD64:0;
        s64 pos=_ftelli64(f);_fseeki64(f,0,SEEK_END);
        u64 len=(u64)_ftelli64(f);_fseeki64(f,pos,SEEK_SET);
        if(IS("GetFileSizeEx")){PUT(b,8,len);return 1;}
        if(b) PUT(b,4,len>>32);
        return (u32)len;
    }
    if(IS("FlushFileBuffers")) return f && !fflush(f);
    if(IS("SetEndOfFile")) return f && a>=m->d.streams+96 && !_chsize_s(_fileno(f),_ftelli64(f));
    if(IS("GetFileAttributesExW")){
        WIN32_FILE_ATTRIBUTE_DATA data;
        if(b || w_attributes(m,a,path)==INVALID_FILE_ATTRIBUTES || !GetFileAttributesExW(path,GetFileExInfoStandard,&data)) return 0;
        w_times(m,&data.ftCreationTime,3);
        if(w_canonical(m,w_wide(m,a),path)) w_stamps(m,path,&data.ftCreationTime);
        memcpy(M(c,sizeof data),&data,sizeof data);return 1;
    }
    if(IS("GetFileAttributesA")) return path8(m,a,0,path)?GetFileAttributesW(path):BAD64;
    if(IS("DeleteFileW")){
        if(!w_path(m,a,1,path) || _wremove(path)) return 0;
        if(w_canonical(m,w_wide(m,a),path)) w_move_times(m,path,NULL);
        return 1;
    }
    if(IS("DeleteFileA") || IS("remove")){
        int ok=path8(m,a,1,path) && !_wremove(path);
        return IS("remove")?(ok?0:BAD64):(u64)ok;
    }
    if(IS("GetFullPathNameA") || !strncmp(name,"GetCurrentDirectory",19)) return full_path(m,name);
    if(IS("GetTempPathW") || IS("GetTempPath2W") || IS("GetTempPathA")){
        if(a<4) return 4;
        if(!IS("GetTempPathA")) memcpy(M(b,8),L"G:\\",8);else memcpy(M(b,4),"G:\\",4);
        return 3;
    }
    if(IS("_open") || IS("_wopen")){
        u64 wide=IS("_open")?widen(m,a):a;
        u64 fd=wide?stream(m,wide,U(1)):BAD64;
        if(IS("_open")) w_free(m,wide);
        return fd;
    }
    if(IS("_close")){
        if(a<3 || a>=FILES64 || !m->files[a]) return BAD64;
        int status=fclose(m->files[a]);m->files[a]=NULL;return (u32)status;
    }
    if(IS("setbuf")){if(f) fflush(f);return 0;}
    if(IS("wcstombs")) return wcstombs(a?(char *)M(a,c):NULL,w_wide(m,b),c);
    if(IS("cosh") || IS("tanh")){
        double x=w_double(m,0),z=IS("cosh")?cosh(x):tanh(x);
        memcpy(&m->cpu.ymm[0],&z,8);return 0;
    }
    if(IS("GetSystemTime")){
        u64 now=133444736000000000ull+10000ull*m->d.ms;
        SYSTEMTIME tm;
        FILETIME ft;
        memcpy(&ft,&now,8);
        if(FileTimeToSystemTime(&ft,&tm)) memcpy(M(a,sizeof tm),&tm,sizeof tm);
        return 0;
    }
    if(IS("GetVersionExW")) return w_startup(m,name);
    if(IS("HeapCreate") || IS("HeapDestroy") || IS("AreFileApisANSI")) return 1;
    if(IS("HeapValidate") && !c) return 1; /* Whole heap. */
    if(IS("HeapSize") || IS("HeapValidate") || IS("HeapReAlloc")){
        if(IS("HeapValidate")) return w_heap_size(m,c)!=BAD64;
        if(IS("HeapSize")) return w_heap_size(m,c);
        return w_heap_resize(m,c,A(3),U(1));
    }
    if(IS("LockFile") || IS("LockFileEx") || IS("UnlockFile") || IS("UnlockFileEx")) return f!=NULL;
    if(IS("UuidCreate") || IS("UuidCreateSequential")) return 1739; /* RPC_S_NO_ADDRESS */
    /* No external provider, network identity, or shared file views. */
    return 0;
}
