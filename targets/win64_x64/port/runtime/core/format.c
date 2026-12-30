/* Parse guest va_list slots individually. Never forward a guest format or pointer as a host va_list. */
#include "w64.h"
#include <ctype.h>

static u64 format(Machine *m,char *out,size_t cap,const char *fmt,u64 args)
{
    size_t pos=0;
    while(*fmt && pos<cap-1){
        if(*fmt!='%'){out[pos++]=*fmt++;continue;}
        ++fmt;
        if(*fmt=='%'){out[pos++]=*fmt++;continue;}
        char spec[64]="%";
        int k=1;
        while(*fmt && strchr("-+ #0.123456789*",*fmt)){
            if(k>40) return BAD64;
            if(*fmt=='*'){
                k+=snprintf(spec+k,sizeof spec-(size_t)k,"%d",(int)GET(args,4));
                args+=8;fmt++;
            } else spec[k++]=*fmt++;
        }
        int wide=!strncmp(fmt,"ll",2)||!strncmp(fmt,"I64",3)||*fmt=='z'||*fmt=='j';
        if(!strncmp(fmt,"I64",3)) fmt+=3;
        else while(*fmt && strchr("hlLztj",*fmt)) ++fmt;
        if(!*fmt) return BAD64;
        char t=*fmt++;
        u64 v=GET(args,8);args+=8;
        int len;
        if(strchr("diuoxX",t)){
            spec[k++]='l';spec[k++]='l';spec[k]=t;
            if(t=='d'||t=='i') len=snprintf(out+pos,cap-pos,spec,wide?(s64)v:(s32)v);
            else len=snprintf(out+pos,cap-pos,spec,wide?v:(u32)v);
        } else {
            spec[k]=t;
            if(t=='s') len=snprintf(out+pos,cap-pos,spec,v?STR(v):"(null)");
            else if(t=='c') len=snprintf(out+pos,cap-pos,spec,(int)v);
            else if(t=='p') len=snprintf(out+pos,cap-pos,"%016llX",v);
            else if(strchr("fFeEgGaA",t)){
                double d;memcpy(&d,&v,8);len=snprintf(out+pos,cap-pos,spec,d);
            } else return BAD64;
        }
        if(len<0 || (size_t)len>=cap-pos) return BAD64;
        pos+=(size_t)len;
    }
    out[pos]=0;
    return pos;
}

static u64 scan(Machine *m,const char *s,const char *fmt,u64 args)
{
    unsigned count=0;
    while(*fmt){
        if(isspace((u8)*fmt)){while(isspace((u8)*s)) ++s;fmt++;continue;}
        if(*fmt!='%'){if(*s++!=*fmt++) break;continue;}
        ++fmt;
        int skip=*fmt=='*';
        if(skip) fmt++;
        unsigned width=0;
        while(isdigit((u8)*fmt)) width=width*10u+(unsigned)(*fmt++-'0');
        int wide=*fmt=='l';
        if(wide) fmt++;
        char t=*fmt;
        if(!t) break;
        fmt++;
        if(t!='c') while(isspace((u8)*s)) ++s;
        if(!*s) break;
        u64 a=skip?0:GET(args,8);
        if(t=='s' || t=='c' || t=='['){
            size_t n=t=='c'?1:strcspn(s," \t\n\r");
            if(t=='['){
                const char *end=strchr(fmt,']');
                if(!end || end-fmt>=80) break;
                char set[80]={0};memcpy(set,fmt,(size_t)(end-fmt));fmt=end+1;
                n=set[0]=='^'?strcspn(s,set+1):strspn(s,set);
            }
            if(width && n>width) n=width;
            if(!n) break;
            if(!skip){memcpy(M(a,n),s,n);if(t!='c') PUT(a+n,1,0);}
            s+=n;
        } else {
            char *end;
            if(strchr("feg",t)){
                double d=strtod(s,&end);float v=(float)d;
                if(!skip){if(wide) memcpy(M(a,8),&d,8);else memcpy(M(a,4),&v,4);}
            } else {
                long v=strtol(s,&end,t=='x'?16:t=='i'?0:10);
                if(!skip) PUT(a,4,v);
            }
            if(end==s) break;
            s=end;
        }
        if(!skip){++count;args+=8;}
    }
    return count;
}

u64 w_stdio(Machine *m,const char *name)
{
    int file=IS("__stdio_common_vfprintf")||IS("__stdio_common_vfscanf");
    FILE *f=file?w_file(m,A(1)):NULL;
    if(file && !f) return BAD64;
    const char *fmt=STR(A(file?2:3));
    u64 args=A(file?4:5);
    char out[16384]={0};
    if(IS("__stdio_common_vsscanf")) return scan(m,STR(A(1)),fmt,args);
    if(IS("__stdio_common_vfscanf")) return fgets(out,sizeof out,f)?scan(m,out,fmt,args):BAD64;
    u64 len=format(m,out,sizeof out,fmt,args);
    if(len==BAD64) return BAD64;
    if(file) return fwrite(out,1,len,f);
    if(A(1) && A(2)){
        u64 n=len<A(2)?len:A(2)-1;
        memcpy(M(A(1),n+1),out,n);PUT(A(1)+n,1,0);
    }
    return len;
}

u64 w_legacy(Machine *m,const char *name)
{
    int bounded=IS("_snprintf") || IS("_vsnprintf");
    int file=IS("printf") || IS("fprintf") || IS("vfprintf");
    u32 pos=bounded?2:IS("printf")?0:1;
    u64 a=A(0),cap=bounded?A(1):16384;
    const char *fmt=STR(A(pos));
    u64 args=m->cpu.rsp+8ull*(pos+2);
    if(IS("_vsnprintf") || IS("vfprintf")) args=A(pos+1);
    else for(u32 j=pos+1;j<4;j++) PUT(m->cpu.rsp+8ull*(j+1),8,A(j));
    if(IS("sscanf")) return scan(m,STR(a),fmt,args);
    char out[16384]={0};
    u64 count=format(m,out,sizeof out,fmt,args);
    if(count==BAD64) return BAD64;
    if(file){
        FILE *f=IS("printf")?stdout:w_file(m,a);
        return f?fwrite(out,1,count,f):BAD64;
    }
    if(cap){
        u64 n=count<cap?count:cap-1;
        memcpy(M(a,n+1),out,n);PUT(a+n,1,0);
    }
    return count<cap?count:BAD64;
}
