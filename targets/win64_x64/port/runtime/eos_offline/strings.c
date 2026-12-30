/* EOS IDs are opaque, interned guest values. Parsing a public identifier
   never logs in a user or establishes an account relationship. */
#include "eos.h"

static u64 result_text(Machine *m,Eos *s,u32 code)
{
    static const char *const labels[]={
        "Success","NoConnection","InvalidCredentials","InvalidUser","InvalidAuth","AccessDenied",
        "MissingPermissions","Token_Not_Account","TooManyRequests","AlreadyPending","InvalidParameters",
        "InvalidRequest","UnrecognizedResponse","IncompatibleVersion","NotConfigured","AlreadyConfigured",
        "NotImplemented","Canceled","NotFound","OperationWillRetry","NoChange","VersionMismatch",
        "LimitExceeded","Disabled","DuplicateNotAllowed","MissingParameters_DEPRECATED","InvalidSandboxId",
        "TimedOut","PartialResult","Missing_Role","Missing_Feature","Invalid_Sandbox","Invalid_Deployment",
        "Invalid_Product","Invalid_ProductUserID","ServiceFailure","CacheDirectoryMissing","CacheDirectoryInvalid",
        "InvalidState","RequestInProgress","ApplicationSuspended","NetworkDisconnected","InsufficientOutputBuffer",
        "ClientPolicyMissingAction"
    };
    if(code>=sizeof labels/sizeof *labels) code=44;
    snprintf(s->strings[code],sizeof s->strings[code],"EOS_%s",code==44?"UnexpectedError":labels[code]);
    return sdk_root(m,X_EOS)+offsetof(Eos,strings)+code*sizeof s->strings[0];
}

static u64 encode(Machine *m,u64 src,u32 size,u64 out,u64 length)
{
    static const char hex[]="0123456789ABCDEF";
    if(!size || size>0x7fffffff || !w_try_ptr(m,src,size,0) || !out ||
       !w_try_ptr(m,length,4,1)) return INVALID_PARAMETERS;
    u32 cap=(u32)GET(length,4),need=2*size+1;
    PUT(length,4,need);
    if(cap<need) return LIMIT_EXCEEDED;
    u8 *dest=w_try_ptr(m,out,need,1),*in=w_try_ptr(m,src,size,0);
    if(!dest || (out<src+size && src<out+need)) return INVALID_PARAMETERS;
    for(u32 i=0;i<size;i++){
        dest[2*i]=hex[in[i]>>4];
        dest[2*i+1]=hex[in[i]&15];
    }
    dest[need-1]=0;
    return OK;
}

static u64 identifier(Machine *m,Eos *s,const char *name,u32 product)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(strstr(name,"_FromString")){
        char hex[33];
        if(!w_try_ptr(m,a,33,0) || GET(a+32,1)) return 0;
        for(int i=0;i<32;i++){
            int x=(int)GET(a+i,1);
            if(x>='A' && x<='F') x+=32;
            if(!((x>='0' && x<='9') || (x>='a' && x<='f'))) return 0;
            hex[i]=(char)x;
        }
        hex[32]=0;
        for(u32 i=0;i<s->used;i++)
            if(s->ids[i].product==product && !memcmp(s->ids[i].hex,hex,33))
                return s->ids[i].handle;
        if(s->used>=IDS) return 0;
        Identifier *id=s->ids+s->used;
        id->handle=0x51000000000ull+(++s->serial<<8);
        id->product=product;
        memcpy(id->hex,hex,33);
        s->used++;
        return id->handle;
    }
    u32 index=0;
    while(index<s->used && s->ids[index].handle!=a) index++;
    int valid=index<s->used && s->ids[index].product==product;
    if(strstr(name,"_IsValid")) return valid;
    if(!b || !w_try_ptr(m,c,4,1)) return INVALID_PARAMETERS;
    if(!valid) return INVALID_USER;
    u32 cap=(u32)GET(c,4);
    PUT(c,4,33);
    if(cap<33) return LIMIT_EXCEEDED;
    if(!w_try_ptr(m,b,33,1)) return INVALID_PARAMETERS;
    memmove(M(b,33),s->ids[index].hex,33);
    return OK;
}

u64 eos_helper(Machine *m,Eos *s,const char *name)
{
    if(IS("EOS_GetVersion")){
        static const char version[]="1.17.0-offline";
        memcpy(s->strings[45],version,sizeof version);
        return sdk_root(m,X_EOS)+offsetof(Eos,strings)+45*sizeof s->strings[0];
    }
    if(IS("EOS_EResult_ToString")) return result_text(m,s,(u32)A(0));
    if(IS("EOS_EResult_IsOperationComplete")) return (u32)A(0)!=19;
    if(IS("EOS_ByteArray_ToString")) return encode(m,A(0),(u32)A(1),A(2),A(3));
    return identifier(m,s,name,strstr(name,"ProductUserId_")!=NULL);
}
