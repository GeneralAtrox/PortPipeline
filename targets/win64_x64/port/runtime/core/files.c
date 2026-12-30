#include "w64.h"
#include <wchar.h>
#include <sys/stat.h>
#include <direct.h>
#include <windows.h>
/* Keep the guest CRT working directory in snapshot memory. Only the
   canonical guest path reaches the saves/assets mapping below. */
static const wchar_t *cwd(Machine *m)
{
    u64 ptr=GET(m->d.scratch+56,8);
    return ptr?w_wide(m,ptr):L"G:\\";
}
/* Canonicalize in guest space, including module-relative ..\..\data.
   Never resolve against the host's working directory or drive table. */
int w_canonical(Machine *m,const wchar_t *in,wchar_t *out)
{
    wchar_t joined[520];
    if(!_wcsnicmp(in,L"G:",2)) in+=2;
    else if(*in!='/' && *in!='\\'){
        const wchar_t *dir=cwd(m);
        if(wcsncmp(dir,L"G:\\",3) || wcslen(dir)>233 || wcslen(in)>230) return 0;
        wcscpy(joined,dir+3);wcscat(joined,L"\\");wcscat(joined,in);
        in=joined;
    }
    wcscpy(out,L"G:\\");
    size_t n=3;
    while(*in){
        if(*in=='/' || *in=='\\'){in++;continue;}
        size_t k=wcscspn(in,L"/\\");
        if(k==2 && in[0]=='.' && in[1]=='.'){
            if(n==3) return 0;
            while(n>3 && out[n-1]!='\\') --n;
            if(n>3) --n;
            out[n]=0;
        }else if(k!=1 || *in!='.'){
            if(n+k>232 || in[k-1]==' ' || in[k-1]=='.') return 0;
            if(n>3) out[n++]='\\';
            memcpy(out+n,in,2*k);n+=k;out[n]=0;
            if(wcspbrk(out+3,L":*?\"<>|")) return 0;
            const wchar_t *s=out+n-k;
            size_t stem=wcscspn(s,L".");
            if((stem==3 && (!_wcsnicmp(s,L"CON",3) || !_wcsnicmp(s,L"AUX",3) ||
               !_wcsnicmp(s,L"PRN",3) || !_wcsnicmp(s,L"NUL",3))) ||
               (stem==4 && s[3]>='0' && s[3]<='9' &&
                (!_wcsnicmp(s,L"COM",3) || !_wcsnicmp(s,L"LPT",3)))) return 0;
        }
        in+=k;
    }
    return 1;
}
static int resolve_path(Machine *m,const wchar_t *a,int writing,wchar_t *out,int begin,int end)
{
    /* Assets never change, so the folder checked last needs no second walk.
       A save that does not exist needs none either. */
    static wchar_t checked[260];
    wchar_t guest[260];
    if(!w_canonical(m,a,guest)) return 0;
    const wchar_t *leaf=wcsrchr(guest+3,'\\'),*saves=*m->saves?m->saves:L"saves";
    size_t parent=leaf?(size_t)(leaf-guest-3):0,root=wcslen(saves);
    for(int pass=begin;pass<end;pass++){
        const wchar_t *in=guest+3;
        if(!pass && root+wcslen(in)>258){if(writing) return 0;continue;}
        wcscpy(out,pass?L"assets":saves);
        if(!pass && !writing && *in){
            swprintf(out+root,260-root,L"\\%ls",in);
            if(GetFileAttributesW(out)==INVALID_FILE_ATTRIBUTES) continue;
            out[root]=0;
        }
        if(pass && parent && wcslen(checked)==parent && !wmemcmp(checked,in,parent)){
            out[6]='\\';wmemcpy(out+7,in,parent);out[7+parent]=0;
            in+=parent+1;
            size_t n=7+parent;
            out[n++]='\\';wcscpy(out+n,in);in+=wcslen(in);
        }
        for(;;){
            DWORD attr=GetFileAttributesW(out);
            if(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
            if(!*in){
                if(pass && parent){wmemcpy(checked,guest+3,parent);checked[parent]=0;}
                if(writing || pass || attr!=INVALID_FILE_ATTRIBUTES) return 1;
                break;
            }
            if(writing && attr==INVALID_FILE_ATTRIBUTES && _wmkdir(out)) return 0;
            size_t n=wcslen(out),k=wcscspn(in,L"\\");
            out[n++]='\\';memcpy(out+n,in,2*k);out[n+k]=0;
            in+=k;if(*in) in++;
        }
    }
    return 0;
}
int w_path(Machine *m,u64 a,int writing,wchar_t *out)
{
    /* An empty name is not the current directory. */
    return a && GET(a,2) && resolve_path(m,w_wide(m,a),writing,out,0,2);
}
u32 w_attributes(Machine *m,u64 a,wchar_t *out)
{
    u32 attr=INVALID_FILE_ATTRIBUTES,err=a && GET(a,2)?ERROR_INVALID_NAME:ERROR_PATH_NOT_FOUND;
    if(w_path(m,a,0,out)){
        attr=GetFileAttributesW(out);
        err=GetLastError();
    }
    if(attr==INVALID_FILE_ATTRIBUTES) PUT(m->d.scratch+48,4,err);
    return attr;
}
u64 w_folder(Machine *m,const char *name)
{
    const wchar_t *home=L"G:\\User";
    if(IS("SHGetKnownFolderPath")){
        static const GUID documents={0xfdd39ad0,0x238f,0x46af,{0xad,0xb4,0x6c,0x85,0x48,0x03,0x69,0xc7}};
        static const GUID local={0xf1b32785,0x6fba,0x4fcf,{0x9d,0x55,0x7b,0x8e,0x7f,0x15,0x70,0x91}};
        static const GUID low={0xa520a1a4,0x1780,0x4ff6,{0xbd,0x18,0x16,0x73,0x43,0xc5,0xaf,0x16}};
        static const GUID roaming={0x3eb685db,0x65f9,0x4cf6,{0xa0,0x3a,0xe3,0xef,0x65,0x72,0x9f,0x3d}};
        if(!A(3) || !A(0)) return 0x80070057;
        PUT(A(3),8,0);
        const void *id=R(A(0),16);
        if(!memcmp(id,&documents,16)) home=L"G:\\User\\Documents";
        if(!memcmp(id,&low,16)) home=L"G:\\User\\AppData\\LocalLow";
        if(!memcmp(id,&local,16)) home=L"G:\\User\\AppData\\Local";
        if(!memcmp(id,&roaming,16)) home=L"G:\\User\\AppData\\Roaming";
    }else if(U(1)==26) home=L"G:\\User\\AppData\\Roaming";
    else if(U(1)==28) home=L"G:\\User\\AppData\\Local";
    else if(U(1)==5) home=L"G:\\User\\Documents";
    size_t size=2*(wcslen(home)+1);
    u64 path=w_copy(m,home,size);
    wchar_t dir[260];
    if(!path) return 0x8007000e;
    if(!w_path(m,path,1,dir)){w_free(m,path);return 0x80070005;}
    DWORD attr=GetFileAttributesW(dir);
    if(attr==INVALID_FILE_ATTRIBUTES?_wmkdir(dir)!=0:!(attr&FILE_ATTRIBUTE_DIRECTORY)){
        w_free(m,path);return 0x80070005;
    }
    if(IS("SHGetKnownFolderPath")){PUT(A(3),8,path);return 0;}
    if(IS("SHGetFolderPathA")){
        for(size_t i=0;i<size/2;i++) PUT(A(4)+i,1,home[i]);
    }else memcpy(M(A(4),size),home,size);
    w_free(m,path);return 0;
}
/* Restore the original file layer without truncating on rewind. */
int w_reopen(Machine *m)
{
    for(int j=3;j<FILES64;j++){
        if(m->files[j]){fclose(m->files[j]);m->files[j]=NULL;}
        if(!m->d.open[j]) continue;
        wchar_t path[260];
        /* A later save can shadow a still-open asset. Preserve its layer. */
        int write=m->d.writable[j],asset=!(m->d.open[j]&1);
        if((write && asset) || !wmemchr(m->d.paths[j],0,260) ||
           !resolve_path(m,m->d.paths[j],0,path,asset,asset+1)) return 0;
        if(m->d.open[j]>2){
            m->files[j]=w_directory_open(path,write);
            if(!m->files[j]) return 0;
            continue;
        }
        m->files[j]=write?w_save_open(path,OPEN_EXISTING):_wfopen(path,L"rb");
        if(!m->files[j] || _fseeki64(m->files[j],(s64)m->d.filepos[j],SEEK_SET)) return 0;
    }
    return 1;
}
FILE *w_file(Machine *m,u64 a)
{
    u64 off=a-m->d.streams;
    return off%32 || off/32>=FILES64 || m->d.closed[off/32]?NULL:m->files[off/32];
}

u64 w_open(Machine *m,u64 a,const wchar_t *mode)
{
    int write=wcspbrk(mode,L"wa+")!=NULL;
    wchar_t path[260];
    if(wcsspn(mode,L"rwbta+x")!=wcslen(mode) || !*mode || !w_path(m,a,write,path)) return 0;
    for(u32 j=3;j<FILES64;j++) if(!m->files[j]){
        m->d.writable[j]=(u8)write;
        m->d.port[j]=m->d.overlapped[j]=0;
        w_canonical(m,w_wide(m,a),m->d.paths[j]);
        m->files[j]=_wfopen(path,mode);
        m->d.open[j]=(u8)(w_saved(m,path)?1:2);
        return m->files[j]?m->d.streams+32*j:0;
    }
    return 0;
}

#include "find_files.h"

static u64 open_file(Machine *m,u64 path,u32 access,u32 mode)
{
    wchar_t resolved[260];
    u64 err=m->d.scratch+48;
    int writing=!!(access&(GENERIC_WRITE|GENERIC_ALL|FILE_WRITE_DATA|FILE_APPEND_DATA|DELETE|FILE_WRITE_ATTRIBUTES));
    if(mode<CREATE_NEW || mode>TRUNCATE_EXISTING || (!writing && mode==TRUNCATE_EXISTING)){
        PUT(err,4,87);return BAD64;
    }
    if(!w_path(m,path,0,resolved)){PUT(err,4,ERROR_INVALID_NAME);return BAD64;}
    u32 attr=GetFileAttributesW(resolved);
    int exists=attr!=INVALID_FILE_ATTRIBUTES;
    if(exists && mode==CREATE_NEW){PUT(err,4,ERROR_FILE_EXISTS);return BAD64;}
    if(!exists && (mode==OPEN_EXISTING || mode==TRUNCATE_EXISTING)){PUT(err,4,2);return BAD64;}
    int reset=mode==CREATE_ALWAYS || mode==TRUNCATE_EXISTING;
    if(writing && exists && !reset && !(attr&FILE_ATTRIBUTE_DIRECTORY) && !w_saved(m,resolved)){
        wchar_t dest[260];
        if(!w_path(m,path,1,dest) || !CopyFileW(resolved,dest,TRUE)){PUT(err,4,5);return BAD64;}
        SetFileAttributesW(dest,FILE_ATTRIBUTE_NORMAL);
    }
    u64 h=0;
    if(exists && (attr&FILE_ATTRIBUTE_DIRECTORY)){
        if(U(5)&FILE_FLAG_BACKUP_SEMANTICS) for(u32 i=3;i<FILES64;i++) if(!m->files[i]){
            writing=writing && w_saved(m,resolved);
            m->files[i]=w_directory_open(resolved,writing);
            if(m->files[i] && w_canonical(m,w_wide(m,path),m->d.paths[i])){
                m->d.open[i]=w_saved(m,resolved)?3:4;
                h=m->d.streams+32*i;
            }
            break;
        }
    }else if(writing || !exists){
        if(!w_path(m,path,1,resolved)) return BAD64;
        for(u32 i=3;i<FILES64;i++) if(!m->files[i]){
            m->files[i]=w_save_open(resolved,mode);
            if(m->files[i]){
                w_canonical(m,w_wide(m,path),m->d.paths[i]);
                m->d.open[i]=1;
                h=m->d.streams+32*i;
            }
            break;
        }
    }else h=w_open(m,path,L"rb");
    if(!h){PUT(err,4,5);return BAD64;}
    u32 slot=(u32)((h-m->d.streams)/32);
    m->d.writable[slot]=(u8)writing;
    m->d.port[slot]=0;
    m->d.overlapped[slot]=(u8)!!(U(5)&FILE_FLAG_OVERLAPPED);
    if(mode==CREATE_ALWAYS || mode==OPEN_ALWAYS) PUT(err,4,exists?183:0);
    return h;
}

u64 w_files(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),n=A(2);
    wchar_t path[260],other[260];
    if(IS("_wchdir")){
        if(!w_canonical(m,w_wide(m,a),other) || !w_path(m,a,0,path)) return BAD64;
        DWORD attr=GetFileAttributesW(path);
        if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY)) return BAD64;
        u64 next=w_copy(m,other,2*(wcslen(other)+1));
        if(!next) return BAD64;
        w_free(m,GET(m->d.scratch+56,8));PUT(m->d.scratch+56,8,next);
        return 0;
    }
    if(IS("_wfullpath") || IS("_wgetcwd") || IS("_getcwd")){
        int narrow=IS("_getcwd");
        u64 cap=b;
        if(IS("_wfullpath")){
            const wchar_t *input=w_wide(m,b);
            if(!w_canonical(m,input,path)) return 0;
            size_t count=wcslen(input);
            if(count && (input[count-1]=='/' || input[count-1]=='\\') && wcslen(path)>3)
                wcscat(path,L"\\");
            cap=n;
        }else{
            if(wcslen(cwd(m))>=260) return 0;
            wcscpy(path,cwd(m));
        }
        char utf8[1040];
        size_t len=narrow?(size_t)WideCharToMultiByte(CP_UTF8,0,path,-1,utf8,sizeof utf8,NULL,NULL):wcslen(path)+1;
        if(!len || (a && len>cap)) return 0;
        size_t bytes=len*(narrow?1:2);
        if(!a) a=w_alloc(m,bytes);
        if(a) memcpy(M(a,bytes),narrow?(void *)utf8:(void *)path,bytes);
        return a;
    }
    if(IS("_wfopen")) return w_open(m,a,w_wide(m,b));
    if(IS("_wmkdir")) return w_path(m,a,1,path)?(u32)_wmkdir(path):BAD64;
    if(IS("_wremove")) return w_path(m,a,1,path)?(u32)_wremove(path):BAD64;
    if(IS("_wrename")) return w_path(m,a,1,path)&&w_path(m,b,1,other)?(u32)_wrename(path,other):BAD64;
    if(IS("_wstat64i32")){
        struct _stat64i32 st={0};
        if(!w_path(m,a,0,path) || _wstat64i32(path,&st)) return BAD64;
        if(m->steady) st.st_atime=st.st_mtime=st.st_ctime=1700000000;
        memcpy(M(b,sizeof st),&st,sizeof st);return 0;
    }
    if(IS("PathIsRelativeW")){const wchar_t *v=w_wide(m,a);return *v!='/' && *v!='\\' && (!*v || v[1]!=':');}
    if(IS("GetFullPathNameW")){
        if(!w_canonical(m,w_wide(m,a),path)){PUT(m->d.scratch+48,4,123);return 0;}
        size_t len=wcslen(path);
        if(len>=b) return len+1;
        memcpy(M(n,2*(len+1)),path,2*(len+1));
        if(A(3)){wchar_t *q=wcsrchr(path,'\\');PUT(A(3),8,q?n+2ull*(q+1-path):n);}
        return len;
    }
#ifdef W64_PIPES
    if((IS("CreateFileW") && a && !_wcsnicmp(w_wide(m,a),L"\\\\.\\pipe\\",9)) ||
       (a-0x59000000ull<32 && (IS("ReadFile") || IS("WriteFile") || IS("CloseHandle")))) return w_pipes(m,name);
#endif
    if(IS("CreateFileW")) return open_file(m,a,U(1),U(4));
    if(IS("ReadFile") || IS("WriteFile")) return w_transfer(m,IS("WriteFile"));
    if(IS("_wfindfirst64") || IS("_wfindnext64")){
        u64 temp=w_alloc(m,sizeof(WIN32_FIND_DATAW));
        u64 handle=a;
        if(IS("_wfindfirst64")) handle=find_files(m,a,temp,0,0,0);
        else{
            u64 next=GET(a,8);
            if(!next) handle=BAD64;
            else{
                PUT(a,8,GET(next,8));
                memcpy(M(temp,sizeof(WIN32_FIND_DATAW)),R(next+8,sizeof(WIN32_FIND_DATAW)),sizeof(WIN32_FIND_DATAW));
                w_free(m,next);
            }
        }
        if(handle!=BAD64){
            WIN32_FIND_DATAW row;
            memcpy(&row,R(temp,sizeof row),sizeof row);
            memset(M(b,560),0,560);PUT(b,4,row.dwFileAttributes);
            PUT(b+32,8,((u64)row.nFileSizeHigh<<32)|row.nFileSizeLow);
            memcpy(M(b+40,520),row.cFileName,520);
        }
        w_free(m,temp);
        return IS("_wfindfirst64") || handle==BAD64?handle:0;
    }
    if(IS("RemoveDirectoryW") || IS("RemoveDirectoryA")){
        wchar_t input[260];
        if(!a){PUT(m->d.scratch+48,4,87);return 0;}
        int wide=IS("RemoveDirectoryW");
        if(!wide && !MultiByteToWideChar(1252,0,STR(a),-1,input,260)){
            PUT(m->d.scratch+48,4,123);return 0;
        }
        if(!resolve_path(m,wide?w_wide(m,a):input,0,path,0,1) || !w_saved(m,path)){
            PUT(m->d.scratch+48,4,ERROR_ACCESS_DENIED);return 0;
        }
        if(RemoveDirectoryW(path)) return 1;
        PUT(m->d.scratch+48,4,GetLastError());return 0;
    }
    if(IS("FindFirstFileExW")){
        if(!a || !n || U(1)>1 || U(3)>1 || A(4) || (U(5)&~7u)){
            PUT(m->d.scratch+48,4,87);return BAD64;
        }
        u64 h=find_files(m,a,n,U(1),U(3),U(5));
        if(h==BAD64) PUT(m->d.scratch+48,4,ERROR_FILE_NOT_FOUND);
        return h;
    }
    if(IS("FindFirstFileW")){
        u64 h=find_files(m,a,b,0,0,0);
        if(h==BAD64) PUT(m->d.scratch+48,4,ERROR_FILE_NOT_FOUND);
        return h;
    }
    if(IS("FindNextFileW") || IS("FindClose") || IS("_findclose")){
        if(!a || a==BAD64) return 0;
        if(IS("FindClose") || IS("_findclose")){
            while(a){u64 next=GET(a,8);w_free(m,a);a=next;}
            return IS("FindClose");
        }
        u64 next=GET(a,8);
        if(!next){PUT(m->d.scratch+48,4,ERROR_NO_MORE_FILES);return 0;}
        PUT(a,8,GET(next,8));
        memcpy(M(b,sizeof(WIN32_FIND_DATAW)),R(next+8,sizeof(WIN32_FIND_DATAW)),sizeof(WIN32_FIND_DATAW));
        w_free(m,next);return 1;
    }
    if(IS("__acrt_iob_func")) return a<3?m->d.streams+32*a:0;
    if(IS("putchar")) return (u32)putchar((int)a);
    if(IS("puts")) return (u32)puts(STR(a));
    if(IS("_write")){
        if(a>=FILES64 || !m->files[a] || n>CAP64) return BAD64;
        return n?fwrite(R(b,n),1,n,m->files[a]):0;
    }
    if(!strncmp(name,"__stdio_common_",15)) return w_stdio(m,name);
    FILE *f=w_file(m,a);
    if(IS("CloseHandle") || IS("fclose")){
        if(!f && IS("CloseHandle") && (w_forget_name(m,a) || w_close_async(m,a) || w_close_map(m,a))) return 1;
        if(!f || a<m->d.streams+96) return IS("CloseHandle")?a!=BAD64 && a!=0:BAD64;
        u32 j=(u32)((a-m->d.streams)/32);
        m->d.port[j]=0;
        if(m->d.pins[j]){m->d.closed[j]=1;return IS("CloseHandle");}
        m->files[(a-m->d.streams)/32]=NULL;
        int ok=!fclose(f);
        return IS("CloseHandle")?(u32)ok:(u32)!ok;
    }
    if(IS("fflush")) return (u32)fflush(f);
    if(IS("fread") || IS("fwrite")){
        f=w_file(m,A(3));
        if(!f || !b || !n || n>m->capacity/b) return 0;
        return IS("fread")?fread(M(a,b*n),b,n,f):fwrite(R(a,b*n),b,n,f);
    }
    if(IS("fputc") || IS("ungetc")){
        f=w_file(m,b);
        return !f?BAD64:IS("fputc")?(u32)fputc((int)a,f):(u32)ungetc((int)a,f);
    }
    if(IS("ftell")) return f?(u32)ftell(f):BAD64;
    if(IS("fseek")) return f?(u32)fseek(f,(long)b,(int)n):BAD64;
    if(IS("fgetc")) return f?(u32)fgetc(f):BAD64;
    if(IS("feof")) return f?(u32)feof(f):1;
    if(IS("SetFilePointer")){
        s64 distance=n?(s64)((GET(n,4)<<32)|U(1)):(s32)b;
        if(!f || U(3)>2 || _fseeki64(f,distance,(int)A(3))) return BAD64;
        u64 pos=(u64)_ftelli64(f);
        if(n) PUT(n,4,pos>>32);
        PUT(m->d.scratch+48,4,0);return (u32)pos;
    }
    if(IS("GetFileInformationByHandle")) return w_file_info(m,name);
    if(IS("CreateFileMappingA") || IS("CreateFileMappingW") || IS("MapViewOfFile") ||
       IS("UnmapViewOfFile") || IS("FlushViewOfFile")) return w_mapping(m,name);
    return w_delta(m,name);
}
