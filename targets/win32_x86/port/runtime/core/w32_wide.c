/* PE32 Unicode arguments. Keep the virtual drive and loader as the only
 * resolvers for guest paths, including converted library names. */
#include "w32_files.h"
#include "w32_loader.h"

const wchar_t *w_utf16(u32 p)
{
    u32 n=0;
    while (n<0x100000 && rd16(p+2*n)) ++n;
    if (n==0x100000) w_fail("unterminated UTF-16",p);
    return (const wchar_t *)w_ptr(p,2*n+2,0);
}

int w_narrow_into(u32 p,char text[1024])
{
    BOOL replaced=FALSE;
    return p && WideCharToMultiByte(1252,WC_NO_BEST_FIT_CHARS,w_utf16(p),-1,text,1024,NULL,&replaced)
        && !replaced;
}

u32 w_narrow(u32 p)
{
    char text[1024];
    return w_narrow_into(p,text) ? w_string(text) : 0;
}

u32 w_wide(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_DeviceIoControl:
        if (a[6]) wr32(a[6],0);
        return w_error(w_handle(p,W_FILE) ? 1 : 6);
    case A_GetSystemDefaultLangID: return 1033;
    case A_GetCPInfoExA: {
        CPINFOEXA info;
        if (!GetCPInfoExA(p ? p : 1252,q,&info)) return w_error(GetLastError());
        memcpy(w_ptr(r,sizeof info,1),&info,sizeof info); return 1;
    }
    case A_GetFileAttributesExW: {
        u32 args[]={w_narrow(p),q,r};
        return args[0] && !q && r ? w_extended(A_GetFileAttributesExA,args) : w_error(87);
    }
    case A_lstrcmpW: case A_lstrcmpiW:
        return (u32)(CompareStringW(1033,api==A_lstrcmpiW ? NORM_IGNORECASE : 0,
                                    w_utf16(p),-1,w_utf16(q),-1)-2);
    case A_lstrcpynW: {
        if ((s32)r<=0) return p;
        u32 i=0;
        while (i<r-1 && rd16(q+2*i)) ++i;
        if (i) memmove(w_ptr(p,2*i,1),w_ptr(q,2*i,0),2*i);
        wr16(p+2*i,0); return p;
    }
    case A_GetDateFormatW: case A_GetTimeFormatW: {
        SYSTEMTIME t;
        u32 src=r ? r : w_thread->cpu.esp-32;
        if (!r) w_time(A_GetSystemTime,&src);
        memcpy(&t,w_ptr(src,16,0),16);
        const WCHAR *fmt=a[3] ? w_utf16(a[3]) : NULL;
        if (a[5]>65536) return w_error(87);
        WCHAR *dest=a[5] ? (WCHAR *)w_ptr(a[4],2*a[5],1) : NULL;
        int n=api==A_GetDateFormatW ? GetDateFormatW(1033,q,&t,fmt,dest,(int)a[5]) :
            GetTimeFormatW(1033,q,&t,fmt,dest,(int)a[5]);
        return n ? (u32)n : w_error(GetLastError());
    }
    case A_SHGetSpecialFolderPathA: case A_SHGetSpecialFolderPathW: {
        u32 args[]={p,r,0,0,q};
        return !w_wide(api==A_SHGetSpecialFolderPathA ? A_SHGetFolderPathA : A_SHGetFolderPathW,args);
    }
    case A_SHGetFolderPathA: case A_SHGetFolderPathW:
    case A_SHGetFolderPathAndSubDirA: case A_SHGetFolderPathAndSubDirW: {
        int sub=api==A_SHGetFolderPathAndSubDirA || api==A_SHGetFolderPathAndSubDirW;
        int wide=api==A_SHGetFolderPathW || api==A_SHGetFolderPathAndSubDirW;
        u32 dest=a[sub ? 5 : 4];
        const char *path;
        if (!dest) return 0x80070057u;
        switch (q&255) {
        case 5: path=GUEST_ROOT "Documents"; break;
        case 26: path=GUEST_ROOT "AppData"; break;
        case 28: path=GUEST_ROOT "LocalAppData"; break;
        case 35: path=GUEST_ROOT "ProgramData"; break;
        default: return 0x80070057u;
        }
        char full[MAX_PATH],text[1024];
        if (sub && a[4]) {
            if (wide && !w_narrow_into(a[4],text)) return 0x80070057u;
            const char *suffix=wide ? text : w_str(a[4]);
            if (*suffix) {
                if (*suffix=='/' || *suffix=='\\' || strchr(suffix,':')) return 0x80070057u;
                int len=snprintf(full,sizeof full,"%s\\%s",path,suffix);
                if (len<0 || len>=MAX_PATH) return 0x800700ceu;
                path=full;
            }
        }
        u32 n=(u32)strlen(path)+1,dir=w_string(path);
        if (!w_journal(A_CreateDirectoryA,&dir,w_file)) {
            if (rd32(w_thread->teb+52)!=183) return 0x80070005u;
            u32 probe[]={dir,0,0},attr=w_extended(A_GetFileAttributesA,probe);
            if (attr==UINT32_MAX || !(attr&FILE_ATTRIBUTE_DIRECTORY)) return 0x80070005u;
        }
        if (!wide) memcpy(w_ptr(dest,n,1),path,n);
        else MultiByteToWideChar(1252,0,path,-1,(WCHAR *)w_ptr(dest,2*n,1),(int)n);
        return 0;
    }
    case A_SysStringLen: return p ? rd32(p-4)/2 : 0;
    case A_OffsetRect:
        if (!p) return 0;
        for (u32 i=0;i<4;++i) wr32(p+4*i,rd32(p+4*i)+a[1+i%2]);
        return 1;
    default: return w_error(120);
    }
}
