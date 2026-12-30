/* Guest-only module records. Do not open PDBs, search the host device
   tree, or pass a guest search path to a symbol server. */
#include "extensions.h"
#include <windows.h>
#include <dbghelp.h>
typedef struct Symbols {
    u64 process;
    u32 options,loaded,sets;
    wchar_t path[260];
} Symbols;
static u64 devices(Machine *m,Symbols *s,const char *name)
{
    u64 a=A(0);
    if(IS("CM_Get_Device_IDW")) return 13; /* CR_NO_SUCH_DEVNODE */
    if(IS("SetupGetInfDriverStoreLocationW")){
        if(A(5)) PUT(A(5),4,0);
        return failed(m,2);
    }
    if(IS("SetupDiGetClassDevsExW")){
        if(A(5) || A(6)){failed(m,87);return BAD64;}
        if(!A(4)){
            for(u32 j=0;j<32;j++) if(!(s->sets&(1u<<j))){
                s->sets|=1u<<j;return 0x57500000+j;
            }
            failed(m,8);return BAD64;
        }
        a=A(4);
    }
    u32 bit=1u<<(a&31);
    int valid=a-0x57500000<32 && (s->sets&bit);
    if(IS("SetupDiOpenDevRegKey") || IS("SetupDiGetClassDevsExW")){
        if(valid && IS("SetupDiGetClassDevsExW")) return a;
        failed(m,valid?2:6);return BAD64;
    }
    if(!valid) return failed(m,6);
    if(IS("SetupDiDestroyDeviceInfoList")){s->sets&=~bit;return 1;}
    if(A(6)) PUT(A(6),4,0);
    return failed(m,ERROR_NOT_FOUND);
}
static u64 info(Machine *m,const WModule *p,int wide)
{
    u64 c=A(2),base=m->base+p->offset;
    u32 n=wide?sizeof(IMAGEHLP_MODULEW64):sizeof(IMAGEHLP_MODULE64);
    if(!c || GET(c,4)<n) return failed(m,87);
    memset(M(c,n),0,n);PUT(c,4,n);PUT(c+8,8,base);PUT(c+16,4,p->length);
    if(wide){
        IMAGEHLP_MODULEW64 *v=(IMAGEHLP_MODULEW64 *)M(c,n);
        for(u32 j=0;p->name[j] && j<255;j++){
            v->ImageName[j]=v->LoadedImageName[j]=(u8)p->name[j];
            if(j<31) v->ModuleName[j]=(u8)p->name[j];
        }
    }else{
        IMAGEHLP_MODULE64 *v=(IMAGEHLP_MODULE64 *)M(c,n);
        strncpy_s(v->ImageName,sizeof v->ImageName,p->name,_TRUNCATE);
        strncpy_s(v->LoadedImageName,sizeof v->LoadedImageName,p->name,_TRUNCATE);
        strncpy_s(v->ModuleName,sizeof v->ModuleName,p->name,_TRUNCATE);
    }
    return 1;
}
u64 w_debug_info(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("ImageNtHeader")){
        const WModule *mod=w_image(m,a);
        if(!mod || a!=m->base+mod->offset || mod->length<64 || GET(a,2)!=0x5a4d) return 0;
        u64 off=GET(a+60,4);
        return off+24<=mod->length && GET(a+off,4)==0x4550?a+off:0;
    }
    Symbols *s=extension(m,X_DEBUG,sizeof *s);
    if(!s) return failed(m,8);
    if(strncmp(name,"Sym",3)) return devices(m,s,name);
    if(IS("SymSetOptions")) s->options=U(0);
    if(IS("SymGetOptions") || IS("SymSetOptions")) return s->options;
    if(IS("SymInitializeW") || IS("SymInitialize")){
        if(!a || s->process) return failed(m,87);
        s->process=a;s->loaded=U(2)?UINT32_MAX:0;
        if(IS("SymInitialize")) return 1;
    }
    if(!a || a!=s->process) return failed(m,6);
    if(IS("SymCleanup")){s->process=0;s->loaded=0;return 1;}
    if(IS("SymInitializeW") || IS("SymSetSearchPathW")){
        wcsncpy_s(s->path,260,b?w_wide(m,b):L"",_TRUNCATE);return 1;
    }
    if(IS("SymAddrIncludeInlineTrace")) return 0;
    if(IS("SymQueryInlineTrace") || IS("SymFromInlineContext") ||
       IS("SymGetLineFromInlineContext") || IS("SymGetSymFromAddr64")) return failed(m,487);
    int load=IS("SymLoadModuleExW");
    u64 addr=load?A(4):b;
    const WModule *p=w_image(m,addr);
    if(!p || p-m->p->modules>=32) return failed(m,126);
    u32 bit=1u<<(p-m->p->modules);
    u64 base=m->base+p->offset;
    if(load){
        if(addr!=base) return failed(m,487);
        if(s->loaded&bit) return failed(m,0);
        s->loaded|=bit;return base;
    }
    if(!(s->loaded&bit)) return failed(m,126);
    if(IS("SymUnloadModule64")){s->loaded&=~bit;return 1;}
    if(IS("SymGetModuleBase64")) return base;
    return info(m,p,IS("SymGetModuleInfoW64"));
}
