/* Scan at most the supplied input range, even without a terminating NUL.
   Inputs and destinations are validated separately from the guest va_list. */
#include "ucrt.h"
#include <ctype.h>

enum { SCAN_LIMIT=16384 };
static int next_arg(Machine *m,u64 *args,u64 *result)
{
    if(!uc_range(m,*args,8,0)) return 0;
    *result=GET(*args,8);*args+=8;return 1;
}
static int in_set(int ch,const char *p,const char *end)
{
    int negate=*p=='^';
    if(negate) ++p;
    while(p<end){
        int lo=(u8)*p++,hi=lo;
        if(end-p>=2 && *p=='-'){hi=(u8)p[1];p+=2;}
        if(ch>=lo && ch<=hi) return !negate;
    }
    return negate;
}

static u64 parse(Machine *m,char *s,const char *fmt,u64 args,int secure,char **cursor)
{
    u32 done=0;
    while(*fmt){
        if(isspace((u8)*fmt)){fmt++;while(isspace((u8)*s)) s++;*cursor=s;continue;}
        if(*fmt!='%' || fmt[1]=='%'){
            if(*fmt=='%') fmt++;
            if(*s!=*fmt) break;
            s++;fmt++;*cursor=s;continue;
        }
        fmt++;
        int skip=*fmt=='*';
        if(skip) ++fmt;
        u32 width=0;
        while(isdigit((u8)*fmt)){
            width=10*width+(u32)(*fmt++-'0');
            if(width>=SCAN_LIMIT) return uc_fail(m,EINVAL,BAD64);
        }
        int big=0;
        u32 bytes=4;
        if(!strncmp(fmt,"I64",3)){bytes=8;fmt+=3;}
        else if(!strncmp(fmt,"ll",2)){bytes=8;fmt+=2;}
        else if(!strncmp(fmt,"hh",2)){bytes=1;fmt+=2;}
        else if(*fmt=='l' || *fmt=='L'){big=1;fmt++;}
        else if(*fmt=='h'){bytes=2;fmt++;}
        else if(*fmt=='z' || *fmt=='j' || *fmt=='t'){bytes=8;fmt++;}
        char t=*fmt;
        if(!t || !strchr("cs[diouxXpfFeEgGaA",t)) return uc_fail(m,EINVAL,BAD64);
        ++fmt;
        if(t!='c' && t!='[') while(isspace((u8)*s)) s++;
        *cursor=s;
        if(!*s) return done?done:BAD64;
        u64 ptr=0;
        if(!skip && !next_arg(m,&args,&ptr)) return uc_fail(m,EINVAL,BAD64);
        size_t n=strlen(s);
        if(width && n>width) n=width;
        if(t=='c' || t=='s' || t=='['){
            if(t=='c'){
                if(!width) width=1;
                if(n<width) break;
                n=width;
            }else if(t=='s'){
                size_t i=0;while(i<n && !isspace((u8)s[i])) i++;n=i;
            }else{
                const char *first=fmt;
                if(*fmt=='^') fmt++;
                if(*fmt==']') fmt++;
                const char *end=strchr(fmt,']');
                if(!end) return uc_fail(m,EINVAL,BAD64);
                size_t i=0;while(i<n && in_set((u8)s[i],first,end)) i++;
                n=i;fmt=end+1;
            }
            if(!n) break;
            if(!skip){
                u64 units=n+(t!='c'),limit=0,step=big?2:1;
                if(secure && (!next_arg(m,&args,&limit) || units>(u32)limit)) return done;
                if(!uc_range(m,ptr,units*step,1)) return uc_fail(m,EINVAL,BAD64);
                for(size_t i=0;i<n;i++) PUT(ptr+i*step,(u32)step,(u8)s[i]);
                if(t!='c') PUT(ptr+n*step,(u32)step,0);
            }
            s+=n;
        }else{
            char *end,save=s[n];s[n]=0;
            u64 value=0;
            if(strchr("fFeEgGaA",t)){
                double x=strtod(s,&end);bytes=big?8:4;
                if(big) memcpy(&value,&x,8);
                else{float f=(float)x;memcpy(&value,&f,4);}
            }else{
                int radix=t=='i'?0:t=='o'?8:strchr("xXp",t)?16:10;
                if(t=='p') bytes=8;
                value=t=='d' || t=='i'?(u64)strtoll(s,&end,radix):strtoull(s,&end,radix);
            }
            s[n]=save;
            if(end==s) break;
            if(!skip){
                if(!uc_range(m,ptr,bytes,1)) return uc_fail(m,EINVAL,BAD64);
                PUT(ptr,bytes,value);
            }
            s=end;
        }
        *cursor=s;
        if(!skip) ++done;
    }
    return done;
}

u64 uc_scan(Machine *m,const char *name)
{
    int file=IS("__stdio_common_vfscanf");
    u64 fmt=A(file?2:3),src=A(1),args=A(file?4:5);
    char input[SCAN_LIMIT];
    if(uc_length(m,fmt,SCAN_LIMIT,1)>=SCAN_LIMIT) return uc_fail(m,EINVAL,BAD64);
    FILE *f=file?w_file(m,src):NULL;
    s64 start=0;
    if(file){
        if(!f || src<m->d.streams+96 || (start=_ftelli64(f))<0) return uc_fail(m,EBADF,BAD64);
        size_t n=fread(input,1,sizeof input-1,f);
        if(!n) return BAD64;
        input[n]=0;
    }else{
        u64 n=uc_length(m,src,A(2)<SCAN_LIMIT?A(2):SCAN_LIMIT,1);
        if(n>=SCAN_LIMIT || (n && !uc_range(m,src,n,0))) return uc_fail(m,EINVAL,BAD64);
        if(n) memcpy(input,R(src,n),n);
        input[n]=0;
    }
    char *cursor=input;
    u64 result=parse(m,input,STR(fmt),args,!!(A(0)&1),&cursor);
    if(file){
        /* A conversion can consume only a prefix. Replay that prefix to
           preserve CRLF translation rather than adding a byte count. */
        if(_fseeki64(f,start,SEEK_SET)) return uc_fail(m,EIO,BAD64);
        for(const char *p=input;p<cursor;p++) if(fgetc(f)==EOF) return uc_fail(m,EIO,BAD64);
    }
    return result;
}
