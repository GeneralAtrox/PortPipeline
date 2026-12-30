/* The asset layer is never a rename source, backup or destination. */
#include "w64.h"
#include <windows.h>

static int path(Machine *m,u64 p,int wide,int write,wchar_t *out)
{
    if(!p) return 0;
    if(wide) return w_path(m,p,write,out);
    wchar_t text[260];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,STR(p),-1,text,260);
    u64 temp=n?w_copy(m,text,2ull*n):0;
    int ok=temp && w_path(m,temp,write,out);
    w_free(m,temp);return ok;
}
static u64 fail(Machine *m,DWORD error)
{
    PUT(m->d.scratch+48,4,error);return 0;
}
static int label(Machine *m,u64 p,u32 count,int wide,const char *text)
{
    if(!p) return 1;
    if(count<=strlen(text)) return 0;
    for(u32 i=0;i<=strlen(text);i++) PUT(p+(wide?2:1)*i,wide?2:1,text[i]);
    return 1;
}
u64 w_save_api(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    int wide=name[strlen(name)-1]=='W';
    wchar_t x[260],y[260],backup[260];
    if(IS("GetVolumeInformationW") || IS("GetVolumeInformationA") ||
       IS("GetDiskFreeSpaceExW") || IS("GetDiskFreeSpaceExA")){
        if(a && !path(m,a,wide,0,x)) return fail(m,ERROR_INVALID_DRIVE);
        if(name[3]=='D'){
            if(b) PUT(b,8,16ull<<30);
            if(c) PUT(c,8,32ull<<30);
            if(A(3)) PUT(A(3),8,16ull<<30);
            return 1;
        }
        if(!label(m,b,U(2),wide,"Guest") || !label(m,A(6),U(7),wide,"NTFS"))
            return fail(m,ERROR_MORE_DATA);
        if(A(3)) PUT(A(3),4,0x57470001);
        if(A(4)) PUT(A(4),4,255);
        if(A(5)) PUT(A(5),4,FILE_CASE_PRESERVED_NAMES|FILE_UNICODE_ON_DISK);
        return 1;
    }
    int copy=IS("CopyFileA") || IS("CopyFileW") || IS("CopyFileExW");
    if(!path(m,a,wide,!copy,x) || !path(m,b,wide,1,y) ||
       (copy?!wcschr(x,L'\\'):!w_saved(m,x)) || !w_saved(m,y)) return fail(m,ERROR_ACCESS_DENIED);
    if(copy){
        BOOL exclusive=IS("CopyFileExW")?!!(U(5)&COPY_FILE_FAIL_IF_EXISTS):!!U(2);
        if(CopyFileW(x,y,exclusive)) return 1;
    }else if(IS("MoveFileExW") || IS("MoveFileExA")){
        if(U(2)&~(MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH|MOVEFILE_COPY_ALLOWED))
            return fail(m,ERROR_INVALID_PARAMETER);
        if(MoveFileExW(x,y,U(2))) return 1;
    }else{
        if(c && (!path(m,c,wide,1,backup) || !w_saved(m,backup) ||
                 !_wcsicmp(x,backup) || !_wcsicmp(y,backup))) return fail(m,ERROR_ACCESS_DENIED);
        if(!_wcsicmp(x,y) || (U(3)&~7u)) return fail(m,ERROR_INVALID_PARAMETER);
        if(ReplaceFileW(x,y,c?backup:NULL,U(3),NULL,NULL)) return 1;
    }
    return fail(m,GetLastError());
}
