/* The Windows guest has 16-bit wchar_t. A BMP character can be split over
   calls. The eight-byte conversion state is either supplied or per thread. */
#include "ucrt.h"
#include <windows.h>

static u64 decode(Machine *m,u64 ptr,u64 cap,u64 state,u64 out);
u64 uc_multibyte(Machine *m,const char *name)
{
    int length=IS("mbrlen"),encode=IS("wcrtomb");
    u64 state=A(length || encode?2:3);
    if(!state){
        UCrt *s=uc_state(m);
        if(!s) return uc_fail(m,ENOMEM,BAD64);
        state=uc_address(m,&s->thread[m->working].mbstate);
    }
    if(!uc_range(m,state,8,1)) return uc_fail(m,EINVAL,BAD64);
    if(encode){
        PUT(state,8,0);
        if(!A(0)) return 1;
        wchar_t ch=(wchar_t)A(1);
        char out[4];
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,&ch,1,out,4,NULL,NULL);
        if(!n) return uc_fail(m,EILSEQ,BAD64);
        if(!uc_range(m,A(0),(u32)n,1)) return uc_fail(m,EINVAL,BAD64);
        memcpy(M(A(0),n),out,(size_t)n);return (u32)n;
    }
    return decode(m,A(!length),A(length?1:2),state,length?0:A(0));
}

static u64 decode(Machine *m,u64 ptr,u64 cap,u64 state,u64 out)
{
    if(!ptr){PUT(state,8,0);return 0;}
    u32 value=(u32)GET(state,4),remaining=(u32)GET(state+4,2),total=(u32)GET(state+6,2);
    if(remaining>2 || total>3 || (remaining && remaining>=total)) goto malformed;
    for(u32 i=0;i<cap;i++){
        if(!uc_range(m,ptr+i,1,0)) return uc_fail(m,EINVAL,BAD64);
        u32 b=(u32)GET(ptr+i,1);
        if(!remaining){
            if(b<128){value=b;total=1;}
            else if(b>=0xc2 && b<0xe0){value=b&31;remaining=1;total=2;}
            else if(b>=0xe0 && b<0xf0){value=b&15;remaining=2;total=3;}
            else goto malformed;
        }else{
            if((b&0xc0)!=0x80) goto malformed;
            value=(value<<6)|(b&63);remaining--;
        }
        if(!remaining){
            if((total==3 && value<2048) || value>65535 || (value>=0xd800 && value<=0xdfff)) goto malformed;
            PUT(state,8,0);
            if(out) PUT(out,2,value);
            return value?i+1:0;
        }
    }
    PUT(state,4,value);PUT(state+4,2,remaining);PUT(state+6,2,total);
    return BAD64-1;
malformed:
    PUT(state,8,0);return uc_fail(m,EILSEQ,BAD64);
}

u64 uc_encoding(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("btowc")) return U(0)<128?U(0):65535;
    if(IS("wctob")) return (u16)a<128?(u16)a:(u32)EOF;
    UCrt *s=uc_state(m);
    if(!s) return uc_fail(m,ENOMEM,BAD64);
    u64 fallback=uc_address(m,&s->thread[m->working].mbstate);
    if(IS("_mbtowc_l")){
        if(!b) return 0;
        if(a && !uc_range(m,a,2,1)) return uc_fail(m,EINVAL,BAD64);
        PUT(fallback,8,0);
        u64 n=decode(m,b,c,fallback,a);
        PUT(fallback,8,0);
        return n==BAD64-1?uc_fail(m,EILSEQ,BAD64):n;
    }
    if(IS("wcrtomb_s")){
        u64 state=A(4)?A(4):fallback;
        if(!uc_range(m,a,4,1)) return uc_error(m,EINVAL);
        PUT(a,4,-1);
        if(!uc_range(m,state,8,1) || (!!b!=!!c)) return uc_error(m,EINVAL);
        PUT(state,8,0);
        if(!b){PUT(a,4,1);return 0;}
        wchar_t ch=(wchar_t)d;
        char bytes[4];
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,&ch,1,bytes,4,NULL,NULL);
        if(!n) return uc_error(m,EILSEQ);
        if(c<(u32)n) return uc_error(m,ERANGE);
        if(!uc_range(m,b,(u32)n,1)) return uc_error(m,EINVAL);
        memcpy(M(b,n),bytes,(size_t)n);PUT(a,4,n);return 0;
    }
    u64 state=d?d:fallback;
    if(!uc_range(m,b,8,a!=0) || !uc_range(m,state,8,1)) return uc_fail(m,EINVAL,BAD64);
    u64 p=GET(b,8),saved=GET(state,8),i=0;
    if(!p) return uc_fail(m,EINVAL,BAD64);
    while(!a || i<c){
        if(a && !uc_range(m,a+i*2,2,1)) return uc_fail(m,EINVAL,BAD64);
        u64 n=decode(m,p,3,state,a?a+i*2:0);
        if(n>=BAD64-1){i=BAD64;break;}
        if(!n){p=0;break;}
        p+=n;i++;
    }
    if(a) PUT(b,8,p);else PUT(state,8,saved);
    return i;
}
