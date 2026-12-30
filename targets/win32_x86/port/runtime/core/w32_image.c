#include <windows.h>
#include "w32.h"
#include "region_guard.h"

#include "w32_loader.h"

WModule w_modules[32];
static const u8 *exports[32];
static u32 export_size;

const WExport *w_export_row(u32 module,u32 index)
{
    return (const WExport *)(exports[module]+index*export_size);
}
u32 w_module_count;
static u8 *bundle;

/* Non-executable leaves are admitted by exact generated address only.
 * Compare the complete setter with the sealed image on every entry.
 * Never grant its page code status or allow interpreter fallback. */
int w_checked_setter(u32 addr)
{
    u32 size=w_setter_size(addr),id=w_owner(addr);
    if (!size || id>=32 || !w_instance(addr)) return 0;
    const WModule *m=w_modules+id;
    if (size>m->size-(addr-m->base)) return 0;
    const u8 *live=w_span(addr,size,0);
    return live && !memcmp(live,bundle+m->offset+(addr-m->base),size);
}

int w_diff(u32 pc,u32 n)
{
    /* The reservation and bundle never move. Cache only addresses for
     * complete pages, recheck access and compare live bytes on every use. */
    typedef struct { const u8 *live,*original; } Page;
    static Page pages[W_PAGES];
    u32 offset=pc&4095;
    if (pc>=W_LIMIT || !n || n>15 || !w_code_page(pc)) return 1;
    Page *p=pages+(pc>>12);
    if (p->live && offset+n<=4096) {
        const u8 *a=p->live+offset,*b=p->original+offset;
        switch (n) {
        case 1: return *a!=*b;
        case 2: return memcmp(a,b,2)!=0;
        case 3: return memcmp(a,b,3)!=0;
        case 4: return memcmp(a,b,4)!=0;
        case 5: return memcmp(a,b,5)!=0;
        case 6: return memcmp(a,b,6)!=0;
        default: return memcmp(a,b,n)!=0;
        }
    }
    u32 id=w_owner(pc);
    if (id>=32 || !w_instance(pc)) return 1;
    const WModule *m=w_modules+id;
    if (n>m->size-(pc-m->base) || !w_code_page(pc+n-1)) return 1;
    if (m->size-(pc-m->base)+offset>=4096) {
        p->live=w_ptr(pc-offset,4096,0);
        p->original=bundle+m->offset+(pc-m->base)-offset;
    }
    return memcmp(w_ptr(pc,n,0),bundle+m->offset+(pc-m->base),n)!=0;
}

void w_map_module(u32 id)
{
    const WModule *m=w_modules+id;
    const u8 *image=bundle+m->offset;
    IMAGE_DOS_HEADER *dos = (void *)image;
    u32 off = (u32)dos->e_lfanew;
    if (dos->e_magic!=IMAGE_DOS_SIGNATURE || off>m->size-sizeof(IMAGE_NT_HEADERS32)) w_fail("DOS header",off);
    IMAGE_NT_HEADERS32 nt;
    memcpy(&nt,image+off,sizeof nt);
    u32 count=nt.FileHeader.NumberOfSections, headers=nt.OptionalHeader.SizeOfHeaders;
    if (nt.Signature!=IMAGE_NT_SIGNATURE || nt.FileHeader.Machine!=IMAGE_FILE_MACHINE_I386 ||
        nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR32_MAGIC || nt.OptionalHeader.ImageBase!=m->preferred ||
        (nt.OptionalHeader.AddressOfEntryPoint ? nt.OptionalHeader.AddressOfEntryPoint+m->base : 0)!=m->entry || headers>m->size ||
        nt.FileHeader.SizeOfOptionalHeader!=sizeof(nt.OptionalHeader) ||
        off+sizeof nt+count*sizeof(IMAGE_SECTION_HEADER)>headers) w_fail("PE32 header",off);
    w_map(m->base,headers,PAGE_READWRITE,0);
    memcpy(w_ptr(m->base,headers,1),image,headers);
    w_map(m->base,headers,PAGE_READONLY,0);
    u32 last=headers;
    for (u32 i=0;i<count;++i) {
        IMAGE_SECTION_HEADER s[2]={0};
        memcpy(s,image+off+sizeof nt+i*sizeof *s,(i+1<count ? 2 : 1)*sizeof *s);
        u32 r=s->VirtualAddress, n=s->Misc.VirtualSize, flags=s->Characteristics;
        if (!n) n=s->SizeOfRawData;
        if (!n && (flags & IMAGE_SCN_CNT_UNINITIALIZED_DATA))
            n=(i+1<count ? s[1].VirtualAddress : m->size)-r;
        if (r<last || r>m->size || n>m->size-r) w_fail("section bounds",r);
        if (!n) continue;
        last=r+n;
        u32 protect=(flags&IMAGE_SCN_MEM_WRITE) ? PAGE_READWRITE :
                    (flags&IMAGE_SCN_MEM_READ) ? PAGE_READONLY : PAGE_NOACCESS;
        int code=(flags & IMAGE_SCN_MEM_EXECUTE)!=0;
        if (code) protect <<= 4;
        w_map(m->base+r,n,PAGE_READWRITE,0);
        memcpy(w_ptr(m->base+r,n,1),image+r,n);
        w_map(m->base+r,n,protect,code);
        if (code && (protect&0xcc)) w_own_writes(m->base+r,n);
    }
    for (u32 i=m->first;i<m->first+m->count;++i) {
        u32 slot=w_imports(i)->slot;
        u32 value=w_imports(i)->data_va;
        if (!value) value=0x80000000u|i;
        if (slot-m->base>m->size-4 || rd32(slot)!=value) w_fail("IAT identity",slot);
    }
}

static int relative_name(const char *name)
{
    if (strpbrk(name,"\\:")) return 0;
    for (;;) {
        size_t n=strcspn(name,"/");
        if (!n || name[n-1]=='.' || name[n-1]==' ') return 0;
        if (!name[n]) return 1;
        name+=n+1;
    }
}

static void verify_media(const WModule *m,const char *root)
{
    char path[1024],hash[65];
    if (snprintf(path,sizeof path,"%s/%s",root,m->name)>=(int)sizeof path) w_fail("module path",m->base);
    FILE *f=port_fopen(path,"rb");
    if (!f || fseek(f,0,SEEK_END)) w_fail("missing companion",m->base);
    long n=ftell(f);
    rewind(f);
    u8 *raw=n>0 ? malloc((size_t)n) : NULL;
    if (!raw || fread(raw,1,(size_t)n,f)!=(size_t)n ||
        !port_sha256_hex(raw,(size_t)n,hash) || strcmp(hash,m->sha)) w_fail("companion digest",m->base);
    free(raw);
    fclose(f);
}

void w_load(const char *path,const char *media)
{
    char hash[65];
    FILE *f=port_fopen(path,"rb");
    if (!f || fseek(f,0,SEEK_END)) w_fail("image open",0);
    long len=ftell(f);
    if (len<512 || len>0x30000000) w_fail("image length",0);
    u32 n=(u32)len;
    rewind(f);
    bundle=malloc(n);
    if (!bundle || fread(bundle,1,n,f)!=n || !port_sha256_hex(bundle,n,hash) ||
        strcmp(hash,w_loaded_sha)) w_fail("image digest",w_base);
    fclose(f);
    WModule *main=w_modules;
    if (!memcmp(bundle,"W32B",4)) {
        u32 h[4],at=16,first=0;
        memcpy(h,bundle,16);
        w_module_count=h[2];
        if ((h[1]!=1 && h[1]!=2) || !h[2] || h[2]>32 || h[3]>n || (h[3]&4095)) w_fail("bundle header",0);
        export_size=h[1]==1 ? 128 : sizeof(WExport);
        u32 end=h[3];
        for (u32 i=0;i<w_module_count;++i) {
            WModule *m=w_modules+i;
            if (at+sizeof *m>h[3]) w_fail("module record",i);
            memcpy(m,bundle+at,sizeof *m);
            at+=sizeof *m;
            if (m->exports>(h[3]-at)/export_size || m->first!=first ||
                m->count>w_imports_count-first || m->offset!=end || end>n || m->size>n-end ||
                !m->size || m->name[259] || m->sha[64] || m->mapped[64] || !relative_name(m->name) ||
                !port_sha256_hex(bundle+end,m->size,hash) || strcmp(hash,m->mapped))
                w_fail("module bounds or digest",i);
            first+=m->count;
            end+=(m->size+4095)&~4095u;
            exports[i]=bundle+at;
            at+=m->exports*export_size;
            for (u32 j=0;j<m->exports;++j) {
                const WExport *e=w_export_row(i,j);
                if (e->rva>=m->size || e->name[export_size-9]) w_fail("export",j);
            }
            if (i) verify_media(m,media);
        }
        if (end!=n || first!=w_imports_count || strcmp(main->sha,w_sha) || strcmp(main->name,w_exe))
            w_fail("bundle identity",0);
    } else {
        w_module_count=1;
        main->base=main->preferred=w_base;
        main->size=n; main->entry=w_entry; main->count=w_imports_count;
        strcpy_s(main->name,sizeof main->name,w_exe);
    }
    if (main->base!=w_base || main->size!=w_size || main->entry!=w_entry) w_fail("main identity",0);
    for (u32 i=0;i<w_module_count;++i) {
        WModule *m=w_modules+i;
        if (m->base<65536 || m->base>=W_LIMIT || (m->base&65535) ||
            m->size<512 || m->size>W_LIMIT-m->base ||
            (m->base<0x30000000 && m->base+m->size>0x20000000) ||
            (m->entry && m->entry-m->base>=m->size)) w_fail("image range",m->base);
        for (WModule *p=w_modules;p<m;++p)
            if (p->base<m->base+m->size && m->base<p->base+p->size) w_fail("module overlap",i);
    }
    w_memory();
    w_platform_init();
    w_map_module(0);
}
