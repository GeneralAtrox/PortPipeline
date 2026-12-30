/* Private immutable allowlist. Source extras (including saves) are never copied.
 * Staged trees are closed: check names as well as every length and digest. */
#include "w32_setup.h"
#include <bcrypt.h>

static int safe(const char *name)
{
    if (!*name || strpbrk(name,"<>:\"|?*")) return 0;
    for (const char *p=name;*p;p++) {
        if ((u8)*p<32 || (u8)*p>=127) return 0;
        if ((*p=='.' || *p==' ') && (!p[1] || p[1]=='\\' || p[1]=='/')) return 0;
    }
    return 1;
}

int pc_path(char *dst,const char *path)
{
    if (!path || !*path || !safe(path[1]==':' ? path+2 : path)) return 0;
    DWORD n=GetFullPathNameA(path,MAX_PATH,dst,NULL);
    if (n<3 || n>=MAX_PATH || dst[1]!=':' || !safe(dst+2)) return 0;
    while (n>3 && dst[n-1]=='\\') dst[--n]=0;
    char drive[]={dst[0],':','\\',0};
    if (GetDriveTypeA(drive)==DRIVE_REMOTE) return 0;
    for (char *p=dst+3;;p++) {
        if (*p && *p!='\\') continue;
        char c=*p,full[MAX_PATH];
        *p=0;
        DWORD a=GetFileAttributesA(dst);
        if (a==INVALID_FILE_ATTRIBUTES) {
            DWORD err=GetLastError();
            if (err!=ERROR_FILE_NOT_FOUND && err!=ERROR_PATH_NOT_FOUND) return 0;
        } else {
            DWORD len=GetLongPathNameA(dst,full,MAX_PATH);
            if ((a&FILE_ATTRIBUTE_REPARSE_POINT) || !len || len>=MAX_PATH || _stricmp(full,dst)) return 0;
        }
        *p=c;
        if (!c) return 1;
    }
}

int pc_join(char *dst,const char *dir,const char *path)
{
    if (!safe(path) || *path=='/' || *path=='\\') return 0;
    int n=snprintf(dst,MAX_PATH,"%s%s%s",dir,dir[strlen(dir)-1]=='\\' ? "" : "\\",path);
    if (n<=0 || n>=MAX_PATH) return 0;
    for (char *p=dst;*p;p++) if (*p=='/') *p='\\';
    return 1;
}

static int contains(const char *a,const char *b)
{
    size_t n=strlen(a);
    return !_strnicmp(a,b,n) && (n==3 || !b[n] || b[n]=='\\');
}

int pc_separate(const char *a,const char *b)
{
    return !contains(a,b) && !contains(b,a);
}

int pc_plain(const char *path)
{
    char full[MAX_PATH];
    if (!pc_path(full,path)) return 0;
    HANDLE h=CreateFileA(full,FILE_READ_ATTRIBUTES,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (h==INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    int ok=GetFileInformationByHandle(h,&info) && info.nNumberOfLinks==1 &&
        !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY));
    CloseHandle(h);
    return ok;
}

static int finish(BCRYPT_HASH_HANDLE h,const char *expected,u8 digest[32])
{
    char hex[65];
    if (BCryptFinishHash(h,digest,32,0)) return 1;
    for (unsigned i=0;i<32;i++) sprintf_s(hex+2*i,3,"%02x",digest[i]);
    return strcmp(hex,expected) ? 5 : 0;
}

static int transfer(const char *path,const char *dst,const PcFile *file,uint64_t offset,int iso,u8 digest[32])
{
    FILE *src=NULL,*out=NULL;
    if (!pc_plain(path) || fopen_s(&src,path,"rb")) return 4;
    int code=4;
    BCRYPT_HASH_HANDLE h=NULL;
    uint64_t left=file->length;
    if (_fseeki64(src,(__int64)offset,SEEK_SET)) goto done;
    code=1;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&h,NULL,0,NULL,0,0)) goto done;
    if (dst && fopen_s(&out,dst,"wbx")) goto done;
    while (left) {
        u8 data[65536];
        DWORD n=left>sizeof data ? (DWORD)sizeof data : (DWORD)left;
        if (fread(data,1,n,src)!=n) { code=ferror(src) ? 4 : 5; goto done; }
        if (BCryptHashData(h,data,n,0) || (out && fwrite(data,1,n,out)!=n)) goto done;
        left-=n;
    }
    if (!iso && fgetc(src)!=EOF) code=5;
    else code=ferror(src) ? 4 : finish(h,file->sha,digest);
done:
    if (h) BCryptDestroyHash(h);
    if (out && fclose(out)) code=1;
    fclose(src);
    return code;
}

int pc_hash(const char *path,const PcFile *file)
{
    u8 digest[32];
    return transfer(path,NULL,file,0,0,digest);
}

int pc_copy(const char *path,const char *dst,const PcFile *file,uint64_t offset,int iso)
{
    char target[MAX_PATH];
    u8 digest[32];
    if (!pc_join(target,dst,file->path)) return 1;
    for (char *p=target+strlen(dst)+1;*p;p++) {
        if (*p!='\\') continue;
        *p=0;
        if (!CreateDirectoryA(target,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return 1;
        DWORD a=GetFileAttributesA(target);
        if ((a&FILE_ATTRIBUTE_REPARSE_POINT) || !(a&FILE_ATTRIBUTE_DIRECTORY)) return 1;
        *p='\\';
    }
    int code=transfer(path,target,file,offset,iso,digest);
    if (!code && !SetFileAttributesA(target,FILE_ATTRIBUTE_READONLY)) return 1;
    return code;
}

int pc_stage(const char *path,const char *dst,int disc)
{
    for (u32 i=0;i<pc_profile.count;i++) {
        const PcFile *f=pc_profile.files+i;
        if ((*f->path=='d')!=disc) continue;
        char input[MAX_PATH],full[MAX_PATH];
        if (!pc_join(input,path,strchr(f->path,'/')+1) || !pc_path(full,input)) return 5;
        int code=pc_copy(full,dst,f,0,0);
        if (code) return code;
    }
    return 0;
}

/* Only walk the newly-created pending tree or installed assets. Never follow
 * links during rollback. Bound depth and the number of entries on inspection. */
static int known(const char *relative,int folder)
{
    if (!folder && (!strcmp(relative,"image.bin") || !strcmp(relative,"pc-content.json"))) return 1;
    char key[MAX_PATH];
    if (snprintf(key,sizeof key,"%s%s",relative,folder ? "/" : "")>=MAX_PATH) return 0;
    u32 lo=0,hi=pc_profile.count;
    while (lo<hi) {
        u32 i=(lo+hi)/2;
        if (strcmp(pc_profile.files[i].path,key)<0) lo=i+1; else hi=i;
    }
    if (lo==pc_profile.count) return 0;
    const char *name=pc_profile.files[lo].path;
    return folder ? !strncmp(name,key,strlen(key)) : !strcmp(name,key);
}

static int walk(const char *path,size_t prefix,u32 depth,u32 *budget,int remove_tree)
{
    char pattern[MAX_PATH];
    if (depth>48 || snprintf(pattern,sizeof pattern,"%s\\*",path)>=MAX_PATH) return 5;
    WIN32_FIND_DATAA fd;
    HANDLE h=FindFirstFileA(pattern,&fd);
    if (h==INVALID_HANDLE_VALUE) return 4;
    int code=0;
    do {
        char child[MAX_PATH];
        if (!strcmp(fd.cFileName,".") || !strcmp(fd.cFileName,"..")) continue;
        if (!*budget || !pc_join(child,path,fd.cFileName)) { code=5; break; }
        --*budget;
        int dir=(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
        int link=(fd.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
        if (!remove_tree) {
            char key[MAX_PATH];
            strcpy_s(key,sizeof key,child+prefix);
            for (char *p=key;*p;p++) if (*p=='\\') *p='/';
            if (link || !known(key,dir)) { code=5; break; }
        }
        if (dir && !link) code=walk(child,prefix,depth+1,budget,remove_tree);
        if (remove_tree) {
            if (dir) RemoveDirectoryA(child);
            else {
                if (!link && (fd.dwFileAttributes&FILE_ATTRIBUTE_READONLY))
                    SetFileAttributesA(child,FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(child);
            }
        }
    } while (!code && FindNextFileA(h,&fd));
    if (!code && GetLastError()!=ERROR_NO_MORE_FILES) code=4;
    FindClose(h);
    return code;
}

void pc_remove(const char *root)
{
    u32 budget=UINT32_MAX;
    if (!(GetFileAttributesA(root)&FILE_ATTRIBUTE_REPARSE_POINT))
        walk(root,0,0,&budget,1);
    RemoveDirectoryA(root);
}

int pc_inventory(const char *root)
{
    u32 budget=pc_profile.count*49+2;
    int code=walk(root,strlen(root)+1,0,&budget,0);
    if (code) return code;
    BCRYPT_HASH_HANDLE h=NULL;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&h,NULL,0,NULL,0,0)) return 1;
    u8 digest[32],tag[]="pc-files-v1\n";
    if (BCryptHashData(h,tag,sizeof tag-1,0)) code=1;
    for (u32 i=0;!code && i<pc_profile.count;i++) {
        const PcFile *f=pc_profile.files+i;
        char path[MAX_PATH];
        if (!pc_join(path,root,f->path)) { code=5; break; }
        code=transfer(path,NULL,f,0,0,digest);
        u32 n=(u32)strlen(f->path);
        uint64_t length=f->length;
        if (!code && (BCryptHashData(h,(u8 *)&n,4,0) || BCryptHashData(h,(u8 *)f->path,n,0) ||
            BCryptHashData(h,(u8 *)&length,8,0) || BCryptHashData(h,digest,32,0))) code=1;
    }
    if (!code) code=finish(h,pc_profile.manifest,digest);
    BCryptDestroyHash(h);
    return code;
}
