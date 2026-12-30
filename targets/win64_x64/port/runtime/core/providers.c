/* The guest sees an offline replay provider and empty certificate stores.
   No key operations, host trust decisions, network access or host entropy. */
#include "extensions.h"
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib,"crypt32.lib")

typedef struct Providers {u32 serial,stores[16];} Providers;
static const wchar_t provider[]=L"W64 Offline Replay Provider";
static const char label[]="W64 Offline Replay Provider";

static u64 copy_result(Machine *m,u64 output,u64 size,const void *value,u32 bytes)
{
    if(!size) return failed(m,87);
    u32 cap=(u32)GET(size,4);
    PUT(size,4,bytes);
    if(!output) return 1;
    if(cap<bytes) return failed(m,ERROR_MORE_DATA);
    memcpy(M(output,bytes),value,bytes);return 1;
}
static u64 store(Machine *m,const char *name)
{
    Providers *p=extension(m,X_PROVIDER,sizeof *p);
    if(!p) return failed(m,8);
    u64 a=A(0),b=A(1);
    if(IS("CertOpenSystemStoreW") || IS("CertOpenSystemStoreA")){
        if(!b || !GET(b,1)) return failed(m,87);
        for(u32 i=0;i<16;i++) if(!p->stores[i])
            return p->stores[i]=0x65000000+(++p->serial&0xffffff);
        return failed(m,8);
    }
    for(u32 i=0;i<16;i++) if(a && a==p->stores[i]){
        if(IS("CertCloseStore")){p->stores[i]=0;return 1;}
        if(IS("CertEnumCertificatesInStore")) return failed(m,0x80092004u);
        if(A(5)) PUT(A(5),8,0);
        return failed(m,5);
    }
    return failed(m,6);
}
u64 w_providers(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("CryptMsgGetParam")) return failed(m,6);
    if(IS("CryptVerifySignatureA")){
        /* The offline provider issues neither hash nor public-key handles. */
        return failed(m,!a || !d || !b || !U(2)?ERROR_INVALID_PARAMETER:0x80090002u);
    }
    if(IS("CryptBinaryToStringA")){
        u64 count=A(4);
        const BYTE *data=w_try_ptr(m,a,U(1),0);
        if(!data || !w_try_ptr(m,count,4,1)) return failed(m,87);
        DWORD need=0;
        if(!CryptBinaryToStringA(data,U(1),U(2),NULL,&need)) return failed(m,GetLastError());
        DWORD cap=(DWORD)GET(count,4);
        PUT(count,4,need);
        if(!d) return 1;
        if(cap<need) return failed(m,ERROR_MORE_DATA);
        char *dst=(char *)w_try_ptr(m,d,need,1);
        if(!dst) return failed(m,87);
        if(!CryptBinaryToStringA(data,U(1),U(2),dst,&need)) return failed(m,GetLastError());
        PUT(count,4,need);return 1;
    }
    if(IS("InitSecurityInterfaceW")) return failed(m,ERROR_NOT_SUPPORTED);
    if(IS("Tbsi_GetDeviceInfo")) return 0x8028400f; /* TBS_E_TPM_NOT_FOUND */
    if(IS("SystemFunction036")){
        if(!a && U(1)) return failed(m,87);
        if(U(1)>m->capacity) return failed(m,8);
        if(U(1)){
            u8 *data=M(a,U(1));
            for(u32 i=0;i<U(1);i++){
                m->d.entropy=m->d.entropy*1664525u+1013904223u;
                data[i]=(u8)(m->d.entropy>>24);
            }
        }
        return 1;
    }
    if(IS("CryptAcquireContextW")){
        if(!a) return failed(m,87);
        PUT(a,8,0);
        if((b && GET(b,2)) || (U(4)&(CRYPT_NEWKEYSET|CRYPT_DELETEKEYSET|CRYPT_MACHINE_KEYSET)))
            return failed(m,0x80090016u);
        if((c && _wcsicmp(w_wide(m,c),provider)) || (U(3)!=PROV_RSA_FULL && U(3)!=PROV_RSA_AES))
            return failed(m,0x80090017u);
        PUT(a,8,0x57435259);return 1;
    }
    if(IS("CryptEnumProvidersW")){
        if(b || U(2) || !d) return failed(m,87);
        if(U(0)) return failed(m,ERROR_NO_MORE_ITEMS);
        PUT(d,4,PROV_RSA_FULL);
        return copy_result(m,A(4),A(5),provider,sizeof provider);
    }
    if(IS("CryptGetProvParam")){
        if(a!=0x57435259) return failed(m,6);
        if(U(1)==PP_NAME) return copy_result(m,c,d,label,sizeof label);
        u32 value;
        switch(U(1)){
        case PP_PROVTYPE:value=PROV_RSA_FULL;break;
        case PP_VERSION:value=0x100;break;
        case PP_IMPTYPE:value=CRYPT_IMPL_SOFTWARE;break;
        case PP_ENUMALGS:case PP_ENUMALGS_EX:return failed(m,ERROR_NO_MORE_ITEMS);
        default:return failed(m,ERROR_NOT_SUPPORTED);
        }
        return copy_result(m,c,d,&value,4);
    }
    if(IS("CryptGetUserKey")){if(c) PUT(c,8,0);return failed(m,0x8009000du);}
    if(IS("CryptSetHashParam") || IS("CryptSignHashW")) return failed(m,0x80090002u);
    if(IS("CryptDecrypt") || IS("CryptExportKey")) return failed(m,0x80090003u);
    if(IS("CertVerifyCertificateChainPolicy")){
        if(d && GET(d,4)>=24){
            PUT(d+4,4,0x800b0109u);PUT(d+8,8,BAD64);PUT(d+16,8,0);
        }
        return failed(m,ERROR_NOT_SUPPORTED);
    }
    if(IS("CertDuplicateCertificateContext") || IS("CertGetCertificateContextProperty") ||
       IS("CertGetEnhancedKeyUsage") || IS("CertGetIntendedKeyUsage") || IS("CryptEncodeObject"))
        return failed(m,ERROR_NOT_SUPPORTED);
    return store(m,name);
}
