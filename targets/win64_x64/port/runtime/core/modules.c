#include "w64.h"
#include <windows.h>

static const char *basename64(const char *path)
{
    for(const char *p=path;*p;p++) if(*p=='/' || *p=='\\') path=p+1;
    return path;
}

const WModule *w_image(Machine *m,u64 pc)
{
    for(u32 j=0;j<m->p->nmod;j++){
        const WModule *p=m->p->modules+j;
        if(pc-m->base-p->offset<p->length) return p;
    }
    return NULL;
}

/* Keep the guest executable directory, including nested installations. */
u64 w_module_filename(Machine *m,int wide)
{
    u64 h=A(0),out=A(1);
    u32 cap=U(2);
    const WModule *p=h?w_image(m,h):NULL;
    if(h && h!=m->base && (!p || h!=m->base+p->offset)){
        PUT(m->d.scratch+48,4,ERROR_MOD_NOT_FOUND);return 0;
    }
    if(!cap || !out){PUT(m->d.scratch+48,4,ERROR_INSUFFICIENT_BUFFER);return 0;}
    wchar_t path[520]=L"G:\\";
    const wchar_t *text=m->d.wargv?w_wide(m,GET(m->d.wargv,8)):path;
    if((p && p->offset) || !m->d.wargv){
        if(!p) p=w_image(m,m->base);
        if(!p) return 0;
        size_t prefix=3;
        for(const wchar_t *s=text;*s;s++)
            if(*s=='\\' || *s=='/') prefix=(size_t)(s-text)+1;
        if(prefix>=260) return 0;
        if(text!=path && prefix<=wcslen(text) && (text[prefix-1]=='\\' || text[prefix-1]=='/'))
            memcpy(path,text,2*prefix);
        if(!MultiByteToWideChar(CP_UTF8,0,basename64(p->name),-1,path+prefix,260)) return 0;
        text=path;
    }
    char bytes[4096];
    if(!wide && !WideCharToMultiByte(CP_UTF8,0,text,-1,bytes,sizeof bytes,NULL,NULL)) return 0;
    size_t n=wide?wcslen(text):strlen(bytes),step=wide?2:1;
    size_t count=n<cap?n:cap-1;
    memmove(M(out,(count+1)*step),wide?(const void *)text:(const void *)bytes,count*step);
    PUT(out+count*step,(u32)step,0);
    if(n>=cap){PUT(m->d.scratch+48,4,ERROR_INSUFFICIENT_BUFFER);return cap;}
    return n;
}

static u64 module_name(Machine *m,const char *path)
{
    const char *leaf=basename64(path);
    char name[260];
    size_t len=strlen(leaf);
    /* A final dot requests the literal name without a default extension. */
    int suffix=strchr(leaf,'.')==NULL;
    if(len && leaf[len-1]=='.') --len;
    if(!len || len+(suffix?4:0)>=sizeof name) goto missing;
    memcpy(name,leaf,len);
    memcpy(name+len,suffix?".dll":"",suffix?5:1);
    for(u32 j=0;j<m->p->nmod;j++){
        const WModule *p=m->p->modules+j;
        if(!_stricmp(name,basename64(p->name))) return m->base+p->offset;
    }
    for(u32 j=0;j<m->nlate;j++)
        if(!_stricmp(name,m->p->late[j].dll)) return LIB64+8ull*j;
    if(m->gl_service && !_stricmp(name,"opengl32.dll")) return VKLIB64+8;
    if(m->audio_service && !_stricmp(name,"avrt.dll")) return VKLIB64+16;
    if(!_stricmp(name,"secur32.dll") || !_stricmp(name,"security.dll")) return VKLIB64+24;
    if(m->vk_service && !_stricmp(name,"vulkan-1.dll")) return VKLIB64;
missing:
    PUT(m->d.scratch+48,4,126); /* offline and unknown DLLs stay absent */
    return 0;
}

u64 w_module(Machine *m,u64 a)
{
    return a?module_name(m,STR(a)):0;
}

u64 w_module_w(Machine *m,u64 a)
{
    char dll[260];
    if(!a) return 0;
    const wchar_t *leaf=w_wide(m,a);
    for(const wchar_t *p=leaf;*p;p++) if(*p=='/' || *p=='\\') leaf=p+1;
    if(!WideCharToMultiByte(CP_UTF8,0,leaf,-1,dll,sizeof dll,NULL,NULL))
        return module_name(m,"");
    return module_name(m,dll);
}

/* Resolve only exports already admitted to the guest's late table. */
static int matches_ordinal(const char *dll,const char *name,u64 symbol)
{
    if(!_stricmp(dll,"d3d12.dll"))
        return (symbol==101 && IS("D3D12CreateDevice")) || (symbol==102 && IS("D3D12GetDebugInterface"));
    if(_strnicmp(dll,"xinput1_",8) || (dll[8]!='3' && dll[8]!='4') || _stricmp(dll+9,".dll"))
        return 0;
    /* Use the same command suffixes as the guest controller service. */
    static const char *const commands[]={NULL,NULL,"GetState","SetState","GetCapabilities",
                                         "Enable",NULL,"GetBatteryInformation"};
    return symbol<sizeof commands/sizeof *commands && commands[symbol] &&
           !strncmp(name,"XInput",6) && !strcmp(name+6,commands[symbol]);
}

u64 w_lookup(Machine *m,u64 module,u64 symbol)
{
    const WModule *p=w_image(m,module);
    if(p && module==m->base+p->offset){
        for(const WExport *e=p->exports;e && e->rva;e++){
            if(symbol<65536?(!e->name && e->ordinal==symbol):
               (e->name && !strcmp(e->name,STR(symbol)))){
                if(e->rva>>32) return m->base+(u32)e->rva;
                if((e->rva>>30)==3) return LATE64+8ull*(e->rva&0x3fffffffu);
                if(e->rva&0x80000000u) return IMPORT64+8ull*(e->rva&0x7fffffffu);
                return module+e->rva;
            }
        }
        PUT(m->d.scratch+48,4,127);
        return 0;
    }
    if(!(module&7) && (module-LIB64)/8<m->nlate){
        const WDynamic *list=m->p->late;
        const char *dll=list[(module-LIB64)/8].dll;
        const char *key=symbol>=65536?STR(symbol):NULL;
        for(u32 j=0;j<m->nlate;j++){
            if(_stricmp(list[j].dll,dll)) continue;
            const char *name=list[j].name;
            if(key?!strcmp(name,key):matches_ordinal(dll,name,symbol)) return LATE64+8ull*j;
        }
        PUT(m->d.scratch+48,4,127);
        return 0;
    }
    u64 result=0;
    if(symbol>=65536){
        if(module==VKLIB64+8 && m->gl_service) result=m->gl_service(m,"lookup");
        else if(module==VKLIB64+16 && m->audio_service) result=m->audio_service(m,"lookup");
        else if(module==VKLIB64+24) result=w_security_lookup(STR(symbol));
        else if(module==VKLIB64 && m->vk_service && !strncmp(STR(symbol),"vk",2))
            result=m->vk_service(m,"lookup");
    }
    if(!result) PUT(m->d.scratch+48,4,ERROR_PROC_NOT_FOUND);
    return result;
}

int w_tls(Machine *m,u64 teb)
{
    /* Static TLS is separate from the TlsAlloc vector at TEB+1480h. Windows
       numbers the modules that use it, starting with the EXE, whose linker may
       fold index 0 into its code. The generator lists the EXE last. */
    u32 exe=0,next=0;
    while(exe+1<m->p->nmod && m->p->modules[exe].offset) exe++;
    if(exe<m->p->nmod && m->p->modules[exe].index) next=1;
    PUT(teb+0x58,8,teb+4096);
    PUT(teb+0x40,8,1);PUT(teb+0x48,8,1);
    for(u32 j=0;j<m->p->nmod;j++){
        const WModule *p=m->p->modules+j;
        if((u64)p->offset+p->length>m->p->length ||
           (u64)p->pdata+12ull*p->nfunc>p->length) return 0;
        if(!p->index) continue;
        if((u64)p->index+4>p->length || (u64)p->tls+p->raw>p->length) return 0;
        const u32 slot=j==exe?0:next++;
        u64 block=w_alloc(m,(u64)p->raw+p->zeros);
        if(!block) return 0;
        /* The image is sealed after the first call, and a linker may place the index in it. */
        if(memcmp(m->image+p->offset+p->index,&slot,4)) memcpy(m->image+p->offset+p->index,&slot,4);
        memcpy(M(block,p->raw),m->image+p->offset+p->tls,p->raw);
        PUT(teb+4096+8ull*slot,8,block);
    }
    return 1;
}

/* Generator orders dependencies first. Thread/process detach runs in reverse. */
void w_notify(Machine *m,u32 reason)
{
    int attach=reason==1 || reason==2;
    for(u32 j=0;j<m->p->nmod && !m->stopped;j++){
        const WModule *p=m->p->modules+(attach?j:m->p->nmod-1-j);
        u64 base=m->base+p->offset;
        if(!attach && p->offset && p->entry) w_call(m,base+p->entry,base,reason,0,0);
        for(const u32 *cb=p->callbacks;cb && *cb;cb++) w_call(m,base+*cb,base,reason,0,0);
        if(attach && p->offset && p->entry &&
           !w_call(m,base+p->entry,base,reason,0,0) && reason==1){
            fprintf(stderr,"%s entry point refused process attach\n",p->name);
            w_report(m);
            m->stopped=1;m->status=1114;
        }
    }
}
