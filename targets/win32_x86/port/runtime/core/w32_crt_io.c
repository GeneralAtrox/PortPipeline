/* Diagnostic file access uses the virtual drive and replay journal only.
 * A stream is an opaque guest file handle. No host CRT pointers escape. */
#include "w32_windows.h"
#include <wchar.h>

static u32 stream(WApi api,const u32 *a)
{
    int wide=api==A__wfopen || api==A__wfsopen || api==A__wopen || api==A__wsopen;
    int fd=api==A__sopen || api==A__wopen || api==A__wsopen;
    u32 path=wide ? w_narrow(a[0]) : a[0],mode=a[1],fail=fd ? UINT32_MAX : 0;
    if (!path) return fail;
    if (!fd) {
        u32 arg=wide ? w_narrow(mode) : mode;
        if (!arg) return fail;
        const char *s=w_str(arg);
        if (!*s || !strchr("rwa",*s)) return fail;
        mode=*s=='r' ? 0 : *s=='w' ? 0x301 : 0x109;
        if (strchr(s,'+')) mode=(mode&~3u)|2;
    }
    u32 access=mode&2 ? 0xc0000000u : mode&1 ? 0x40000000u : 0x80000000u;
    u32 create=mode&256 ? (mode&1024 ? 1u : mode&512 ? 2u : 4u) : mode&512 ? 5u : 3u;
    u32 args[]={path,access,3,0,create,0,0};
    u32 h=w_journal(A_CreateFileA,args,w_file);
    if (h==UINT32_MAX) return fail;
    if (mode&8) {
        u32 seek[]={h,0,0,2};
        w_journal(A_SetFilePointer,seek,w_file);
    }
    return h;
}

static u32 split_path(WApi api,const u32 *a)
{
    int wide=api==A__wsplitpath;
    u32 src=wide ? w_narrow(a[0]) : a[0];
    if (!src) return 0;
    const char *s=w_str(src);
    size_t n=strlen(s);
    if (n>=260) return 0;
    const char *drive=s+((n>=2 && s[1]==':') ? 2 : 0),*file=drive,*dot=s+n;
    for (const char *at=drive;*at;++at) {
        if (*at=='/' || *at=='\\') { file=at+1; dot=s+n; }
        if (*at=='.') dot=at;
    }
    const char *fields[]={s,drive,file,dot,s+n};
    for (u32 i=0;i<4;++i) if (a[i+1]) {
        u32 out=a[i+1],len=(u32)(fields[i+1]-fields[i]);
        if (wide) {
            for (u32 j=0;j<len;++j) wr16(out+2*j,(u8)fields[i][j]);
            wr16(out+2*len,0);
        } else {
            if (len) memcpy(w_ptr(out,len,1),fields[i],len);
            wr8(out+len,0);
        }
    }
    return 0;
}

static u32 format(WApi api,const u32 *a)
{
    int wide=api==A__vsnwprintf || api==A__snwprintf;
    u32 fmt=a[api==A_sprintf ? 1 : 2],max=api==A_sprintf ? 1024 : a[1];
    u32 args=api==A__vsnprintf || api==A__vsnwprintf ? a[3] : w_thread->cpu.esp+(api==A_sprintf ? 12 : 16);
    u32 buf=w_thread->cpu.esp-2064;
    wr16(buf,0);
    u32 n=wide ? w_format_wide(buf,fmt,args) : w_try_format(buf,w_str(fmt),args);
    if (n==UINT32_MAX) return n;
    u32 bytes=(n>=max ? max : n+1)*(wide ? 2 : 1);
    if (bytes) memmove(w_ptr(a[0],bytes,1),w_ptr(buf,bytes,0),bytes);
    return n>max ? UINT32_MAX : n;
}

u32 w_crt_io(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2],tmp=w_thread->cpu.esp-16;
    switch (api) {
    case A_sprintf: case A__snprintf: case A__snwprintf: case A__vsnprintf: case A__vsnwprintf:
        return format(api,a);
    case A__splitpath: case A__wsplitpath: return split_path(api,a);
    case A__wmakepath: {
        wchar_t path[260]={0};
        u32 n=0;
        for (u32 i=1;i<=4;++i) if (a[i] && rd16(a[i])) {
            const wchar_t *field=w_utf16(a[i]);
            u32 len=i==1 ? 1 : (u32)wcslen(field);
            if (n+len+2>260) { wr16(p,0); return 0; }
            if (i==4 && *field!='.') path[n++]='.';
            memcpy(path+n,field,2*len); n+=len;
            if (i==1) path[n++]=':';
            if (i==2 && path[n-1]!='/' && path[n-1]!='\\') path[n++]='\\';
        }
        memcpy(w_ptr(p,2*n+2,1),path,2*n+2); return 0;
    }
    case A__fullpath: case A__wfullpath: {
        int wide=api==A__wfullpath;
        u32 in=wide ? w_narrow(q) : q;
        if (!p) { r=260; u32 size[]={wide ? 520u : 260u,0,0}; p=w_crt(A_malloc,size); }
        u32 args[]={in,r,p,0};
        u32 n=p && in ? w_path_api(wide ? A_GetFullPathNameW : A_GetFullPathNameA,args) : 0;
        return n && n<r ? p : 0;
    }
    case A__wgetenv: {
        u32 args[]={p,0,0};
        u32 n=w_environment(A_GetEnvironmentVariableW,args);
        if (!n) return 0;
        args[1]=w_alloc(2*n); args[2]=n;
        w_environment(A_GetEnvironmentVariableW,args); return args[1];
    }
    case A__access: return w_extended(A_GetFileAttributesA,a)==UINT32_MAX ? UINT32_MAX : 0;
    case A__wfopen: case A__wfsopen: case A__fsopen: case A_fopen:
    case A__sopen: case A__wsopen: case A__wopen: return stream(api,a);
    case A__open_osfhandle: case A__get_osfhandle: return w_handle(p,W_FILE) ? p : UINT32_MAX;
    case A_fclose: case A__close:
        if (!w_handle(p,W_FILE)) return UINT32_MAX;
        w_close(p); return 0;
    case A_fread: case A__read: case A__write: {
        int items=api==A_fread;
        if (items && (!q || !r || r>UINT32_MAX/q)) return 0;
        u32 io[]={items ? a[3] : p,items ? p : q,items ? r*q : r,tmp,0};
        if (!w_journal(api==A__write ? A_WriteFile : A_ReadFile,io,w_file)) return items ? 0 : UINT32_MAX;
        return rd32(tmp)/(items ? q : 1);
    }
    case A_ftell: case A_fseek: case A__lseeki64: case A__chsize: {
        int large=api==A__lseeki64;
        u32 seek[]={p,api==A_ftell ? 0 : q,large ? tmp : 0,large ? a[3] : api==A_ftell ? 1u : r};
        if (api==A__chsize) seek[3]=0;
        if (large) wr32(tmp,r);
        u32 pos=w_journal(A_SetFilePointer,seek,w_file);
        if (large) w_thread->cpu.edx=pos==UINT32_MAX ? UINT32_MAX : rd32(tmp);
        if (pos==UINT32_MAX || large || api==A_ftell) return pos;
        if (api==A__chsize && !w_journal(A_SetEndOfFile,a,w_file)) return UINT32_MAX;
        return 0;
    }
    case A___unDName: return 0; /* No undecorator. DbgHelp can use the original name. */
    default: return w_error(50);
    }
}
