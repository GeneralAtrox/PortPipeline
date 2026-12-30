/* A local non-admin player. No host tokens, account database, services,
   impersonation, external process or persistent security changes. */
#include "extensions.h"
#include <windows.h>
#include <accctrl.h>

typedef struct Tokens {u32 serial,handles[32],luid,managers[16];} Tokens;
static const u32 player[]={0x0501,0x05000000,21,1,2,3,1001};
static const u32 users[]={0x0201,0x05000000,32,545};
static const u32 medium[]={0x0101,0x10000000,8192};

static u32 sid_size(Machine *m,u64 sid)
{
    if(!sid || GET(sid,1)!=1 || GET(sid+1,1)>15) return 0;
    return 8+4*(u32)GET(sid+1,1);
}
static u64 info(Machine *m,u32 kind,u64 out,u32 cap,u64 needed,u32 impersonation)
{
    u32 n=4,value=0,off=0,size=0;
    const void *sid=NULL;
    if(!needed) return failed(m,87);
    switch(kind){
    case TokenUser:off=16;sid=player;size=sizeof player;break;
    case TokenOwner:off=8;sid=player;size=sizeof player;break;
    case TokenPrimaryGroup:off=8;sid=users;size=sizeof users;break;
    case TokenIntegrityLevel:off=16;sid=medium;size=sizeof medium;break;
    case TokenGroups:off=24;sid=users;size=sizeof users;break;
    case TokenType:value=impersonation?TokenImpersonation:TokenPrimary;break;
    case TokenImpersonationLevel:
        if(!impersonation) return failed(m,ERROR_BAD_TOKEN_TYPE);
        value=impersonation-1;break;
    case TokenElevationType:value=TokenElevationTypeDefault;break;
    case TokenSessionId:value=1;break;
    case TokenDefaultDacl:n=8;break;
    case TokenPrivileges:case TokenElevation:case TokenVirtualizationAllowed:
    case TokenVirtualizationEnabled:case TokenIsAppContainer:case TokenUIAccess:
    case TokenHasRestrictions:case TokenRestrictedSids:break;
    default:return failed(m,87);
    }
    if(off) n=off+size;
    PUT(needed,4,n);
    if(!out || cap<n) return failed(m,122);
    memset(M(out,n),0,n);
    if(!sid){PUT(out,4,value);return 1;}
    memcpy(M(out+off,size),sid,size);
    if(kind==TokenGroups){PUT(out,4,1);PUT(out+16,4,7);out+=8;off-=8;}
    if(kind==TokenIntegrityLevel) PUT(out+8,4,SE_GROUP_INTEGRITY|SE_GROUP_INTEGRITY_ENABLED);
    PUT(out,8,out+off);
    return 1;
}
static u64 issue(Machine *m,Tokens *t,u64 out,u32 level)
{
    if(!out) return failed(m,87);
    for(int i=0;i<32;i++) if(!t->handles[i]){
        t->serial=(t->serial+1)&0x1fffffu;
        t->handles[i]=0x61000000u+t->serial*8+level;
        PUT(out,8,t->handles[i]);return 1;
    }
    return failed(m,8);
}
static u64 tokens(Machine *m,Tokens *t,const char *name)
{
    u64 a=A(0),c=A(2);
    if(IS("OpenProcessToken")) return a==BAD64?issue(m,t,c,0):failed(m,6);
    if(IS("OpenThreadToken")) return failed(m,ERROR_NO_TOKEN);
    if(IS("RevertToSelf")) return 1;
    for(int i=0;i<32;i++) if(a && a==t->handles[i]){
        if(IS("CloseHandle")){t->handles[i]=0;return 1;}
        if(IS("GetTokenInformation")) return info(m,U(1),c,U(3),A(4),U(0)&7);
        if(IS("DuplicateToken")) return U(1)>3?failed(m,87):issue(m,t,c,U(1)+1);
        return failed(m,ERROR_PRIVILEGE_NOT_HELD);
    }
    return failed(m,6);
}
static u64 lookup(Machine *m)
{
    u64 sid=A(1),user=A(2),len=A(3),domain=A(4),cap=A(5),kind=A(6);
    if(A(0) && GET(A(0),2)) return failed(m,ERROR_BAD_NETPATH);
    if(!len || !cap || !kind) return failed(m,87);
    u32 size=sid_size(m,sid);
    int group=size==sizeof users && !memcmp(R(sid,size),users,size);
    if(!group && (size!=sizeof player || memcmp(R(sid,size),player,size))) return failed(m,ERROR_NONE_MAPPED);
    u32 n=group?5:6,k=group?7:3;
    if(!user || !domain || GET(len,4)<=n || GET(cap,4)<=k){
        PUT(len,4,n+1);PUT(cap,4,k+1);return failed(m,122);
    }
    memcpy(M(user,2*n+2),group?L"Users":L"Player",2*n+2);
    memcpy(M(domain,2*k+2),group?L"BUILTIN":L"W64",2*k+2);
    PUT(len,4,n);PUT(cap,4,k);PUT(kind,4,group?SidTypeAlias:SidTypeUser);return 1;
}
static void trustee(Machine *m,u64 p,u64 target,u32 form)
{
    memset(M(p,32),0,32);PUT(p+12,4,form);PUT(p+24,8,target);
}
/* Construct self-relative ACLs directly. Name trustees are limited to Player. */
static u32 entries(Machine *m,u32 n,u64 rows,u64 old,u64 *out)
{
    if(n>128 || (n && !rows)) return 87;
    u32 bytes=old?(u32)GET(old+2,2):8,count=old?(u32)GET(old+4,2):0;
    if(bytes<8 || bytes+76*n>65535 || count+n>65535) return ERROR_INVALID_ACL;
    u64 p=w_alloc(m,bytes+76*n);
    if(!p) return 8;
    if(old) memcpy(M(p,bytes),R(old,bytes),bytes);
    for(u32 i=0;i<n;i++){
        u64 row=rows+i*48,sid=GET(row+40,8),ace=p+bytes;
        u32 mode=(u32)GET(row+4,4),form=(u32)GET(row+28,4);
        if(!sid || mode<1 || mode>3 || (form!=TRUSTEE_IS_NAME && form!=TRUSTEE_IS_SID)){
            w_free(m,p);return ERROR_NOT_SUPPORTED;
        }
        u32 size=form==TRUSTEE_IS_NAME?sizeof player:sid_size(m,sid);
        if(!size || (form==TRUSTEE_IS_NAME && _wcsicmp(w_wide(m,sid),L"Player"))){
            w_free(m,p);return ERROR_NONE_MAPPED;
        }
        PUT(ace,1,mode==DENY_ACCESS);PUT(ace+1,1,GET(row+8,1));PUT(ace+2,2,size+8);
        PUT(ace+4,4,GET(row,4));
        if(form==TRUSTEE_IS_NAME) memcpy(M(ace+8,size),player,size);
        else memcpy(M(ace+8,size),R(sid,size),size);
        bytes+=8+size;
    }
    PUT(p,1,2);PUT(p+2,2,bytes);PUT(p+4,2,count+n);*out=p;return 0;
}
static u32 rights(Machine *m,u64 acl,u64 who,u64 out)
{
    if(!acl || !who || !out) return 87;
    u64 sid=GET(who+24,8);
    if(GET(who+12,4)!=TRUSTEE_IS_SID || !sid_size(m,sid)) return ERROR_INVALID_SID;
    u32 allow=0,deny=0;
    u64 end=acl+GET(acl+2,2),row=acl+8;
    for(u32 i=0;i<GET(acl+4,2);i++){
        if(row+16>end) return ERROR_INVALID_ACL;
        u64 n=GET(row+2,2);
        if(n<16 || row+n>end) return ERROR_INVALID_ACL;
        if(n==8+sid_size(m,sid) && !memcmp(R(row+8,n-8),R(sid,n-8),n-8)){
            if(GET(row,1)==1) deny|=(u32)GET(row+4,4);
            else if(!GET(row,1)) allow|=(u32)GET(row+4,4);
        }
        row+=n;
    }
    PUT(out,4,allow&~deny);return 0;
}
static u32 descriptor(Machine *m,u64 owner,u64 group,u64 acl,u64 size,u64 result)
{
    if(!result) return 87;
    u32 a=owner?sid_size(m,owner):sizeof player,b=group?sid_size(m,group):sizeof users;
    if(!a || !b) return ERROR_INVALID_SID;
    u32 bytes=acl?(u32)GET(acl+2,2):8,n=20+a+b+bytes;
    u64 p=w_alloc(m,n);
    if(!p) return 8;
    PUT(p,1,1);PUT(p+2,2,SE_SELF_RELATIVE|SE_DACL_PRESENT);PUT(p+4,4,20);
    PUT(p+8,4,20+a);PUT(p+16,4,20+a+b);
    memcpy(M(p+20,a),owner?(const void *)R(owner,a):player,a);
    memcpy(M(p+20+a,b),group?(const void *)R(group,b):users,b);
    if(acl) memcpy(M(p+20+a+b,bytes),R(acl,bytes),bytes);
    else{PUT(p+20+a+b,1,2);PUT(p+22+a+b,2,8);}
    if(size) PUT(size,4,n);
    PUT(result,8,p);return 0;
}
/* Local SDDL subset for explicit allow/deny DACLs. Never resolve names
   through the host account database. Reject unsupported rights or trustees. */
static u64 convert(Machine *m,u64 text,u64 result,u64 size)
{
    const wchar_t *s=w_wide(m,text);
    if(wcsncmp(s,L"D:",2)) return failed(m,ERROR_NOT_SUPPORTED);
    s+=2;
    u64 acl=w_alloc(m,1024);
    if(!acl) return failed(m,8);
    u32 bytes=8,count=0;
    while(*s){
        if(bytes>1000 || (*s!='(') || (s[1]!='A' && s[1]!='D') || wcsncmp(s+2,L";;",2)) break;
        int deny=s[1]=='D';
        const wchar_t *rights=s+4;
        u32 mask=0;
        while(*rights=='G'){
            u32 bit=rights[1]=='A'?GENERIC_ALL: rights[1]=='R'?GENERIC_READ:
                rights[1]=='W'?GENERIC_WRITE:rights[1]=='X'?GENERIC_EXECUTE:0;
            if(!bit) break;
            mask|=bit;rights+=2;
        }
        if(!mask || wcsncmp(rights,L";;;",3)) break;
        const wchar_t *who=rights+3;
        int world=!wcsncmp(who,L"WD)",3),system=!wcsncmp(who,L"SY)",3);
        if(!world && !system && wcsncmp(who,L"BA)",3) && wcsncmp(who,L"BU)",3)) break;
        u64 ace=acl+bytes;
        u32 len=world || system?20:24;
        PUT(ace,1,deny);PUT(ace+2,2,len);PUT(ace+4,4,mask);
        PUT(ace+8,1,1);PUT(ace+9,1,len==20?1:2);PUT(ace+15,1,world?1:5);
        PUT(ace+16,4,world?0:system?18:32);
        if(len==24) PUT(ace+20,4,who[1]=='A'?544:545);
        bytes+=len;count++;s=who+3;
    }
    PUT(acl,1,2);PUT(acl+2,2,bytes);PUT(acl+4,2,count);
    u32 err=*s?ERROR_NOT_SUPPORTED:descriptor(m,0,0,acl,size,result);
    w_free(m,acl);return err?failed(m,err):1;
}
static u64 security(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3),acl=0;
    if(IS("BuildTrusteeWithSidW")){if(a) trustee(m,a,b,TRUSTEE_IS_SID);return 0;}
    if(IS("BuildExplicitAccessWithNameW")){
        if(a){
            memset(M(a,48),0,48);PUT(a,4,c);PUT(a+4,4,d);PUT(a+8,4,U(4));
            trustee(m,a+16,b,TRUSTEE_IS_NAME);
        }
        return 0;
    }
    if(IS("GetEffectiveRightsFromAclW")) return rights(m,a,b,c);
    if(IS("SetEntriesInAclW")){
        if(!d) return 87;
        u32 err=entries(m,U(0),b,c,&acl);
        PUT(d,8,acl);return err;
    }
    if(IS("BuildSecurityDescriptorW")){
        if(A(4) || A(6) || (a && GET(a+12,4)) || (b && GET(b+12,4))) return ERROR_NOT_SUPPORTED;
        u32 err=entries(m,U(2),d,0,&acl);
        if(!err) err=descriptor(m,a?GET(a+24,8):0,b?GET(b+24,8):0,acl,A(7),A(8));
        w_free(m,acl);return err;
    }
    if(IS("ConvertStringSecurityDescriptorToSecurityDescriptorW")){
        if(!a || b!=1 || !c) return failed(m,87);
        return convert(m,a,c,d);
    }
    if(IS("GetNamedSecurityInfoW")){
        wchar_t path[260];
        if(!a || U(1)!=SE_FILE_OBJECT || (U(2)&8) || w_attributes(m,a,path)==INVALID_FILE_ATTRIBUTES) return ERROR_ACCESS_DENIED;
        u32 err=descriptor(m,0,0,0,0,A(7));
        if(err) return err;
        u64 p=GET(A(7),8);
        if(d) PUT(d,8,p+20);
        if(A(4)) PUT(A(4),8,p+20+sizeof player);
        if(A(5)) PUT(A(5),8,p+GET(p+16,4));
        if(A(6)) PUT(A(6),8,0);
        return 0;
    }
    return ERROR_ACCESS_DENIED;
}
u64 w_identity(Machine *m,const char *name)
{
    /* Offline profile has no stored credentials or authentication provider. */
    if(IS("CredFree")) return 0;
    if(IS("CredReadW") || IS("CredDeleteW")) return failed(m,ERROR_NOT_FOUND);
    if(IS("CredWriteW") || IS("AccessCheck") || IS("GetFileSecurityW") || IS("ImpersonateSelf"))
        return failed(m,ERROR_ACCESS_DENIED);
    if(IS("AcquireCredentialsHandleA")) return 0x8009030eu;
    if(IS("InitializeSecurityContextA") || IS("CompleteAuthToken") ||
       IS("FreeCredentialsHandle") || IS("DeleteSecurityContext")) return 0x80090301u;
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("GetSidSubAuthorityCount")) return w_try_ptr(m,a,8,0) && sid_size(m,a)?a+1:0;
    if(IS("GetLengthSid")) return sid_size(m,a);
    if(IS("GetSidSubAuthority")) return sid_size(m,a) && U(1)<GET(a+1,1)?a+8+4*U(1):0;
    if(IS("FreeSid")){w_free(m,a);return 0;}
    if(IS("AllocateAndInitializeSid")){
        u32 n=(u8)b;
        if(!a || n>8 || !A(10)) return failed(m,87);
        u64 sid=w_alloc(m,8+n*4);
        if(!sid) return failed(m,8);
        PUT(sid,1,1);PUT(sid+1,1,n);memcpy(M(sid+2,6),R(a,6),6);
        for(u32 i=0;i<n;i++) PUT(sid+8+i*4,4,U(i+2));
        PUT(A(10),8,sid);return 1;
    }
    if(IS("CopySid")){
        u32 n=sid_size(m,c);
        if(!n || !b) return failed(m,ERROR_INVALID_SID);
        if(U(0)<n) return failed(m,122);
        memmove(M(b,n),R(c,n),n);return 1;
    }
    if(IS("LookupAccountSidW")) return lookup(m);
    if(IS("LookupPrivilegeValueW")){
        static const wchar_t *const names[]={L"SeBackupPrivilege",L"SeRestorePrivilege",
            L"SeShutdownPrivilege",L"SeDebugPrivilege",L"SeAuditPrivilege",L"SeSystemEnvironmentPrivilege",
            L"SeChangeNotifyPrivilege",L"SeRemoteShutdownPrivilege"};
        if(a || !b || !c) return failed(m,87);
        for(u32 i=0;i<8;i++) if(!_wcsicmp(w_wide(m,b),names[i])){PUT(c,8,17+i);return 1;}
        return failed(m,ERROR_NO_SUCH_PRIVILEGE);
    }
    if(strstr(name,"Security") || strstr(name,"Acl") || !strncmp(name,"Build",5)) return security(m,name);
    Tokens *t=extension(m,X_TOKEN,sizeof *t);
    if(!t) return failed(m,8);
    if(IS("AllocateLocallyUniqueId")){
        if(!a) return failed(m,87);
        PUT(a,8,0x10000ull+(++t->luid));return 1;
    }
    if(IS("OpenSCManagerW")){
        if((a && GET(a,2)) || (U(2)&~0x20005u)) return failed(m,5);
        for(u32 i=0;i<16;i++) if(!t->managers[i])
            return t->managers[i]=0x64000000u+(++t->serial&0xffffff);
        return failed(m,8);
    }
    if(IS("CloseServiceHandle") || IS("OpenServiceW")){
        for(u32 i=0;i<16;i++) if(a && a==t->managers[i]){
            if(IS("OpenServiceW")) return failed(m,ERROR_SERVICE_DOES_NOT_EXIST);
            t->managers[i]=0;return 1;
        }
        return failed(m,6);
    }
    if(IS("QueryServiceStatusEx") || IS("SetServiceStatus")) return failed(m,6);
    if(IS("NotifyServiceStatusChangeW")) return ERROR_INVALID_HANDLE;
    if(IS("RegisterServiceCtrlHandlerA") || IS("StartServiceCtrlDispatcherA"))
        return failed(m,ERROR_FAILED_SERVICE_CONTROLLER_CONNECT);
    if(IS("CreateProcessWithLogonW")) return failed(m,5);
    return tokens(m,t,name);
}
