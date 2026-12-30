/* Win64 va_list points to eight-byte slots. Only rebuilt numeric formats
   with one precisely typed scalar reach snprintf. Strings are copied here. */
#include "ucrt.h"
#include <windows.h>
#include <ctype.h>

enum { LIMIT=16384 };
typedef struct Print {
    u64 args;
    u32 slot,step,used;
    int positional;
    wchar_t out[LIMIT];
} Print;

static int number(const char **text)
{
    int n=0;
    while(isdigit((u8)**text)){
        n=n*10+*(*text)++-'0';
        if(n>=LIMIT) return -1;
    }
    return n;
}
static int position(const char **text)
{
    const char *p=*text;
    int n=number(&p);
    if(*p!='$') return 0;
    *text=p+1;return n>0?n:-1;
}
static int argument(Machine *m,Print *p,int index,u64 *value)
{
    if(index<0 || (index && !p->positional)) return 0;
    u32 slot=index?(u32)index-1:p->slot++;
    u64 offset=8ull*slot;
    if(offset>BAD64-p->args || !uc_range(m,p->args+offset,8,0)) return 0;
    *value=GET(p->args+offset,8);return 1;
}
static int field(Machine *m,Print *p,const char **fmt,int *value)
{
    if(**fmt!='*'){*value=number(fmt);return *value>=0;}
    ++*fmt;
    u64 v;
    if(!argument(m,p,position(fmt),&v)) return 0;
    *value=(int)v;return *value>-LIMIT && *value<LIMIT;
}

static int text_arg(Machine *m,Print *p,u64 value,int src,int precision,int width,int left,int ch)
{
    wchar_t data[LIMIT];
    int n=0;
    if(ch){data[0]=(wchar_t)(src==2?(u16)value:(u8)value);n=1;}
    else if(!value){wcscpy(data,L"(null)");n=6;}
    else{
        u64 len=uc_length(m,value,precision<0?LIMIT:(u32)precision,(u32)src);
        if(len>=LIMIT) return 0;
        if(len && !uc_range(m,value,len*(u32)src,0)) return 0;
        if(src==2 && p->step==1 && len){
            char bytes[LIMIT];
            n=WideCharToMultiByte(CP_UTF8,0,(wchar_t *)R(value,len*2),(int)len,bytes,LIMIT,NULL,NULL);
            if(!n) return 0;
            for(int i=0;i<n;i++) data[i]=(u8)bytes[i];
        }else if(src==1 && p->step==2 && len){
            n=MultiByteToWideChar(CP_UTF8,0,(char *)R(value,len),(int)len,data,LIMIT);
            if(!n) return 0;
        }else{
            n=(int)len;
            for(int i=0;i<n;i++) data[i]=(wchar_t)GET(value+(u32)(i*src),(u32)src);
        }
    }
    if(!ch && precision>=0 && precision<n) n=precision;
    int pad=width>n?width-n:0;
    if(p->used+(u32)(n+pad)>=LIMIT) return 0;
    if(!left) for(int i=0;i<pad;i++) p->out[p->used++]=' ';
    memcpy(p->out+p->used,data,2ull*n);p->used+=(u32)n;
    if(left) for(int i=0;i<pad;i++) p->out[p->used++]=' ';
    return 1;
}

static int conversion(Machine *m,Print *p,const char **format)
{
    const char *f=*format;
    int idx=position(&f),width=0,prec=-1;
    char spec[48]="%",part[LIMIT];
    size_t k=1;
    while(*f && strchr("-+ #0",*f)){
        if(k>=9) return 0;
        spec[k++]=*f++;
    }
    if(!field(m,p,&f,&width)) return 0;
    if(width<0){spec[k++]='-';width=-width;}
    if(*f=='.'){f++;if(!field(m,p,&f,&prec)) return 0;}
    if(width) k+=(size_t)snprintf(spec+k,sizeof spec-k,"%d",width);
    if(prec>=0) k+=(size_t)snprintf(spec+k,sizeof spec-k,".%d",prec);
    int size=4,src=0;
    if(!strncmp(f,"I64",3)){size=8;f+=3;}
    else if(!strncmp(f,"I32",3)) f+=3;
    else if(!strncmp(f,"ll",2)){size=8;f+=2;}
    else if(!strncmp(f,"hh",2)){size=1;f+=2;}
    else if(*f && strchr("ztjI",*f)){size=8;f++;}
    else if(*f=='l' || *f=='w'){src=2;f++;}
    else if(*f=='h'){size=2;src=1;f++;}
    else if(*f=='L') f++;
    char t=*f;
    if(!t || !strchr("diuoxXfFeEgGaAspcSC",t)) return 0;
    *format=f+1;
    u64 v;
    if(!argument(m,p,idx,&v)) return 0;
    if(strchr("sScC",t)){
        if(!src) src=(t=='S' || t=='C')?3-(int)p->step:(int)p->step;
        return text_arg(m,p,v,src,prec,width,strchr(spec,'-')!=NULL,t=='c' || t=='C');
    }
    int len;
    if(t=='p') len=snprintf(part,sizeof part,"%016llX",v);
    else if(strchr("diuoxX",t)){
        spec[k++]='l';spec[k++]='l';spec[k]=t;
        if(t=='d' || t=='i'){
            s64 x=size==1?(s8)v:size==2?(s16)v:size==4?(s32)v:(s64)v;
            len=snprintf(part,sizeof part,spec,x);
        }else{
            u64 x=size==1?(u8)v:size==2?(u16)v:size==4?(u32)v:v;
            len=snprintf(part,sizeof part,spec,x);
        }
    }else{
        double x;memcpy(&x,&v,8);spec[k]=t;
        len=snprintf(part,sizeof part,spec,x);
    }
    if(len<0 || p->used+(u32)len>=LIMIT) return 0;
    for(int j=0;j<len;j++) p->out[p->used++]=(u8)part[j];
    return 1;
}

static int render(Machine *m,Print *p,u64 format)
{
    u64 len=uc_length(m,format,LIMIT,p->step);
    if(len>=LIMIT) return 0;
    for(u32 i=0;i<len;){
        u16 ch=(u16)GET(format+i*p->step,p->step);i++;
        if(ch=='%'){
            if(i>=len) return 0;
            if(GET(format+i*p->step,p->step)=='%') i++;
            else{
                char spec[80]={0};
                for(u32 j=0;j<sizeof spec-1 && i+j<len;j++){
                    u32 v=(u32)GET(format+(i+j)*p->step,p->step);
                    if(v>127) break;
                    spec[j]=(char)v;
                }
                const char *f=spec;
                if(!conversion(m,p,&f)) return 0;
                i+=(u32)(f-spec);continue;
            }
        }
        if(p->used>=LIMIT-1) return 0;
        p->out[p->used++]=ch;
    }
    return 1;
}

u64 uc_format(Machine *m,const char *name)
{
    if(strstr(name,"scanf")) return uc_scan(m,name);
    int file=strstr(name,"_vf")!=NULL,counted=strstr(name,"_vsn")!=NULL;
    int safe=strstr(name,"printf_s")!=NULL;
    u32 index=file?2:counted?4:3;
    u64 dst=A(1),cap=file?0:A(2),count=counted?A(3):BAD64;
    Print p={0};
    p.step=strstr(name,"wprintf")?2:1;p.args=A(index+2);
    p.positional=IS("__stdio_common_vsprintf_p");
    if(!file && safe && (!dst || !cap)) return uc_fail(m,EINVAL,BAD64);
    if(!render(m,&p,A(index))){
        if(!file && cap && uc_range(m,dst,p.step,1)) PUT(dst,p.step,0);
        return uc_fail(m,EINVAL,BAD64);
    }
    if(file){
        FILE *f=w_file(m,dst);
        if(!f || f==m->files[0]) return uc_fail(m,EBADF,BAD64);
        for(u32 j=0;j<p.used;j++){
            if(p.step==2?fputwc(p.out[j],f)==WEOF:fputc((u8)p.out[j],f)==EOF)
                return uc_fail(m,EIO,BAD64);
        }
        return p.used;
    }
    if(!dst && !cap) return p.used;
    if(!dst || !cap) return uc_fail(m,EINVAL,BAD64);
    u64 n=p.used;
    if(n>count) n=count;
    if(n>=cap){
        if(safe && (!counted || count!=BAD64)){
            if(uc_range(m,dst,p.step,1)) PUT(dst,p.step,0);
            return uc_fail(m,ERANGE,BAD64);
        }
        n=cap-1;
    }
    if(!uc_range(m,dst,(n+1)*p.step,1)) return uc_fail(m,EINVAL,BAD64);
    for(u32 j=0;j<n;j++) PUT(dst+j*p.step,p.step,p.out[j]);
    PUT(dst+n*p.step,p.step,0);
    if(n<p.used && (safe || !(A(0)&2))) return BAD64;
    return p.used;
}
