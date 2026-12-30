#include "ucrt.h"
#include <ctype.h>
#include <wctype.h>

static u64 secure_copy(Machine *m,const char *name)
{
    u64 dst=A(0),cap=A(1),src=A(2);
    u32 step=name[0]=='w'?2:1;
    int cat=strstr(name,"cat")!=NULL,bounded=strchr(name,'n')!=NULL;
    u64 limit=bounded?A(3):BAD64;
    if(!cap || cap>m->capacity/step || !uc_range(m,dst,step,1)) return uc_error(m,EINVAL);
    u64 prefix=cat?uc_length(m,dst,cap,step):0;
    if(prefix>=cap || (!src && limit)){PUT(dst,step,0);return uc_error(m,EINVAL);}
    u64 room=cap-prefix,n=uc_length(m,src,limit<room?limit:room,step);
    int truncated=n==room && bounded && limit==BAD64;
    if(truncated) --n;
    if(n>=room || !uc_range(m,dst+step*prefix,(n+1)*step,1)){
        PUT(dst,step,0);return uc_error(m,n==room?ERANGE:EINVAL);
    }
    if(n) memmove(M(dst+step*prefix,n*step),R(src,n*step),n*step);
    PUT(dst+(prefix+n)*step,step,0);
    return truncated?80:0;
}

static u64 token(Machine *m,const char *name)
{
    UCrt *s=uc_state(m);
    if(!s) return uc_fail(m,ENOMEM,0);
    u64 ctx=IS("strtok")?uc_address(m,&s->thread[m->working].token):A(2);
    if(IS("wcstok")) ctx=uc_address(m,&s->thread[m->working].wide_token);
    u32 step=IS("wcstok_s") || IS("wcstok")?2:1;
    if(!A(1) || !uc_range(m,ctx,8,1)) return uc_fail(m,EINVAL,0);
    u64 p=A(0)?A(0):GET(ctx,8),start=0;
    if(!p) return 0;
    const char *sep=step==1?STR(A(1)):NULL;
    const wchar_t *wsep=step==2?w_wide(m,A(1)):NULL;
    for(;;p+=step){
        u32 ch=(u32)GET(p,step);
        if(!ch) break;
        if(step==1?strchr(sep,(int)ch)!=NULL:wcschr(wsep,(wchar_t)ch)!=NULL){
            if(start){PUT(p,step,0);p+=step;break;}
        }else if(!start) start=p;
    }
    PUT(ctx,8,p);return start;
}

u64 uc_string(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),n=A(2);
    if(IS("__strncnt")){
        u64 count=uc_length(m,a,b,1);
        return count==BAD64?uc_fail(m,EINVAL,0):count;
    }
    if(IS("memmove") || IS("memcpy") || IS("memset") || IS("memcmp")){
        int compare=IS("memcmp"),fill=IS("memset");
        if(!n) return compare?0:a;
        if(!uc_range(m,a,n,!compare) || (!fill && !uc_range(m,b,n,0))) return uc_fail(m,EINVAL,0);
        if(compare) return (u32)memcmp(R(a,n),R(b,n),n);
        if(fill) memset(M(a,n),(int)b,n);
        else memmove(M(a,n),R(b,n),n);
        return a;
    }
    if(IS("strlen") || IS("wcslen") || IS("strcmp")){
        u32 step=IS("wcslen")?2:1;
        u64 len=uc_length(m,a,BAD64,step);
        if(len==BAD64) return uc_fail(m,EINVAL,0);
        if(!IS("strcmp")) return len;
        u64 other=uc_length(m,b,BAD64,1);
        if(other==BAD64) return uc_fail(m,EINVAL,0);
        u64 size=(len<other?len:other)+1;
        return (u32)memcmp(R(a,size),R(b,size),size);
    }
    if(IS("isdigit")) return (u32)isdigit((u8)a);
    if(IS("isgraph")) return (u32)isgraph((u8)a);
    if(IS("iswalnum")) return (u32)iswalnum((wint_t)a);
    if(IS("iswalpha")) return (u32)iswalpha((wint_t)a);
    if(IS("iswdigit")) return (u32)iswdigit((wint_t)a);
    if(IS("iswlower")) return (u32)iswlower((wint_t)a);
    if(IS("iswspace")) return (u32)iswspace((wint_t)a);
    if(IS("iswupper")) return (u32)iswupper((wint_t)a);
    if(IS("iswxdigit")) return (u32)iswxdigit((wint_t)a);
    if(IS("_towupper_l")) return towupper((wint_t)a);
    if(IS("strtok") || IS("strtok_s") || IS("wcstok_s") || IS("wcstok")) return token(m,name);
    if(IS("strnlen") || IS("wcsnlen")) return uc_length(m,a,b,IS("strnlen")?1:2);
    if(IS("_memccpy")){
        u64 count=A(3);
        if(!count) return 0;
        u64 len=0;
        while(len<count){
            u8 ch=(u8)GET(b+len,1);++len;
            if(ch==(u8)n){memmove(M(a,len),R(b,len),len);return a+len;}
        }
        memmove(M(a,len),R(b,len),len);return 0;
    }
    if(IS("_mbsnbcmp") || IS("wcsncmp")){
        u32 step=IS("wcsncmp")?2:1;
        for(u64 i=0;i<n;i++){
            u32 x=(u32)GET(a+i*step,step),y=(u32)GET(b+i*step,step);
            if(!x || x!=y) return x-y;
        }
        return 0;
    }
    if(IS("_mbspbrk")){
        const char *p=STR(a),*q=strpbrk(p,STR(b));
        return q?a+(u64)(q-p):0;
    }
    if(IS("strncat")){
        u64 pos=a+strlen(STR(a)),len=uc_length(m,b,n,1);
        if(len==BAD64) return uc_fail(m,EINVAL,0);
        if(len) memmove(M(pos,len),R(b,len),len);
        PUT(pos+len,1,0);return a;
    }
    if(IS("wcsncpy")){
        if(!n) return a;
        u64 len=uc_length(m,b,n,2);
        if(n>m->capacity/2 || len==BAD64) return uc_fail(m,EINVAL,0);
        u8 *dst=M(a,2*n);
        if(len) memmove(dst,R(b,2*len),2*len);
        memset(dst+2*len,0,2*(n-len));return a;
    }
    if(IS("wcschr") || IS("wcsrchr") || IS("wcsstr")){
        const wchar_t *p=w_wide(m,a);
        const wchar_t *q=IS("wcschr")?wcschr(p,(wchar_t)b):
            IS("wcsrchr")?wcsrchr(p,(wchar_t)b):wcsstr(p,w_wide(m,b));
        return q?a+2ull*(q-p):0;
    }
    if(IS("_wcsdup") || IS("_wcsupr")){
        wchar_t *p=w_wide(m,a);
        size_t len=wcslen(p);
        if(IS("_wcsdup")) return w_copy(m,p,2*(len+1));
        p=(wchar_t *)M(a,2*(len+1));
        for(size_t i=0;i<len;i++) p[i]=towupper(p[i]);
        return a;
    }
    return secure_copy(m,name);
}
