/* Offline address records. Literals, wildcards and localhost resolve inside
   the guest; every other name fails. Nothing here reaches the host network. */
#include "w64.h"

enum { V4=2,V6=23,PASSIVE=1,NO_NAME=11001,NO_FAMILY=10047 };

static int parse4(const char *s,u8 *out)
{
    unsigned v[4];
    char extra;
    if(sscanf(s,"%3u.%3u.%3u.%3u%c",v,v+1,v+2,v+3,&extra)!=4) return 0;
    for(int i=0;i<4;i++){if(v[i]>255) return 0;out[i]=(u8)v[i];}
    return 1;
}
static int parse6(const char *s,u8 *out)
{
    u16 word[8]={0};
    int n=0,gap=-1;
    if(s[0]==':' && s[1]==':'){gap=0;s+=2;}
    while(*s && *s!='%'){
        char *end;
        if(n==8 || !strchr("0123456789abcdefABCDEF",*s)) return 0;
        unsigned long v=strtoul(s,&end,16);
        if(v>65535 || end-s>4) return 0;
        word[n++]=(u16)v;
        s=end;
        if(*s!=':') continue;
        if(s[1]==':'){if(gap>=0) return 0;gap=n;s+=2;}
        else if(!*++s) return 0;
    }
    if(*s || (gap<0 && n!=8) || (gap>=0 && n==8)) return 0;
    memset(out,0,16);
    for(int i=0;i<n;i++){
        int at=gap>=0 && i>=gap?8-n+i:i;
        out[2*at]=(u8)(word[i]>>8);out[2*at+1]=(u8)word[i];
    }
    return 1;
}
/* One 48-byte ADDRINFOA followed by its socket address. */
static u64 record(Machine *m,u32 family,const u8 *addr,u32 port,const u32 *hint,u64 next)
{
    u32 size=family==V4?16:28;
    u64 a=w_alloc(m,48+32);
    if(!a) return next;
    PUT(a+4,4,family);PUT(a+8,4,hint[2]);PUT(a+12,4,hint[3]);
    PUT(a+16,8,size);PUT(a+32,8,a+48);PUT(a+40,8,next);
    PUT(a+48,2,family);PUT(a+50,2,_byteswap_ushort((u16)port));
    memcpy(M(a+48+(family==V4?4:8),family==V4?4:16),addr,family==V4?4:16);
    return a;
}

u64 w_address(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),out=A(3);
    if(IS("inet_addr")){
        u32 addr=0;
        return a && parse4(STR(a),(u8 *)&addr)?addr:UINT_MAX;
    }
    if(IS("freeaddrinfo")){
        while(a){u64 next=GET(a+40,8);w_free(m,a);a=next;}
        return 0;
    }
    if(!out) return 10022;
    PUT(out,8,0);
    u32 hint[4]={0};
    if(c) memcpy(hint,R(c,16),16);
    char *end=NULL;
    unsigned long port=b?strtoul(STR(b),&end,10):0;
    if((!a && !b) || (end && *end) || port>65535) return NO_NAME;
    u8 four[4]={0},six[16]={0};
    int has4=1,has6=1;
    const char *node=a?STR(a):"localhost";
    if(!a && (hint[0]&PASSIVE)) node="";
    if(!_stricmp(node,"localhost")){four[0]=127;four[3]=1;six[15]=1;}
    else if(*node){has4=parse4(node,four);has6=!has4 && parse6(node,six);}
    if(!has4 && !has6) return NO_NAME;
    if(hint[1] && hint[1]!=V4 && hint[1]!=V6) return NO_FAMILY;
    u64 list=0;
    if(has4 && hint[1]!=V6) list=record(m,V4,four,(u32)port,hint,list);
    if(has6 && hint[1]!=V4) list=record(m,V6,six,(u32)port,hint,list);
    if(!list) return NO_NAME;
    PUT(out,8,list);return 0;
}
