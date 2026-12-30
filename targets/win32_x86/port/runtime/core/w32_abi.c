#include "w32_packs.h"
#include "w32_loader.h"
#define registry w_registry_entries

const char *w_system_name(u32 id)
{
    return id && id<=A_count ? registry[id-1].dll : NULL;
}

u32 w_module(const char *name)
{
    char dll[260];
    if (!w_module_file(name,dll)) return 0;
    for (u32 i=0;i<w_module_count;++i)
        if (!_stricmp(dll,w_basename(w_modules[i].name)) && w_instance(w_modules[i].base)) return w_modules[i].base;
    return w_system_module(dll);
}

u32 w_system_module(const char *dll)
{
    if (w_has_gdi && !_stricmp(dll,"wr3fix.dll")) dll="gdi32.dll";
    if (w_has_audio && !_stricmp(dll,"cdaud.dll")) dll="winmm.dll";
    if (!_stricmp(dll,"winspool.drv")) dll="winspool.dll";
    for (u32 i=0;i<A_count;++i) if (registry[i].dll && !_stricmp(dll,registry[i].dll)) return 1+i;
    return 0;
}

u32 w_ordinal(u32 module,u32 ordinal)
{
    if (!w_system_name(module)) return 0;
    if (module==w_module("comctl32")) {
        switch (ordinal) {
        case 8: return 0x90000000u|A_CreateMappedBitmap;
        case 13: return 0x90000000u|A_MakeDragList;
        case 14: return 0x90000000u|A_LBItemFromPt;
        case 17: return 0x90000000u|A_InitCommonControls;
        }
    }
    if (module==w_module("oleaut32")) {
        static const struct { u32 n; WApi api; } automation[]={
            {2,A_SysAllocString},{3,A_SysReAllocString},{4,A_SysAllocStringLen},{5,A_SysReAllocStringLen},
            {10,A_VariantCopy},{15,A_SafeArrayCreate},{16,A_SafeArrayDestroy},{17,A_SafeArrayGetDim},
            {18,A_SafeArrayGetElemsize},{19,A_SafeArrayGetUBound},{20,A_SafeArrayGetLBound},
            {21,A_SafeArrayLock},{22,A_SafeArrayUnlock},{23,A_SafeArrayAccessData},{24,A_SafeArrayUnaccessData},
            {25,A_SafeArrayGetElement},{26,A_SafeArrayPutElement},{27,A_SafeArrayCopy},{40,A_SafeArrayRedim},
            {77,A_SafeArrayGetVartype},{148,A_SafeArrayPtrOfIndex},{411,A_SafeArrayCreateVector},
            {6,A_SysFreeString},{8,A_VariantInit},{9,A_VariantClear},
            {7,A_SysStringLen},{12,A_VariantChangeType},{149,A_SysStringByteLen},{150,A_SysAllocStringByteLen},
            {200,A_GetErrorInfo},{201,A_SetErrorInfo},{202,A_CreateErrorInfo}};
        for (u32 i=0;i<sizeof automation/sizeof *automation;++i)
            if (ordinal==automation[i].n) return 0x90000000u|automation[i].api;
    }
    if (w_has_gdi && module==w_module("winspool") && ordinal==203) return 0x90000000u|A_GetDefaultPrinterW;
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->ordinal) {
        u32 token=w_packs[i]->ordinal(module,ordinal);
        if (token) return token;
    }
    return 0;
}

u32 w_export(u32 module,const char *name)
{
    if (module>A_count) return w_guest_proc(module,name,0);
    if (!w_system_name(module)) return 0;
    if (*name=='#') return w_ordinal(module,strtoul(name+1,NULL,10));
    if (w_has_net && module && module==w_module("wsock32")) {
        if (!strcmp(name,"gethostname")) return 0x90000000u|A_gethostname;
        if (!strcmp(name,"inet_ntoa")) return 0x90000000u|A_inet_ntoa;
        if (!strcmp(name,"recvfrom")) return 0x90000000u|A_recvfrom;
        if (!strcmp(name,"setsockopt")) return 0x90000000u|A_setsockopt;
    }
    if (w_has_net && module && module==w_module("ws2_32")) {
        u32 alias=w_export(w_module("wsock32"),name);
        if (alias) return alias;
    }
    /* Legacy unsuffixed ANSI exports. Keep aliases module-specific. */
    if (module && !strcmp(registry[module-1].dll,"kernel32.dll") && !strcmp(name,"lstrcmpi"))
        return 0x90000000u|A_lstrcmpiA;
    if (module && !strcmp(registry[module-1].dll,"user32.dll") && !strcmp(name,"IsDialogMessage"))
        return 0x90000000u|A_IsDialogMessageA;
    if (module && !strcmp(registry[module-1].dll,"shell32.dll")) {
        if (!strcmp(name,"SHBrowseForFolder")) return 0x90000000u|A_SHBrowseForFolderA;
        if (!strcmp(name,"SHGetPathFromIDList")) return 0x90000000u|A_SHGetPathFromIDListA;
    }
    if (module && !strcmp(registry[module-1].dll,"dbghelp.dll")) {
        u32 symbol=w_export(w_module("imagehlp"),name);
        if (symbol) return symbol;
    }
    if (module && !strcmp(registry[module-1].dll,"shfolder.dll") && !strcmp(name,"SHGetFolderPathW"))
        return 0x90000000u|A_SHGetFolderPathW;
    if (module && !strcmp(registry[module-1].dll,"shell32.dll") && !strcmp(name,"SHGetFolderPathA"))
        return 0x90000000u|A_SHGetFolderPathA;
    if (module && !strcmp(registry[module-1].dll,"msvcrt.dll")) {
        u32 v=w_crt_export(name);
        if (v) return v;
    }
    if (module && module<=A_count)
        for (u32 i=0;i<A_count;++i)
            if (registry[i].dll && !strcmp(registry[module-1].dll,registry[i].dll) && !strcmp(name,registry[i].name))
                return 0x90000000u|i;
    return 0;
}

void w_args(XbCpu *c,u32 *args,u32 words)
{
    if (words>20) w_fail("argument count",words);
    w_ptr(c->esp,4+4*words,0);
    for (u32 i=0;i<words;++i) args[i]=rd32(c->esp+4+4*i);
}

void w_abi(XbCpu *c,u32 result,u32 words)
{
    w_ret(c->esp);
    c->eax=result;
    c->esp+=4+4*words;
}

/* The token behind an import. Its names are compared once: a system DLL that
 * no translated module can stand in for always resolves alike, and so does
 * the first translated module of that name for as long as it is loaded. */
static u32 resolve(const WImport *slot,u32 index)
{
    static u32 cache[4096],from[4096];
    if (index<4096 && cache[index] && (!from[index] || w_instance(from[index]))) return cache[index];
    u32 module=w_module(slot->dll),token=w_export(module,slot->name),i=0;
    char dll[260];
    if (index>=4096 || !token || !w_module_file(slot->dll,dll)) return token;
    while (i<w_module_count && _stricmp(dll,w_basename(w_modules[i].name))) ++i;
    int guest=i<w_module_count;
    if (guest ? module==w_modules[i].base : (token>>28)==9) {
        cache[index]=token;
        from[index]=guest ? module : 0;
    }
    return token;
}

void w_import(XbCpu *c,u32 index,int dynamic)
{
    u32 args[20]={0};
    if (!dynamic) {
        const WImport *slot=w_imports(index);
        if (!slot) w_fail("IAT index",index);
        if (rd32(slot->slot)!=(0x80000000u|index)) w_fail("changed IAT slot",slot->slot);
        w_thread->token=slot->slot;
        u32 module=slot->hmod ? w_module(slot->dll) : 0;
        if (slot->hmod && !module) module=w_load_delayed(slot->dll);
        u32 token=slot->hmod ? w_export(module,slot->name) : resolve(slot,index);
        if (slot->hmod) {
            if (!token) {
                w_error(module ? 127 : 126);
                w_fail(module ? "delay procedure missing" : "delay module missing",slot->slot);
            }
            wr32(slot->hmod,module);
            wr32(slot->slot,token);
        }
        if (!token) {
            fprintf(stderr,"%s!%s\n",slot->dll,slot->name);
            w_fail("unknown import",slot->slot);
        }
        if ((token>>28)!=9) {
            if (w_trace_calls) fprintf(stderr,"guest %s!%s target=%08x\n",slot->dll,slot->name,token);
            xb_calli(c,token,slot->slot); return;
        }
        index=token&0xfffffff;
    }
    if (index>=A_count || !registry[index].handler) w_fail("unknown export",index);
    const Descriptor *d=registry+index;
    static u8 seen[A_count];
    if (w_trace && !seen[index]) fprintf(stderr,"import %s!%s\n",d->dll,d->name);
    seen[index]=1;
    w_args(c,args,d->words);
    u32 sp=c->esp;
    w_advance(0);
    u32 before=w_frames;
    int pipe=(index==A_ReadFile || index==A_WriteFile) && w_handle(args[0],W_PIPE);
    int positioned=(index==A_ReadFile || index==A_WriteFile) && args[4];
    u32 result=pipe ? w_pipe((WApi)index,args) : positioned ? w_read_ex((WApi)index,args) :
        d->handler==w_file || d->handler==w_find ?
        w_journal((WApi)index,args,d->handler) : d->handler((WApi)index,args);
    if (c->esp!=sp) w_fail("import stack drift",sp);
    int cdecl_call=(d->handler==w_crt && index!=A__CxxThrowException) || index==A_wsprintfA || index==A_wsprintfW;
    if (w_has_avi && index==A_ICDecompress) cdecl_call=1;
    w_abi(c,result,cdecl_call ? 0 : d->words);
    if (before!=w_frames && (!strcmp(d->dll,"gdi32.dll") || d->handler==w_controls)) {
        if (w_first && w_nonblank) w_finish(0);
        w_park();
    }
}

u32 w_callback(u32 target,const u32 *args,u32 count,int start)
{
    XbCpu *c=&w_thread->cpu,saved=*c;
    u32 previous=w_thread->ret,irq=w_thread->irq_disabled,id=w_thread->eflags_id;
    for (u32 i=count;i>0;--i) { c->esp-=4; wr32(c->esp,args[i-1]); }
    c->esp-=4;
    wr32(c->esp,W_END);
    w_thread->ret=0;
    if (w_bounded_call(c,target)!=W_END || (c->esp!=saved.esp && !(start && c->esp==saved.esp-4*count)))
        w_fail("callback return",target);
    u32 value=c->eax;
    *c=saved;
    w_thread->ret=previous;
    w_thread->irq_disabled=irq; w_thread->eflags_id=id;
    return value;
}
