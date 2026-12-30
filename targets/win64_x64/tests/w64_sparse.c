/* No guest PE execution. Exercise the generated dispatch table and IAT packs. */
#include "w64.h"
#include <windows.h>
#include <assert.h>
#include <wchar.h>

static u64 invoke(Machine *m,Service fn,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return fn(m,name);
}
#define API(n,a,b,c,d) invoke(m,w_winapi,n,a,b,c,d)
#define CORE(n,a,b,c,d) invoke(m,w_core,n,a,b,c,d)
#define UI(n,a,b,c,d) invoke(m,w_ui,n,a,b,c,d)
#define GDI(n,a,b,c,d) invoke(m,w_gdi,n,a,b,c,d)
#define W(s) w_copy(m,L##s,sizeof L##s)
#define ARG(j,v) PUT(m->cpu.rsp+8+8*(j),8,v)

static void profile(Machine *m,u64 out)
{
    u32 features[]={2,3,6,8,10,13,14,17,23,36,37,38,39,40};
    for(u32 i=0;i<sizeof features/sizeof *features;i++)
        assert(CORE("IsProcessorFeaturePresent",features[i],0,0,0));
    assert(!CORE("IsProcessorFeaturePresent",41,0,0,0));
    u64 mask=API("VerSetConditionMask",0,VER_MAJORVERSION,VER_GREATER_EQUAL,0);
    mask=API("VerSetConditionMask",mask,VER_MINORVERSION,VER_GREATER_EQUAL,0);
    PUT(out,4,284);PUT(out+4,4,10);
    assert(API("VerifyVersionInfoW",out,3,mask,0));
    PUT(out+8,4,1);assert(!API("VerifyVersionInfoW",out,3,mask,0));
    PUT(out,4,156);PUT(out+4,4,6);
    assert(API("VerifyVersionInfoA",out,3,mask,0));
    ARG(4,out);ARG(5,128);
    assert(CORE("FormatMessageW",FORMAT_MESSAGE_FROM_SYSTEM,0,5,0));
    assert(!wcscmp(w_wide(m,out),L"Access is denied.\r\n"));
    ARG(5,0);
    assert(CORE("FormatMessageA",FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_ALLOCATE_BUFFER,0,2,0));
    assert(strstr(STR(GET(out,8)),"file specified"));
    CORE("LocalFree",GET(out,8),0,0,0);
}

static void files(Machine *m,u64 out)
{
    u64 dst=W("G:\\User\\test.sav"),src=W("G:\\User\\test.tmp");
    ARG(4,CREATE_ALWAYS);
    u64 old=CORE("CreateFileW",dst,GENERIC_WRITE,0,0);
    assert(old!=BAD64 && CORE("CloseHandle",old,0,0,0));
    u64 h=CORE("CreateFileW",src,GENERIC_WRITE|DELETE,0,0);
    assert(h!=BAD64);
    PUT(out,8,17);
    assert(API("SetFileInformationByHandle",h,FileEndOfFileInfo,out,8));
    assert(CORE("GetFileSizeEx",h,out,0,0) && GET(out,8)==17);
    memset(M(out,40),0,40);PUT(out+32,4,FILE_ATTRIBUTE_ARCHIVE);
    assert(API("SetFileInformationByHandle",h,FileBasicInfo,out,40));
    size_t bytes=2*wcslen(w_wide(m,dst));
    memset(M(out,20),0,20);PUT(out+16,4,bytes);memcpy(M(out+20,bytes),R(dst,bytes),bytes);
    assert(!API("SetFileInformationByHandle",h,FileRenameInfo,out,20+bytes));
    PUT(out,1,1);
    assert(API("SetFileInformationByHandle",h,FileRenameInfo,out,20+bytes));
    assert(API("GetFinalPathNameByHandleW",h,out,260,0));
    assert(!wcscmp(w_wide(m,out),L"\\\\?\\G:\\User\\test.sav"));
    assert(GetFileAttributesW(L"saves\\User\\test.tmp")==INVALID_FILE_ATTRIBUTES);
    assert(GetFileAttributesW(L"saves\\User\\test.sav")!=INVALID_FILE_ATTRIBUTES);
    PUT(out,1,1);
    assert(API("SetFileInformationByHandle",h,FileDispositionInfo,out,1));
    assert(CORE("CloseHandle",h,0,0,0));
    assert(GetFileAttributesW(L"saves\\User\\test.sav")==INVALID_FILE_ATTRIBUTES);
}

static u64 user(Machine *m,u64 out,u64 key)
{
    u64 cls=W("WindowClass"),proc=program.base+0x1603;
    memset(M(out,80),0,80);PUT(out,4,80);PUT(out+8,8,proc);PUT(out+64,8,cls);
    assert(GDI("RegisterClassExW",out,0,0,0));
    assert(UI("GetClassInfoExW",0,cls,out,0) && GET(out+8,8)==proc);
    ARG(4,2);ARG(5,3);ARG(6,100);ARG(7,80);
    u64 h=GDI("CreateWindowExW",17,cls,cls,0);
    u64 h2=GDI("CreateWindowExW",0,cls,cls,0);
    assert(h && h2 && h!=h2);
    assert(UI("SetPropW",h,key,proc,0) && UI("SetPropW",h2,key,2,0));
    assert(UI("GetPropW",h,W("name"),0,0)==proc && UI("RemovePropW",h2,key,0,0)==2);
    assert(!UI("GetPropW",h2,key,0,0));
    assert(UI("SetPropW",h,7,123,0) && UI("RemovePropW",h,7,0,0)==123);
    assert(!UI("SetWindowLongPtrW",h,(u32)GWLP_USERDATA,proc+1,0));
    assert(UI("SetWindowLongPtrW",h,(u32)GWLP_WNDPROC,proc+2,0)==proc);
    assert(UI("SetWindowLongW",h,(u32)GWL_EXSTYLE,11,0)==17);
    assert(!UI("SetWindowLongW",h,(u32)GWL_STYLE,WS_VISIBLE,0));
    assert(UI("GetWindowLongPtrW",h,(u32)GWLP_USERDATA,0,0)==proc+1);
    assert(UI("GetWindowLongPtrW",h,(u32)GWLP_WNDPROC,0,0)==proc+2);
    assert(UI("GetWindowLongW",h,(u32)GWL_STYLE,0,0)==WS_VISIBLE);
    assert(UI("GetWindowLongW",h,(u32)GWL_EXSTYLE,0,0)==11);
    assert(UI("ShowWindow",h,SW_MINIMIZE,0,0) && UI("IsIconic",h,0,0,0));
    assert(UI("ShowWindow",h,SW_MAXIMIZE,0,0) && UI("IsZoomed",h,0,0,0));
    ARG(4,640);ARG(5,480);ARG(6,0);
    assert(UI("SetWindowPos",h,0,31,41));
    PUT(out,8,0);assert(GDI("ClientToScreen",h,out,0,0) && GET(out,4)==31 && GET(out+4,4)==41);
    assert(UI("ScreenToClient",h,out,0,0) && !GET(out,8));
    assert(UI("BeginPaint",h,out,0,0) && GET(out+20,4)==640 && GET(out+24,4)==480);
    assert(UI("EndPaint",h,out,0,0) && UI("ValidateRect",h,0,0,0));
    assert(!UI("GetUpdateRect",h,out,0,0));
    assert(UI("SetWindowTextW",h,key,0,0) && UI("GetWindowTextLengthW",h,0,0,0)==4);
    assert(UI("GetWindowTextW",h,out,4,0)==3 && !wcscmp(w_wide(m,out),L"Nam"));
    memset(M(out,256),0,256);ARG(4,2);
    assert(UI("ToUnicode",'A',0,out,out+256)==1 && GET(out+256,2)=='a');
    return h;
}

static void rewind_sparse(Machine *m,u64 out,u64 hwnd,u64 key)
{
    u64 k=w_copy(m,"Name",5),v=w_copy(m,"alpha",6);
    assert(API("SetEnvironmentVariableA",k,v,0,0));
    assert(CORE("GetEnvironmentVariableW",key,out,32,0)==5 && !wcscmp(w_wide(m,out),L"alpha"));
    u64 block=API("GetEnvironmentStringsW",0,0,0,0);
    int found=0;
    for(wchar_t *p=w_wide(m,block);*p;p+=wcslen(p)+1) if(!wcscmp(p,L"Name=alpha")) found++;
    assert(found==1 && API("FreeEnvironmentStringsW",block,0,0,0));
    u64 usage=w_committed(m);
    u64 p=CORE("VirtualAlloc",0,3ull<<30,MEM_RESERVE,PAGE_READWRITE);
    u64 q=p+(2ull<<30);
    assert(p && m->capacity==4ull<<30 && w_committed(m)==usage);
    assert(CORE("VirtualAlloc",p,4096,MEM_COMMIT,4)==p && CORE("VirtualAlloc",q,8192,MEM_COMMIT,4)==q);
    PUT(p,8,777);PUT(q+4092,8,888);
    assert(API("K32GetProcessMemoryInfo",BAD64,out,80,0) && GET(out+72,8)==usage+12288);
    X64Window window;
    assert(!x64_window(&m->cpu,&window));
    u32 len=w_size(m);
    assert(len<7u<<20);
    u8 *snap=malloc(len),*again=malloc(len);assert(snap && again);
    LARGE_INTEGER start,end,hz;
    QueryPerformanceFrequency(&hz);
    w_snapshot(m,snap,0);assert(!m->cpu.trap);
    assert(!w_restore(m,snap,len-1));
    QueryPerformanceCounter(&start);
    for(int j=0;j<10;j++){
        w_snapshot(m,snap,0);assert(w_restore(m,snap,len));
    }
    QueryPerformanceCounter(&end);
    double elapsed=(double)(end.QuadPart-start.QuadPart);
    printf("sparse bytes %u, mean F6 save+restore %.3f ms\n",len,100.0*elapsed/(double)hz.QuadPart);
    for(int i=0;i<5;i++){
        assert(UI("RemovePropW",hwnd,key,0,0));
        assert(API("SetEnvironmentVariableW",key,0,0,0));
        assert(!CORE("GetEnvironmentVariableA",k,out,16,0));
        assert(CORE("VirtualFree",q,8192,MEM_DECOMMIT,0));
        assert(CORE("VirtualAlloc",p+65536,4096,MEM_COMMIT,4));
        PUT(p+65536,8,10);PUT(p,8,9);
        assert(w_restore(m,snap,len));
        assert(GET(p,8)==777 && GET(q+4092,8)==888 && w_size(m)==len);
        w_snapshot(m,again,0);assert(!memcmp(again,snap,len));
        assert(UI("GetPropW",hwnd,key,0,0)==program.base+0x1603);
        assert(CORE("GetEnvironmentVariableA",k,out,16,0)==5 && !strcmp(STR(out),"alpha"));
        assert(CORE("VirtualAlloc",p+65536,4096,MEM_COMMIT,4) && !GET(p+65536,8));
    }
    assert(w_restore(m,snap,len) && w_size(m)==len);
    assert(w_checkpoint(m,again,0));
    assert(CORE("VirtualFree",p,4096,MEM_DECOMMIT,0));
    assert(CORE("VirtualAlloc",p,4096,MEM_COMMIT,4)==p && GET(p,8)==0);
    assert(w_checkpoint(m,again,1));
    PUT(p,8,1);
    assert(w_restore(m,again,len) && GET(p,8)==0);
    assert(CORE("VirtualFree",p,0,MEM_RELEASE,0));
    assert(w_restore(m,snap,len) && GET(q+4092,8)==888);
    free(snap);free(again);
}
static double now(void)
{
    LARGE_INTEGER t,f;
    QueryPerformanceCounter(&t);QueryPerformanceFrequency(&f);
    return 1000.0*(double)t.QuadPart/(double)f.QuadPart;
}

static void watch_test(Machine *m)
{
    const u32 mib=getenv("W64_BENCH")?512:12;
    const u64 size=(u64)mib<<20;
    /* The heap rounds large allocations to size classes. Commit the exact
       remainder here to keep the measured arena at the requested size. */
    u64 a=m->d.brk,bytes=size-(a-ARENA64);
    assert(VirtualAlloc(m->ram+(a-ARENA64),bytes,MEM_COMMIT,PAGE_READWRITE));
    m->committed=m->d.brk=ARENA64+size;
    assert(a && w_committed(m)==size);
    memset(M(a,bytes),0x56,bytes);
    u32 n=w_size(m);
    assert(n==size+offsetof(X64Cpu,context)+sizeof(Device)+(m->capacity>>12)+4096);
    u8 *buf=malloc(n),*points[6];
    assert(buf && w_checkpoint(m,buf,0));
    double full=0,dirty[2]={0};
    u64 va=m->base+0x2080;
    assert(GET(va,8)==m->base+0x1705);
    for(u32 j=0;j<6;j++){
        double start=now();
        w_snapshot(m,buf,0);
        full+=now()-start;
    }
    assert(w_checkpoint(m,buf,0));
    for(u32 j=0;j<6;j++){
        for(u32 k=0;k<4;k++){
            u32 count=(j&1)?512:256;
            for(u32 i=0;i<count;i++){
                u64 page=(i*239ull+83*j+53*k)%((bytes>>12)-1);
                m->ram[(a-ARENA64)+(page<<12)]^=(u8)(1+j+k);
            }
            PUT(va,8,17*j+k);
            m->d.voice[2].cursor=29*j+k;m->cpu.rax=23*j+k;
            double start=now();
            assert(w_size(m)==n && w_checkpoint(m,buf,1));
            dirty[j&1]+=now()-start;
            void *list[2];ULONG_PTR used=2;ULONG gran=0;
            assert(!GetWriteWatch(0,m->ram,size,list,&used,&gran) && !used && gran==4096);
        }
        points[j]=malloc(n);assert(points[j]);
        memcpy(points[j],buf,n);
        assert(!memcmp(buf+n-size,m->ram,size));
    }
    printf("%u MiB full %.3f ms 256 pages %.3f ms 512 pages %.3f ms\n",mib,full/6,dirty[0]/12,dirty[1]/12);
    const int order[]={4,0,5,1,3,2,0};
    for(u32 i=0;i<sizeof order/sizeof *order;i++){
        u32 j=(u32)order[i];
        assert(w_restore(m,points[j],n));
        assert(GET(va,8)==17*j+3 && m->d.voice[2].cursor==29*j+3 && m->cpu.rax==23*j+3);
        assert(!memcmp(points[j]+n-size,m->ram,size));
        assert(w_checkpoint(m,buf,1) && !memcmp(buf,points[j],n));
    }
    for(int j=0;j<6;j++) free(points[j]);
    free(buf);
}

/* Run once to save and again in a fresh process to reload. Exercise both
   guest CRT settings and CreateFileW saves through the play overlay. */
static void persistence(Machine *m,const char *data,int write)
{
    assert(w_save_root(m,data));
    u64 buffer=w_alloc(m,16),settings=W("G:\\User\\config.ini"),save=W("G:\\User\\slot.sav");
    u64 h=w_open(m,settings,write?L"wb":L"rb");
    assert(h);
    if(write) PUT(buffer,4,144);
    assert(CORE(write?"fwrite":"fread",buffer,4,1,h)==1 && GET(buffer,4)==144);
    assert(!CORE("fclose",h,0,0,0));
    ARG(4,write?CREATE_ALWAYS:OPEN_EXISTING);
    h=CORE("CreateFileW",save,write?GENERIC_WRITE:GENERIC_READ,0,0);
    assert(h!=BAD64);
    ARG(4,0);
    if(write) PUT(buffer,4,123456);
    assert(CORE(write?"WriteFile":"ReadFile",h,buffer,4,buffer+8));
    assert(GET(buffer+8,4)==4 && GET(buffer,4)==123456);
    if(!write){
        ARG(4,OPEN_EXISTING);ARG(5,FILE_FLAG_BACKUP_SEMANTICS);
        u64 dir=CORE("CreateFileW",W("G:\\User"),FILE_READ_ATTRIBUTES,0,0);
        assert(dir!=BAD64);
        u32 n=w_size(m);
        u8 *state=malloc(n);
        assert(state && w_checkpoint(m,state,0));
        assert(CORE("CloseHandle",dir,0,0,0) && CORE("CloseHandle",h,0,0,0));
        assert(w_restore(m,state,n) && w_file(m,dir) && ftell(w_file(m,h))==4);
        assert(CORE("CloseHandle",dir,0,0,0));
        free(state);
    }
    assert(CORE("CloseHandle",h,0,0,0));
}

#include "w64_wide.h"

int main(int argc,char **argv)
{
    static Machine vm;
    Machine *m=&vm;
    u8 image[0x3000];
    FILE *f=fopen("image.bin","rb");assert(f && fread(image,1,sizeof image,f)==sizeof image);fclose(f);
    assert(w_load(m,&program,image,program.base));
    assert(w_call(m,program.base+0x1000,0,0,0,0)==42);
    m->cpu.rsp-=256;
    if(argc==3){
        persistence(m,argv[1],!strcmp(argv[2],"write"));
        w_destroy(m);return 0;
    }
    u64 out=w_alloc(m,1024),key=W("Name");
    profile(m,out);files(m,out);
    u64 hwnd=user(m,out,key);
    rewind_sparse(m,out,hwnd,key);
    w_destroy(m);
    WProgram other=program;
    WSection sec[]={{4096,8192,0x60000020},{8192,12288,0xc0000040}};
    other.sections=sec;other.nsec=2;other.arena_mib=768;
    assert(w_load(m,&other,image,program.base+65536));
    watch_test(m);
    w_destroy(m);
    other.space_gib=8;
    assert(w_load(m,&other,image,program.base+65536));
    wide_test(m);
    w_destroy(m);return 0;
}
