#include <windows.h>
#include "w32_history.h"
#include "w32_loader.h"

static wchar_t env[16384]=L"PATH=" GUEST_ROOT "\0TEMP=" GUEST_ROOT "Temp\0TMP=" GUEST_ROOT "Temp\0"
    L"SystemDrive=C:" "\0SystemRoot=" GUEST_ROOT "Windows\0USERPROFILE=" GUEST_ROOT "\0"
    L"APPDATA=" GUEST_ROOT "AppData\0LOCALAPPDATA=" GUEST_ROOT "LocalAppData\0"
    L"ALLUSERSPROFILE=" GUEST_ROOT "ProgramData\0USERNAME=Player\0"
    L"NUMBER_OF_PROCESSORS=1\0PROCESSOR_ARCHITECTURE=x86\0";
static u32 copies[64][2];

void w_state_environment(Snapshot *s)
{
    SAVE(env); SAVE(copies);
}

static int read_string(u32 p,int wide,wchar_t *dest)
{
    if (!wide) return MultiByteToWideChar(1252,0,w_str(p),-1,dest,4096);
    for (u32 i=0;i<4096;++i) {
        dest[i]=(wchar_t)rd16(p+2*i);
        if (!dest[i]) return 1;
    }
    return 0;
}

u32 w_environment(WApi api,const u32 *a)
{
    size_t n=0;
    while (env[n]) n+=wcslen(env+n)+1;
    if (api==A_ExpandEnvironmentStringsA || api==A_ExpandEnvironmentStringsW) {
        wchar_t src[4096],out[32768];
        int wide=api==A_ExpandEnvironmentStringsW;
        if (!read_string(a[0],wide,src)) return w_error(87);
        u32 at=0;
        for (const wchar_t *s=src;*s;) {
            const wchar_t *end=*s=='%' ? wcschr(s+1,'%') : NULL,*value=NULL;
            if (end) {
                size_t k=(size_t)(end-s-1);
                for (size_t i=0;i<n;i+=wcslen(env+i)+1)
                    if (!_wcsnicmp(env+i,s+1,k) && env[i+k]=='=') { value=env+i+k+1; break; }
            }
            u32 len=value ? (u32)wcslen(value) : 1;
            if (at+len>=32768) return w_error(122);
            memcpy(out+at,value ? value : s,2*len);
            at+=len; s=value ? end+1 : s+1;
        }
        out[at++]=0;
        if (at<=a[2]) {
            if (wide) memcpy(w_ptr(a[1],2*at,1),out,2*at);
            else WideCharToMultiByte(1252,0,out,-1,(char *)w_ptr(a[1],at,1),(int)at,NULL,NULL);
        }
        return at;
    }
    if (api==A_GetEnvironmentVariableA || api==A_GetEnvironmentVariableW) {
        wchar_t key[4096];
        if (!read_string(a[0],api==A_GetEnvironmentVariableW,key) || !*key) return w_error(87);
        size_t len=wcslen(key);
        for (size_t i=0;i<n;i+=wcslen(env+i)+1) {
            if (_wcsnicmp(env+i,key,len) || env[i+len]!=L'=') continue;
            const wchar_t *value=env+i+len+1;
            u32 size=(u32)wcslen(value)+1;
            if (a[2]<size) return size;
            if (api==A_GetEnvironmentVariableW) memcpy(w_ptr(a[1],2*size,1),value,2*size);
            else WideCharToMultiByte(1252,0,value,-1,(char *)w_ptr(a[1],size,1),(int)size,NULL,NULL);
            return size-1;
        }
        return w_error(203);
    }
    if (api==A_SetEnvironmentVariableA || api==A_SetEnvironmentVariableW) {
        wchar_t key[4096],value[4096];
        int wide=api==A_SetEnvironmentVariableW;
        if (!read_string(a[0],wide,key) || !key[0] || wcschr(key+1,L'=') ||
            (a[1] && !read_string(a[1],wide,value))) return w_error(87);
        size_t len=wcslen(key),start=0;
        while (start<n && (_wcsnicmp(env+start,key,len) || env[start+len]!=L'='))
            start+=wcslen(env+start)+1;
        if (start==n && !a[1]) return w_error(203);
        size_t old=start<n ? wcslen(env+start)+1 : 0;
        if (a[1] && n-old+len+wcslen(value)+3>16384) return w_error(8);
        memmove(env+start,env+start+old,(n-start-old+1)*2);
        n-=old;
        if (a[1]) {
            memcpy(env+n,key,len*2); env[n+len]=L'=';
            wcscpy_s(env+n+len+1,16384-n-len-1,value);
            env[n+len+2+wcslen(value)]=0;
        } else if (!n) env[1]=0;
        return 1;
    }
    int wide=api==A_GetEnvironmentStringsW || api==A_FreeEnvironmentStringsW;
    int get=api==A_GetEnvironmentStrings || api==A_GetEnvironmentStringsW;
    for (u32 i=0;i<64;++i) {
        if (get && !copies[i][0]) {
            u32 words=n ? (u32)n+1 : 2;
            u32 args[]={0,words*2};
            u32 p=w_heap(A_GlobalAlloc,args);
            if (!p) return 0;
            if (wide) memcpy(w_ptr(p,words*2,1),env,words*2);
            else WideCharToMultiByte(1252,0,env,(int)words,(char *)w_ptr(p,words,1),(int)words,NULL,NULL);
            copies[i][0]=p; copies[i][1]=(u32)wide;
            return p;
        }
        if (!get && a[0] && copies[i][0]==a[0] && copies[i][1]==(u32)wide) {
            copies[i][0]=0;
            return !w_heap(A_GlobalFree,a);
        }
    }
    return w_error(get ? 8 : 87);
}
