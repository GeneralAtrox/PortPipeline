/* Fixed Windows 10 workstation profile and process-local UTF-16 environment.
   Guest strings, including the environment block, are owned by the arena. */
#include "space.h"
#include <windows.h>

static u64 fail(Machine *m,u32 error){PUT(m->d.scratch+48,4,error);return 0;}

const wchar_t *w_env_block(Machine *m)
{
    static const wchar_t defaults[]=L"APPDATA=G:\\User\\AppData\\Roaming\0LOCALAPPDATA=G:\\User\\AppData\\Local\0USERPROFILE=G:\\User\0";
    Device *v=&m->d;
    return v->env?w_wide(m,v->env):defaults;
}
static u64 environment(Machine *m,const char *name)
{
    Device *v=&m->d;
    const wchar_t *block=w_env_block(m);
    size_t chars=1;
    for(const wchar_t *p=block;*p;p+=wcslen(p)+1) chars+=wcslen(p)+1;
    if(IS("GetEnvironmentStringsW")) return w_copy(m,block,chars==1?4:2*chars);
    int wide=name[strlen(name)-1]=='W',set=name[0]=='S';
    u64 a=A(0),b=A(1);
    if(!a) return fail(m,87);
    wchar_t key[32768],value[32768];
    if(!wide && !MultiByteToWideChar(1252,0,STR(a),-1,key,32768)) return fail(m,87);
    const wchar_t *k=wide?w_wide(m,a):key;
    size_t n=wcslen(k);
    if(!n || n>32766 || wcschr(k,'=')) return fail(m,87);
    const wchar_t *p=block;
    size_t old=0;
    for(;*p;p+=wcslen(p)+1){
        size_t len=wcscspn(p,L"=");
        int cmp=_wcsnicmp(p,k,len<n?len:n);
        if(!cmp && len==n){old=wcslen(p)+1;break;}
        if(cmp>0 || (!cmp && len>n)) break;
    }
    if(set){
        if(!old && !b) return fail(m,ERROR_ENVVAR_NOT_FOUND);
        if(b && !wide && !MultiByteToWideChar(1252,0,STR(b),-1,value,32768)) return fail(m,87);
        const wchar_t *val=!b?L"":wide?w_wide(m,b):value;
        size_t add=b?n+wcslen(val)+2:0,before=(size_t)(p-block);
        if(add>32767) return fail(m,87);
        size_t len=chars+add-old;
        u64 next=w_alloc(m,2*(len+1));
        if(!next) return fail(m,8);
        wchar_t *dst=(wchar_t *)M(next,2*(len+1));
        memcpy(dst,block,2*before);
        if(b){
            memcpy(dst+before,k,2*n);dst[before+n]='=';
            wcscpy(dst+before+n+1,val);
        }
        memcpy(dst+before+add,p+old,2*(chars-before-old));
        w_free(m,v->env);v->env=next;
#ifdef W64_UCRT
        uc_env_changed(m);
#endif
        return 1;
    }
    if(!old) return fail(m,ERROR_ENVVAR_NOT_FOUND);
    p+=n+1;
    u32 need=wide?(u32)wcslen(p)+1:(u32)WideCharToMultiByte(1252,0,p,-1,NULL,0,NULL,NULL);
    if(!b || U(2)<need) return need;
    if(wide) memcpy(M(b,2ull*need),p,2ull*need);
    else WideCharToMultiByte(1252,0,p,-1,(char *)M(b,need),(int)need,NULL,NULL);
    if(need==1) PUT(v->scratch+48,4,0);
    return need-1;
}

static int compare(u32 x,u32 y,u32 op)
{
    switch(op){
    case VER_EQUAL:return x==y;
    case VER_GREATER:return x>y;
    case VER_GREATER_EQUAL:return x>=y;
    case VER_LESS:return x<y;
    case VER_LESS_EQUAL:return x<=y;
    default:return 0;
    }
}
static u64 version(Machine *m,const char *name)
{
    u64 a=A(0),mask=A(2);
    u32 types=U(1);
    if(IS("VerSetConditionMask")){
        for(u32 i=0;i<8;i++) if(types&(1u<<i)) a|=(mask&7)<<(3*i);
        return a;
    }
    int wide=name[strlen(name)-1]=='W';
    u32 extra=wide?276:148;
    if(!a || GET(a,4)<extra) return fail(m,87);
    if(name[0]=='G'){
        int extended=GET(a,4)>=extra+8;
        memset(M(a+4,extra-4+(extended?8:0)),0,extra-4+(extended?8:0));
        PUT(a+4,4,10);PUT(a+12,4,19045);PUT(a+16,4,VER_PLATFORM_WIN32_NT);
        if(extended) PUT(a+extra+6,1,VER_NT_WORKSTATION);
        return 1;
    }
    if(GET(a,4)<extra+8 || !types || (types&~255u)) return fail(m,87);
    const u32 offsets[]={8,4,12,16,extra+2,extra,extra+4,extra+6};
    const u32 profile[]={0,10,19045,2,0,0,VER_SUITE_SINGLEUSERTS,VER_NT_WORKSTATION};
    const u32 order[]={1,0,5,4,2,3,6,7};
    int resolved=0;
    for(u32 j=0;j<8;j++){
        u32 i=order[j],op=(u32)(mask>>(3*i))&7;
        if(!(types&(1u<<i)) || (j<4 && resolved)) continue;
        u32 x=profile[i],y=(u32)GET(a+offsets[i],i<4?4:i==7?1:2);
        if(!op || (i==6?op<6:op>5)) return fail(m,87);
        if(j<4){
            if(x==y){
                u32 later=0;
                for(u32 k=j+1;k<4;k++) later|=1u<<order[k];
                if(types&later) continue;
            }
            resolved=1;
        }
        if(!(i==6?(op==VER_AND?(x&y)==y:!!(x&y)):compare(x,y,op))) return fail(m,ERROR_OLD_WIN_VERSION);
    }
    return 1;
}

static u64 message(Machine *m,const char *name)
{
    if(!(U(0)&FORMAT_MESSAGE_FROM_SYSTEM) || !A(4)) return fail(m,87);
    const char *s;
    switch(U(2)){
    case 0:s="The operation completed successfully.";break;
    case 2:s="The system cannot find the file specified.";break;
    case 3:s="The system cannot find the path specified.";break;
    case 5:s="Access is denied.";break;
    case 6:s="The handle is invalid.";break;
    case 8:s="Not enough memory resources are available to process this command.";break;
    case 32:s="The process cannot access the file because it is being used by another process.";break;
    case 87:s="The parameter is incorrect.";break;
    case 122:s="The data area passed to a system call is too small.";break;
    case 183:s="Cannot create a file when that file already exists.";break;
    default:return fail(m,ERROR_MR_MID_NOT_FOUND);
    }
    char text[160];
    strcpy(text,s);
    if(!(U(0)&255)) strcat(text,"\r\n");
    u32 n=(u32)strlen(text)+1,cap=U(5);
    u64 out=A(4),unit=IS("FormatMessageW")?2:1;
    if(U(0)&FORMAT_MESSAGE_ALLOCATE_BUFFER){
        u64 ptr=w_alloc(m,unit*(cap>n?cap:n));
        if(!ptr) return fail(m,8);
        PUT(out,8,ptr);out=ptr;
    }else if(cap<n) return fail(m,122);
    if(unit==1) memcpy(M(out,n),text,n);
    else for(u32 i=0;i<n;i++) PUT(out+2*i,2,(u8)text[i]);
    return n-1;
}

u64 w_startup(Machine *m,const char *name)
{
    if(IS("IsProcessorFeaturePresent")){
        /* Deterministic guest CPUID, independent of physical host features. */
        switch(U(0)){
        case PF_COMPARE_EXCHANGE_DOUBLE:case PF_MMX_INSTRUCTIONS_AVAILABLE:
        case PF_XMMI_INSTRUCTIONS_AVAILABLE:case PF_XMMI64_INSTRUCTIONS_AVAILABLE:
        case PF_RDTSC_INSTRUCTION_AVAILABLE:case PF_SSE3_INSTRUCTIONS_AVAILABLE:
        case PF_COMPARE_EXCHANGE128:case PF_XSAVE_ENABLED:case PF_FASTFAIL_AVAILABLE:
        case PF_SSSE3_INSTRUCTIONS_AVAILABLE:case PF_SSE4_1_INSTRUCTIONS_AVAILABLE:
        case PF_SSE4_2_INSTRUCTIONS_AVAILABLE:case PF_AVX_INSTRUCTIONS_AVAILABLE:
        case PF_AVX2_INSTRUCTIONS_AVAILABLE:return 1;
        default:return 0;
        }
    }
    if(IS("K32GetProcessMemoryInfo")){
        u64 out=A(1),used=w_committed(m)+w_space_committed(m);
        if(A(0)!=BAD64) return fail(m,6);
        if(!out || U(2)<72) return fail(m,122);
        u32 n=U(2)>=80?80:72;
        if(m->d.peak_commit<used) m->d.peak_commit=used;
        memset(M(out,n),0,n);PUT(out,4,n);
        PUT(out+8,8,m->d.peak_commit);PUT(out+16,8,used);
        PUT(out+56,8,used);PUT(out+64,8,m->d.peak_commit);
        if(n==80) PUT(out+72,8,used);
        return 1;
    }
    if(strstr(name,"Environment")) return environment(m,name);
    if(strstr(name,"FormatMessage")) return message(m,name);
    return version(m,name);
}
