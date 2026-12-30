/* PE32 ownership stays inside the guest heap. Shell launches and interactive
 * pickers cannot escape the virtual desktop. */
#include <windows.h>
#include <shellapi.h>
#include "w32.h"

static u32 command_args(u32 p,u32 dest)
{
    int count=0;
    if (!p || !dest) return w_error(87);
    /* An empty host command string would expose the runner's own filename. */
    const WCHAR *line=rd16(p) ? w_utf16(p) : w_utf16(w_extended(A_GetCommandLineW,(u32[3]){0}));
    LPWSTR *list=CommandLineToArgvW(line,&count);
    if (!list) return w_error(GetLastError());
    u32 bytes=4*((u32)count+1);
    for (int i=0;i<count;++i) bytes+=2*((u32)wcslen(list[i])+1);
    u32 args[]={0,bytes},base=w_heap(A_GlobalAlloc,args);
    if (base) {
        u32 text=base+4*((u32)count+1);
        for (u32 i=0;i<(u32)count;++i) {
            u32 n=2*((u32)wcslen(list[i])+1);
            wr32(base+4*i,text);
            memcpy(w_ptr(text,n,1),list[i],n); text+=n;
        }
        wr32(base+4*(u32)count,0); wr32(dest,(u32)count);
    }
    LocalFree(list);
    return base;
}

u32 w_integration(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_IsEqualGUID: return p && q && !memcmp(w_ptr(p,16,0),w_ptr(q,16,0),16);
    case A_CoTaskMemRealloc:
        if (!p) return w_ole(A_CoTaskMemAlloc,a+1);
        if (!q) return w_ole(A_CoTaskMemFree,a);
        return w_heap(A_GlobalReAlloc,(u32[]){p,q,0});
    case A_CommandLineToArgvW: return command_args(p,q);
    case A_SHBrowseForFolderW: return w_ole(A_SHBrowseForFolderA,a);
    case A_SHGetPathFromIDListW: if (q) wr16(q,0); return 0;
    case A_ShellExecuteExA: case A_ShellExecuteExW:
        if (!p || rd32(p)<60) return w_error(87);
        wr32(p+32,5); wr32(p+56,0); return w_error(5);
    case A_GetOpenFileNameW: case A_GetSaveFileNameW:
        if (!p || rd32(p)<76) return w_error(87);
        return 0; /* cancelled, CommDlgExtendedError == 0 */
    case A_GetFileTitleW: {
        const WCHAR *s=w_utf16(p),*title=s;
        for (;*s;++s) if (*s=='\\' || *s=='/' || *s==':') title=s+1;
        u32 n=(u32)(s-title)+1;
        if (n>r) return n;
        memmove(w_ptr(q,2*n,1),title,2*n); return 0;
    }
    case A_ImmGetIMEFileNameW: case A_ImmGetDescriptionW:
        if (q && r) wr16(q,0);
        return 0; /* en-US layout has no IME */
    case A_ImmSetCompositionStringW: return w_desktop(A_ImmSetCompositionStringA,a);
    default: return w_error(87);
    }
}

static u32 sid_length(u32 p)
{
    return w_security(A_GetLengthSid,(u32[]){p,0,0});
}

/* Single standard local account. No host token inspection or privileges. */
static u32 token_info(const u32 *a)
{
    if (!w_handle(a[0],W_TOKEN)) return w_error(6);
    u32 kind=a[1],out=a[2],bytes=4;
    if (!a[4]) return w_error(87);
    switch (kind) {
    case TokenUser: bytes=24; break;
    case TokenGroups: bytes=28; break;
    case TokenOwner: case TokenPrimaryGroup: bytes=20; break;
    case TokenPrivileges: case TokenType: case TokenElevation: case TokenElevationType:
    case TokenSessionId: case TokenIsAppContainer: case TokenVirtualizationEnabled: break;
    default: return w_error(87);
    }
    wr32(a[4],bytes);
    if (!out || a[3]<bytes) return w_error(122);
    memset(w_ptr(out,bytes,1),0,bytes);
    if (bytes>4) {
        u32 sid=out+bytes-16,group=kind==TokenGroups || kind==TokenPrimaryGroup;
        if (kind==TokenGroups) { wr32(out,1); out+=4; wr32(out+4,7); }
        wr32(out,sid); wr16(sid,0x201); wr8(sid+7,5);
        wr32(sid+8,group ? 32 : 21); wr32(sid+12,group ? 545 : 1000);
    } else if (kind==TokenType || kind==TokenElevationType || kind==TokenSessionId) wr32(out,1);
    return 1;
}

u32 w_identity(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_GetTokenInformation: return token_info(a);
    case A_LookupPrivilegeValueW: {
        u32 args[]={p,q ? w_narrow(q) : 0,r};
        return w_diagnostics(A_LookupPrivilegeValueA,args);
    }
    case A_IsValidSid: return !!sid_length(p);
    case A_EqualSid: {
        u32 size=sid_length(p);
        return size && size==sid_length(q) && !memcmp(w_ptr(p,size,0),w_ptr(q,size,0),size);
    }
    case A_GetSidLengthRequired: return 8+4*(p&255);
    case A_InitializeSid:
        if (!p || !q || r>15) return w_error(87);
        wr8(p,1); wr8(p+1,r); memmove(w_ptr(p+2,6,1),w_ptr(q,6,0),6); return 1;
    case A_CopySid: {
        u32 size=sid_length(r);
        if (!size) return w_error(1337);
        if (size>p) return w_error(122);
        memmove(w_ptr(q,size,1),w_ptr(r,size,0),size); return 1;
    }
    case A_GetSidSubAuthority: return sid_length(p) && q<rd8(p+1) ? p+8+4*q : 0;
    case A_GetSidIdentifierAuthority: return sid_length(p) ? p+2 : 0;
    case A_GetSidSubAuthorityCount: return sid_length(p) ? p+1 : 0;
    case A_GetSecurityDescriptorOwner: case A_GetSecurityDescriptorGroup: case A_GetSecurityDescriptorControl: {
        if (!q || !r || !w_security(A_IsValidSecurityDescriptor,a)) return w_error(1338);
        u32 flags=rd16(p+2);
        if (api==A_GetSecurityDescriptorControl) { wr16(q,flags); wr32(r,rd8(p)); return 1; }
        u32 bit=api==A_GetSecurityDescriptorOwner ? 1 : 2;
        wr32(q,rd32(p+4*bit)); wr32(r,!!(flags&bit)); return 1;
    }
    default: return w_error(87);
    }
}
