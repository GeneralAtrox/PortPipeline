/* All file operations resolve through the existing G: overlay. No host
   shell activation, volume changes, named pipes or registry-backed INI APIs. */
#include "w64.h"
#include <windows.h>
#include <direct.h>
#include <wchar.h>
static const wchar_t volume[]=L"\\\\?\\Volume{57470001-0000-0000-0000-000000000001}\\";
static u64 fail(Machine *m,u32 err){PUT(m->d.scratch+48,4,err);return 0;}
static u64 text(Machine *m,u64 out,u64 cap,const wchar_t *s)
{
    size_t n=wcslen(s);
    if(!out || cap<=n) return n+1;
    memmove(M(out,2*n+2),s,2*n+2);return n;
}
static u64 paths(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    wchar_t full[260],tmp[520];
    if(IS("PathFileExistsW")) return w_attributes(m,a,full)!=INVALID_FILE_ATTRIBUTES;
    if(IS("PathCchSkipRoot")){
        if(!a || !b) return 0x80070057;
        const wchar_t *s=w_wide(m,a);
        PUT(b,8,0);
        if(!_wcsnicmp(s,L"G:\\",3)) PUT(b,8,a+6);
        else if(*s=='\\' && s[1]!='\\') PUT(b,8,a+2);
        else return 0x80070057;
        return 0;
    }
    if(IS("PathRemoveFileSpecW")){
        if(!a) return 0;
        wchar_t *s=w_wide(m,a);
        size_t n=wcslen(s),root=!_wcsnicmp(s,L"G:\\",3)?3:s[0]=='\\'?1:0;
        if(n<=root) return 0;
        while(n>root && s[n-1]!='\\' && s[n-1]!='/') n--;
        PUT(a+2*(n>root?n-1:n),2,0);return 1;
    }
    int combine=IS("PathCchCombineEx"),append=IS("PathAppendW"),longname=IS("GetLongPathNameW");
    u64 first=combine?c:(append || longname)?a:b,last=combine?A(3):append?b:0;
    const wchar_t *left=first?w_wide(m,first):L"",*right=last?w_wide(m,last):L"";
    if(*right=='\\' || *right=='/' || !_wcsnicmp(right,L"G:",2)) left=L"";
    if(wcslen(left)+wcslen(right)>510 || (!first && !last)) return combine?0x80070057:fail(m,87);
    swprintf(tmp,520,L"%ls%ls%ls",left,*left && *right?L"\\":L"",right);
    if(!w_canonical(m,tmp,full)) return combine?0x80070057:fail(m,123);
    if(longname) return w_attributes(m,a,tmp)==INVALID_FILE_ATTRIBUTES?0:text(m,b,U(2),full);
    if(!a || (combine && b<=wcslen(full))) return combine?0x8007007a:0;
    text(m,a,260,full);return !combine;
}
static u64 temp(Machine *m,int wide)
{
    if(!A(0) || !A(1) || !A(3)) return fail(m,87);
    wchar_t dir[260],prefix[260],path[260],host[260];
    if(wide){
        if(!w_canonical(m,w_wide(m,A(0)),dir)) return fail(m,123);
        wcsncpy(prefix,w_wide(m,A(1)),3);prefix[3]=0;
    }else{
        if(!MultiByteToWideChar(1252,0,STR(A(0)),-1,path,260) ||
           !MultiByteToWideChar(1252,0,STR(A(1)),-1,prefix,260) ||
           !w_canonical(m,path,dir)) return fail(m,123);
        prefix[3]=0;
    }
    if(wcspbrk(prefix,L":\\/")) return fail(m,123);
    for(u32 j=1;j<=65535;j++){
        u32 id=U(2)?U(2)&65535:j;
        swprintf(path,260,L"%ls%ls%ls%04X.tmp",dir,wcslen(dir)>3?L"\\":L"",prefix,id);
        if(!U(2)){
            u64 p=w_copy(m,path,2*wcslen(path)+2);
            int ok=p && w_path(m,p,1,host);
            w_free(m,p);if(!ok) return fail(m,5);
            FILE *f=w_save_open(host,CREATE_NEW);
            if(!f){if(GetFileAttributesW(host)!=INVALID_FILE_ATTRIBUTES) continue;return fail(m,5);}
            fclose(f);
        }
        if(wide) text(m,A(3),260,path);
        else{
            char buf[260];
            int n=WideCharToMultiByte(1252,0,path,-1,buf,260,NULL,NULL);
            if(!n) return fail(m,123);
            memcpy(M(A(3),n),buf,(size_t)n);
        }
        return U(2)?U(2):id;
    }
    return fail(m,80);
}
/* INI files use a bounded UTF-16 LE overlay. Read legacy ACP files too. */
static u64 profile(Machine *m,const char *name)
{
    int write=IS("WritePrivateProfileStringW"),number=IS("GetPrivateProfileIntW");
    u64 file=A(write || number?3:5),a=A(0),b=A(1),c=A(2);
    wchar_t path[260],*data=calloc(65538,2);
    if(!data) return fail(m,8);
    const wchar_t *section=a?w_wide(m,a):L"",*key=b?w_wide(m,b):L"";
    const wchar_t *result=number || !c?L"":w_wide(m,c);
    FILE *f=w_path(m,file,0,path)?_wfopen(path,L"rb"):NULL;
    if(f){
        size_t n=fread(data,1,131074,f);fclose(f);
        if(n>131072){free(data);return fail(m,223);}
        if(data[0]==0xfeff) memmove(data,data+1,n);
        else if(n){
            char *bytes=malloc(n);
            if(!bytes){free(data);return fail(m,8);}
            memcpy(bytes,data,n);
            int len=MultiByteToWideChar(1252,0,bytes,(int)n,data,65536);
            free(bytes);data[len]=0;
            if(!len){free(data);return fail(m,223);}
        }
    }
    wchar_t *found=NULL,*line=data,*end=NULL,*value=NULL,*insert=NULL;
    int active=0;
    while(*line){
        wchar_t *next=line+wcscspn(line,L"\r\n"),*after=next+wcsspn(next,L"\r\n");
        if(*line=='['){
            if(active){insert=line;break;}
            if(next-line>=2 && next[-1]==']' && (size_t)(next-line-2)==wcslen(section) &&
               !_wcsnicmp(line+1,section,wcslen(section))){active=1;found=line;}
        }else if(active && b){
            size_t n=wcslen(key);
            if((size_t)(next-line)>n && line[n]=='=' && !_wcsnicmp(line,key,n)){
                value=line+n+1;found=line;end=after;
                if(!write) *next=0;
                break;
            }
        }
        line=after;
    }
    u64 ret=0;
    if(write){
        if(!a) ret=1;
        else if(w_path(m,file,1,path) && w_saved(m,path)){
            if(!insert) insert=data+wcslen(data);
            wchar_t *cut=value || (active && !b)?found:insert;
            if(!end) end=insert;
            f=_wfopen(path,L"wb");
            if(f){
                const wchar_t *items[]={L"\xfeff",data,!active && c?L"\r\n[":L"",
                    !active && c?section:L"",!active && c?L"]\r\n":L"",
                    b && c?key:L"",b && c?L"=":L"",b && c?result:L"",b && c?L"\r\n":L"",end};
                ret=1;
                for(u32 i=0;i<10;i++){
                    size_t n=i==1?(size_t)(cut-data):wcslen(items[i]);
                    if(fwrite(items[i],2,n,f)!=n) ret=0;
                }
                if(fclose(f)) ret=0;
            }
        }
    }else if(number) ret=value?(u32)wcstoul(value,NULL,0):U(2);
    else if(A(3) && U(4)){
        if(value) result=value;
        size_t n=wcslen(result);
        ret=n<U(4)?n:U(4)-1;
        memmove(M(A(3),2*ret+2),result,2*ret);PUT(A(3)+2*ret,2,0);
    }
    free(data);return ret;
}
static u64 shell(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("QISearch")){
        if(!A(3)) return 0x80004003;
        PUT(A(3),8,0);
        if(!a || !b || !c) return 0x80070057;
        static const u8 unknown[16]={0,0,0,0,0,0,0,0,192,0,0,0,0,0,0,70};
        for(u32 j=0;j<128;j++){
            u64 iid=GET(b+16*j,8);
            if(!iid) break;
            if(memcmp(R(iid,16),R(c,16),16) && (j || memcmp(unknown,R(c,16),16))) continue;
            u64 p=a+(s32)GET(b+16*j+8,4),vt=GET(p,8);
            if(!vt) break;
            w_call(m,GET(vt+8,8),p,0,0,0);PUT(A(3),8,p);return 0;
        }
        return 0x80004002;
    }
    if(IS("SHCreateDirectory")){
        wchar_t path[260];
        if(!w_path(m,b,1,path) || !w_saved(m,path)) return 5;
        return _wmkdir(path)?(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES?183:5):0;
    }
    if(IS("AssocQueryStringW")) return 0x80070483; /* no associations */
    if(IS("SHFileOperationW")){
        if(!a) return 87;
        PUT(a+36,4,1);
        u64 from=GET(a+16,8),to=GET(a+24,8);
        u32 operation=(u32)GET(a+8,4);
        if(!from || operation<1 || operation>4) return ERROR_INVALID_PARAMETER;
        if(GET(from+2*wcslen(w_wide(m,from))+2,2)) return ERROR_NOT_SUPPORTED;
        if(operation!=3 && (!to || GET(to+2*wcslen(w_wide(m,to))+2,2))) return ERROR_NOT_SUPPORTED;
        wchar_t src[260],dst[260];
        if(!w_path(m,from,0,src) || (operation!=2 && !w_saved(m,src))) return ERROR_ACCESS_DENIED;
        if(operation!=3 && (!w_path(m,to,1,dst) || !w_saved(m,dst))) return ERROR_ACCESS_DENIED;
        /* No shell UI, recursion or wildcard expansion. Never replace an
           existing destination without the caller's confirmation. */
        if(GetFileAttributesW(src)&FILE_ATTRIBUTE_DIRECTORY) return ERROR_NOT_SUPPORTED;
        BOOL ok=operation==3?DeleteFileW(src):operation==2?CopyFileW(src,dst,TRUE):MoveFileW(src,dst);
        if(!ok) return GetLastError();
        PUT(a+36,4,0);return 0;
    }
    if(!a || GET(a,4)!=112) return fail(m,87);
    PUT(a+56,8,5);PUT(a+104,8,0);return fail(m,5);
}
u64 w_paths(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    wchar_t x[260],y[260];
    if(!strncmp(name,"Path",4) || IS("GetLongPathNameW")) return paths(m,name);
    if(strstr(name,"PrivateProfile")) return profile(m,name);
    if(IS("GetTempFileNameA") || IS("GetTempFileNameW")) return temp(m,IS("GetTempFileNameW"));
    if(IS("SetFileTime")) return w_file_info(m,name);
    if(IS("MoveFileW") || IS("CopyFile2")){
        int copy=IS("CopyFile2");
        if(copy && c && GET(c,4)<32) return 0x80070057;
        m->cpu.r8=copy && c?GET(c+4,4)&1:0;
        u64 ok=w_save_api(m,copy?"CopyFileW":"MoveFileExW");
        m->cpu.r8=c;
        if(copy) return ok?0:0x80070000u|GET(m->d.scratch+48,4);
        if(ok && w_canonical(m,w_wide(m,a),x) && w_canonical(m,w_wide(m,b),y)){
            w_move_times(m,x,y);
            for(u32 i=3;i<FILES64;i++) if((m->d.open[i]&1) && !_wcsicmp(m->d.paths[i],x)) wcscpy(m->d.paths[i],y);
        }
        return ok;
    }
    if(IS("CreateHardLinkW")){
        if(c || !w_path(m,a,1,x) || !w_path(m,b,0,y) || !w_saved(m,x) || !w_saved(m,y)) return fail(m,5);
        return CreateHardLinkW(x,y,NULL)?1:fail(m,GetLastError());
    }
    if(IS("ReOpenFile")){
        if(!w_file(m,a) || a<m->d.streams+96){fail(m,6);return BAD64;}
        const wchar_t *s=m->d.paths[(a-m->d.streams)/32];
        u64 p=w_copy(m,s,2*wcslen(s)+2);
        if(!p) return BAD64;
        u64 old=A(4),flags=A(5);
        m->cpu.rcx=p;PUT(m->cpu.rsp+40,8,OPEN_EXISTING);PUT(m->cpu.rsp+48,8,A(3));
        u64 h=w_files(m,"CreateFileW");
        m->cpu.rcx=a;PUT(m->cpu.rsp+40,8,old);PUT(m->cpu.rsp+48,8,flags);w_free(m,p);return h;
    }
    if(IS("OpenFileMappingW")) return c?w_named(m,0,c,4,1):fail(m,87);
    if(IS("GetWindowsDirectoryW")) return text(m,a,U(1),L"G:\\Windows");
    if(IS("GetDriveTypeA")) return !a || !_strnicmp(STR(a),"G:",2)?DRIVE_FIXED:DRIVE_NO_ROOT_DIR;
    if(IS("FindFirstVolumeW")){
        if(!a || b<=wcslen(volume)){fail(m,234);return BAD64;}
        text(m,a,b,volume);return 0x57470001;
    }
    if(IS("FindNextVolumeW")) return fail(m,a==0x57470001?18:6);
    if(IS("FindVolumeClose")) return a==0x57470001?1:fail(m,6);
    if(IS("GetVolumePathNameW")){
        if(!a || !w_canonical(m,w_wide(m,a),x)) return fail(m,123);
        return b && U(2)>=4 && text(m,b,U(2),L"G:\\")==3?1:fail(m,234);
    }
    if(IS("GetLogicalDriveStringsW") || IS("GetVolumePathNamesForVolumeNameW")){
        int logical=IS("GetLogicalDriveStringsW");
        if(!logical){
            if(!a || _wcsicmp(w_wide(m,a),volume) || !A(3)) return fail(m,87);
            PUT(A(3),4,5);
        }
        if(!b || (logical?U(0):U(2))<5) return logical?5:fail(m,234);
        memcpy(M(b,10),L"G:\\\0",10);return logical?4:1;
    }
    if(IS("NeedCurrentDirectoryForExePathW")) return a && wcschr(w_wide(m,a),'\\')!=NULL;
    if(IS("DeleteVolumeMountPointW")) return fail(m,5);
    if(IS("CancelSynchronousIo")) return fail(m,ERROR_NOT_FOUND);
    return shell(m,name);
}
