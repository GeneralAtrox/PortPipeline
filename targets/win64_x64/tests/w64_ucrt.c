/* Exercise only synthetic machine code and a private guest save root. */
#include "w64.h"
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <wchar.h>

#define BASE 0x140000000ull
#define HITS (BASE+0x1800)
#define N(x) w_copy(m,x,sizeof(x))
#define W(x) w_copy(m,L##x,sizeof(L##x))
#define ARG(j,v) PUT(m->cpu.rsp+8+8*(j),8,v)
#define CORE(n,a,b,c,d) call(m,w_core,#n,a,b,c,d)
#define CRT(n,a,b,c,d) call(m,w_ucrt,#n,a,b,c,d)
static Machine machine;
static u8 image[0x4000];

static u64 call(Machine *m,Service handler,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return handler(m,name);
}

static X64_PART callback(X64Cpu *c)
{
    Machine *m=c->context;
    u32 id=c->rip==BASE+0x1010?1:2;
    PUT(HITS,4,10*GET(HITS,4)+id);
    c->rax=id==1?0:7;c->rip=xpop(c,8);
}

static X64_PART worker(X64Cpu *c)
{
    Machine *m=c->context;
    u64 key=w_core(m,"_errno");
    assert(key!=m->d.scratch+32 && !GET(key,4));
    PUT(key,4,37);
    PUT(HITS+4,4,c->rcx);
    c->rcx=19;c->rip=IMPORT64;
}

static const WEntry code[]={{BASE+0x1010,callback},{BASE+0x1020,callback},{BASE+0x1030,worker}};
static const WSection sections[]={{0x1000,sizeof image,0xc0000040}};
static const u32 callbacks[]={0};
static const WModule modules[]={{.name="crt.exe",.length=sizeof image,.callbacks=callbacks}};
static const WImport imports[]={{0x1100,"_endthreadex",w_core}};
const WProgram program={
    .base=BASE,.length=sizeof image,.sections=sections,.nsec=1,.modules=modules,.nmod=1,
    .code=code,.ncode=3,.imports=imports,.count=1,.arena_mib=32
};

static void numbers(Machine *m,u64 buf)
{
    double x=-3.25,y=4,z=1;
    memcpy(m->cpu.ymm,&x,8);memcpy(m->cpu.ymm+1,&y,8);memcpy(m->cpu.ymm+2,&z,8);
    CRT(fma,0,0,0,0);assert(w_double(m,0)==-12);
    memcpy(m->cpu.ymm,&x,8);CRT(modf,0,buf,0,0);
    assert(w_double(m,0)==-0.25 && GET(buf,8)==0xc008000000000000ull);
    CRT(ldexp,0,2,0,0);assert(w_double(m,0)==-1);
    CORE(frexp,0,buf,0,0);assert(w_double(m,0)==-0.5 && GET(buf,4)==1);
    x=-0.0;memcpy(m->cpu.ymm,&x,8);assert(CRT(_dsign,0,0,0,0)==0x8000);
    x=INFINITY;memcpy(m->cpu.ymm,&x,8);assert(!CRT(_finite,0,0,0,0));
    x=2.5;memcpy(m->cpu.ymm,&x,8);assert(CRT(lround,0,0,0,0)==3);
    assert(CRT(lrint,0,0,0,0)==2);
    assert(CRT(div,(u32)-13,5,0,0)==0xfffffffdfffffffeull);
    x=0.0;memcpy(m->cpu.ymm,&x,8);
    CORE(sin,0,0,0,0);assert(w_double(m,0)==0.0);
    CORE(cos,0,0,0,0);assert(w_double(m,0)==1.0);
    x=-1.0;memcpy(m->cpu.ymm,&x,8);
    CORE(sqrt,0,0,0,0);assert(isnan(w_double(m,0)) && GET(m->d.scratch+32,4)==EDOM);
    x=9.0;memcpy(m->cpu.ymm,&x,8);
    CORE(sqrt,0,0,0,0);assert(w_double(m,0)==3.0);
    float f=1.25f;memcpy(m->cpu.ymm,&f,4);
    CRT(ceilf,0,0,0,0);memcpy(&f,m->cpu.ymm,4);assert(f==2.0f);
    u64 p=W(" -0x2a!");
    assert((s32)CRT(wcstol,p,buf,0,0)==-42 && GET(buf,8)==p+12);
    p=N("1.25end");CRT(_strtod_l,p,buf,0,0);
    assert(w_double(m,0)==1.25 && GET(buf,8)==p+4);
    assert(CRT(_strtoi64,N("9223372036854775808"),buf,10,0)==INT64_MAX);
    assert(GET(m->d.scratch+32,4)==ERANGE);
    assert(!CRT(_i64tow_s,(u64)INT64_MIN,buf,32,10));
    assert(!wcscmp(w_wide(m,buf),L"-9223372036854775808"));
    assert(CRT(_itoa_s,123,buf,3,10)==ERANGE && !GET(buf,1));
    assert(!CRT(_itoa_s,(u32)-1,buf,9,16) && !strcmp(STR(buf),"ffffffff"));
    assert(!CRT(strcpy_s,buf,8,N("abc"),0));
    assert(!CRT(strcat_s,buf,8,N("def"),0) && !strcmp(STR(buf),"abcdef"));
    assert(CRT(strncpy_s,buf,3,N("abcd"),BAD64)==80 && !strcmp(STR(buf),"ab"));
    assert(!CRT(wcsncpy_s,buf,4,W("xyz!"),3));
    assert(CRT(wcsrchr,buf,'y',0,0)==buf+2);
    assert(CRT(wcsstr,buf,W("yz"),0,0)==buf+2);
    assert(CRT(wcscat_s,buf,4,W("x"),0)==ERANGE && !GET(buf,2));
    assert(!CORE(memcpy,m->d.brk-2,buf,8,0));
    assert(CORE(memcpy,buf,N("abcd"),5,0)==buf);
    assert(CORE(memmove,buf+1,buf,4,0)==buf+1);
    assert(!CORE(memcmp,buf,N("aabcd"),5,0));
    assert(!CORE(calloc,BAD64,2,0,0));
    p=CORE(malloc,8,0,0,0);
    assert(p && CRT(_msize,p,0,0,0)>=8);
    PUT(p,8,123);
    p=CRT(_recalloc,p,4,16,0);
    assert(p && GET(p,8)==123 && GET(p+32,8)==0);
    CORE(free,p,0,0,0);
    assert(CRT(_msize,p,0,0,0)==BAD64);
    p=CORE(_aligned_malloc,31,64,0,0);
    assert(p && !(p&63));PUT(p,8,77);
    p=CRT(_aligned_realloc,p,80,128,0);
    assert(p && !(p&127) && GET(p,8)==77 && CRT(_aligned_msize,p,128,0,0)>=80);
    CORE(_aligned_free,p,0,0,0);
}

static void format(Machine *m,u64 buf)
{
    u64 va=buf+256;
    PUT(va,8,-42);PUT(va+8,8,0x3ff4000000000000ull);PUT(va+16,8,N("ok"));
    ARG(4,0);ARG(5,va);
    assert(CORE(__stdio_common_vsprintf,0,buf,80,N("%lld %.2f %s"))==11);
    assert(!strcmp(STR(buf),"-42 1.25 ok"));
    PUT(va+8,8,W("wide"));
    assert(CRT(__stdio_common_vswprintf,0,buf,80,W("%d %ls"))==8);
    assert(!wcscmp(w_wide(m,buf),L"-42 wide"));
    assert(CRT(__stdio_common_vsprintf_p,0,buf,80,N("%3$s:%1$d"))==6);
    assert(!strcmp(STR(buf),"ok:-42"));
    assert(CRT(__stdio_common_vsprintf_s,0,buf,3,N("%d"))==BAD64 && !GET(buf,1));
    ARG(4,N("%d"));ARG(5,0);ARG(6,va);
    assert(CRT(__stdio_common_vsnprintf_s,0,buf,3,BAD64)==BAD64 && !strcmp(STR(buf),"-4"));
    ARG(4,0);ARG(5,va);
    PUT(va,8,buf+48);PUT(va+8,8,buf+56);PUT(va+16,8,buf+64);
    u64 input=N("-17 1.25 hello extra");
    assert(CORE(__stdio_common_vsscanf,0,input,12,N("%d %lf %3s"))==3);
    assert((s32)GET(buf+48,4)==-17 && GET(buf+56,8)==0x3ff4000000000000ull);
    assert(!strcmp(STR(buf+64),"hel"));
    PUT(va,8,m->d.brk-1);
    assert(CORE(__stdio_common_vsscanf,0,input,3,N("%d"))==BAD64);
    assert(CORE(__stdio_common_vsprintf,0,buf,64,N("%n"))==BAD64);
    ARG(5,BAD64-1);
    assert(CORE(__stdio_common_vsprintf,0,buf,64,N("%d"))==BAD64);
}

static void formatted_stream(Machine *m,u64 buf)
{
    u64 path=W("print.bin"),mode=W("wb+");
    assert(!CRT(_wfopen_s,buf,path,mode,0));
    u64 h=GET(buf,8),va=buf+80;
    PUT(va,8,123);ARG(4,va);
    assert(CRT(__stdio_common_vfprintf_s,0,h,N("%04d 456"),0)==8);
    CORE(rewind,h,0,0,0);
    PUT(va,8,buf+64);
    assert(CORE(__stdio_common_vfscanf,0,h,N("%d"),0)==1 && GET(buf+64,4)==123);
    assert(CORE(__stdio_common_vfscanf,0,h,N("%d"),0)==1 && GET(buf+64,4)==456);
    CORE(rewind,h,0,0,0);
    assert(CRT(_get_stream_buffer_pointers,h,buf,buf+8,buf+16)==0);
    assert(GET(buf,8)==h && GET(buf+8,8)==h+8 && GET(buf+16,8)==h+24);
    assert(!CORE(fclose,h,0,0,0));
    u64 narrow=N("print.bin");
    assert(!CRT(_stat64i32,narrow,buf,0,0));
    assert(CRT(_fullpath,buf,narrow,64,0)==buf && !strcmp(STR(buf),"G:\\print.bin"));
    assert(!CRT(_unlink,narrow,0,0,0));
    h=CRT(_wfsopen,path,mode,0x40,0);
    assert(h);
    PUT(va,8,W("wide"));ARG(4,va);
    assert(CRT(__stdio_common_vfwprintf,0,h,W("%ls"),0)==4);
    CORE(rewind,h,0,0,0);
    assert(CRT(fgetws,buf,16,h,0)==buf && !wcscmp(w_wide(m,buf),L"wide"));
    assert(!CORE(fclose,h,0,0,0));
    assert(!CRT(_unlink,narrow,0,0,0));
}

static u64 streams(Machine *m,u64 buf)
{
    u64 path=N("..\\escape"),mode=N("wb+");
    assert(CRT(fopen_s,buf,path,mode,0)!=0 && !GET(buf,8));
    assert(!CRT(fopen_s,buf,N("state.bin"),mode,0));
    u64 h=GET(buf,8);
    assert(h && CORE(_fileno,h,0,0,0)==3);
    assert(CORE(fwrite,N("abcdef"),2,3,h)==3);
    assert(!CORE(fseek,h,1,SEEK_SET,0));
    assert(CORE(fread,buf,1,3,h)==3 && !memcmp(R(buf,3),"bcd",3));
    CORE(rewind,h,0,0,0);
    assert(CORE(ftell,h,0,0,0)==0);
    assert(CORE(fread,buf,2,1,h)==1 && GET(buf,2)==0x6261);
    assert(CRT(_tell,3,0,0,0)==2 && CRT(_tell,65,0,0,0)==BAD64);
    assert(!CORE(fread,buf,1,1,h+1));
    assert(!CRT(_locking,3,2,2,0));
    assert(CRT(_locking,3,2,2,0)==BAD64);
    assert(!CRT(_locking,3,0,2,0));
    return h;
}

static u64 setup(Machine *m,u64 buf)
{
    assert(GET(CORE(__p___argc,0,0,0,0),4)==2);
    assert(GET(CORE(__p___argv,0,0,0,0),8)==m->d.argv);
    assert(GET(CRT(__p___wargv,0,0,0,0),8)==m->d.wargv);
    u64 key=W("TestVar"),value=W("guest");
    assert(CRT(_get_initial_wide_environment,0,0,0,0));
    u64 initial=CRT(_get_initial_narrow_environment,0,0,0,0);
    assert(initial==GET(CORE(__p__environ,0,0,0,0),8));
    assert(!CRT(_wputenv_s,key,value,0,0));
    assert(!strcmp(STR(CORE(getenv,N("testvar"),0,0,0)),"guest"));
    assert(CORE(GetEnvironmentVariableW,key,buf,32,0)==5);
    assert(initial!=GET(CORE(__p__environ,0,0,0,0),8));
    assert(initial==CRT(_get_initial_narrow_environment,0,0,0,0));
    assert(!CRT(_wgetenv_s,buf,buf+32,32,key) && GET(buf,8)==6);
    assert(!wcscmp(w_wide(m,buf+32),L"guest"));
    u64 loc=CRT(_create_locale,0,N("C"),0,0);
    assert(loc);CRT(_free_locale,loc,0,0,0);
    assert(CORE(setlocale,0,N(".UTF8"),0,0));
    PUT(buf,8,0);assert(!CRT(_gmtime64_s,buf+8,buf,0,0));
    assert(GET(buf+28,4)==70 && !CRT(_mkgmtime64,buf+8,0,0,0));
    PUT(buf,8,BASE+0x1010);PUT(buf+8,8,0);PUT(buf+16,8,BASE+0x1020);
    assert(!CORE(_initterm,buf,buf+24,0,0) && GET(HITS,4)==12);
    assert(CORE(_initterm_e,buf,buf+24,0,0)==7 && GET(HITS,4)==1212);
    PUT(HITS,4,0);
    u64 table=w_alloc(m,24);
    assert(!CORE(_initialize_onexit_table,table,0,0,0));
    assert(!CORE(_register_onexit_function,table,BASE+0x1020,0,0));
    assert(!CORE(_register_onexit_function,table,BASE+0x1010,0,0));
    assert(!CORE(_execute_onexit_table,table,0,0,0) && GET(HITS,4)==12);
    assert(!GET(table,8));PUT(HITS,4,0);
    assert(!CORE(_crt_atexit,BASE+0x1010,0,0,0));
    assert(CORE(_onexit,BASE+0x1020,0,0,0)==BASE+0x1020);
    u64 first=CRT(_beginthread,BASE+0x1030,0,55,0);
    assert(first && first!=BAD64);
    w_schedule(m,32);
    assert(GET(first,4) && GET(HITS+4,4)==55);PUT(HITS+4,4,0);
    ARG(4,4);ARG(5,buf+64);
    u64 h=CORE(_beginthreadex,0,0,BASE+0x1030,123);
    assert(h && GET(buf+64,4)==2 && !GET(h,4));
    assert(CRT(_wsystem,W("blocked"),0,0,0)==BAD64);
    assert(CRT(_wspawnve,0,0,0,0)==BAD64 && CRT(_popen,0,0,0,0)==BAD64);
    assert(CRT(system,N("blocked"),0,0,0)==BAD64);
    assert(GET(CORE(_errno,0,0,0,0),4)==EACCES && GET(CORE(__doserrno,0,0,0,0),4)==5);
    CORE(srand,123,0,0,0);
    return h;
}

int main(void)
{
    Machine *m=&machine;
    assert(w_load(m,&program,image,BASE));
    m->steady=1;m->cpu.rsp-=512;w_args(m,L"crt.exe sample");
    u64 buf=w_alloc(m,512);
    numbers(m,buf);format(m,buf);formatted_stream(m,buf);
    u64 stream=streams(m,buf);
    assert(CORE(fgetc,stream,0,0,0)=='c' && CORE(ungetc,'X',stream,0,0)=='X');
    u64 worker_handle=setup(m,buf);
    u64 sep=N(","),data=N("one,two,three");
    assert(CRT(strtok,data,sep,0,0)==data);
    u64 euro=N("\xe2\x82\xac");
    assert(CRT(mbrtowc,buf,euro,1,0)==BAD64-1);
    u32 size=w_size(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after && w_checkpoint(m,before,0));
    FILE *state=fopen("checkpoint.bin","wb");
    assert(state && fwrite(before,1,size,state)==size && !fclose(state));
    for(int pass=0;pass<2;pass++){
        assert(GET(CORE(_errno,0,0,0,0),4)==EACCES);
        assert(!strcmp(STR(CORE(setlocale,0,0,0,0)),"C.UTF-8"));
        assert(CORE(rand,0,0,0,0)==440);
        assert(CRT(mbrtowc,buf,euro+1,2,0)==2 && GET(buf,2)==0x20ac);
        assert(!strcmp(STR(CRT(strtok,0,sep,0,0)),"two"));
        assert(CORE(fgetc,stream,0,0,0)=='X');
        assert(CORE(fread,buf,1,3,stream)==3 && !memcmp(R(buf,3),"def",3));
        assert(CORE(fgetc,stream,0,0,0)==BAD64 && CORE(feof,stream,0,0,0));
        assert(!CORE(fclose,stream,0,0,0));
        assert(CORE(ResumeThread,worker_handle,0,0,0)==1);
        w_schedule(m,32);
        assert(GET(worker_handle,4) && GET(worker_handle+8,8)==19 && GET(HITS+4,4)==123);
        CORE(_cexit,0,0,0,0);assert(GET(HITS,4)==21);
        CORE(setlocale,0,N("C"),0,0);
        assert(w_restore(m,before,size) && w_size(m)==size && w_checkpoint(m,after,0));
        assert(!memcmp(before,after,size));
    }
    free(before);free(after);w_destroy(m);return 0;
}
