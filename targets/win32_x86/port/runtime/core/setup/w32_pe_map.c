/* pe.parse/image/load, with the same virtual-size clipping as discovery. */
#include "w32_pe.h"
#include <math.h>

PcSection *pc_section(PcModule *m,u32 rva,u32 size)
{
    for (u32 i=0;i<m->sections;i++) {
        PcSection *s=m->section+i;
        if (rva>=s->rva && pc_inside(rva-s->rva,size,s->size)) return s;
    }
    return NULL;
}

static int compare_site(const void *a,const void *b)
{
    return (int)*(const u32 *)a-(int)*(const u32 *)b;
}

static int relocate(PcModule *m,int resource)
{
    u32 start=m->dir[5].VirtualAddress,n=m->dir[5].Size,end=start+n;
    if (n) {
        m->sites=malloc((size_t)n*2);
        if (!m->sites) return 0;
    }
    for (u32 r=start;r<end;) {
        if (end-r<8) return 0;
        u32 page=pc_word(m->mem+r),size=pc_word(m->mem+r+4);
        if ((page&4095) || size<8 || (size&1) || size>end-r) return 0;
        for (u32 p=r+8;p<r+size;p+=2) {
            u32 w=pc_short(m->mem+p),at=page+(w&4095);
            if (!(w>>12)) continue;
            if (w>>12!=3 || !pc_section(m,at,4) || (at<end && at+4>start)) return 0;
            m->sites[m->nsites++]=at;
        }
        r+=size;
    }
    u32 delta=m->rec.base-m->rec.preferred;
    if (resource) return !m->nsites;
    if (delta && !m->nsites) return 0;
    /* special_workspace emits the original table order from pe.load(data),
     * while catalog_inputs emits the sorted, explicit-base relocation list. */
    if (m->nsites) {
        u32 *sorted=malloc(m->nsites*4);
        if (!sorted) return 0;
        memcpy(sorted,m->sites,m->nsites*4);
        qsort(sorted,m->nsites,4,compare_site);
        int valid=1;
        for (u32 i=1;i<m->nsites;i++) if (sorted[i]<sorted[i-1]+4) valid=0;
        free(sorted);
        if (!valid) return 0;
    }
    for (u32 i=0;i<m->nsites;i++) {
        u32 r=m->sites[i],word=pc_word(m->mem+r)+delta;
        memcpy(m->mem+r,&word,4);
    }
    return 1;
}

/* Counter iteration order is the order of first occurrence. Round exactly as
 * pe.parse does, retaining the sign of -0.0 for constant code sections. */
static int entropy(const u8 *raw,u32 bytes)
{
    u32 counts[256]={0},order[256],n=0;
    for (u32 i=0;i<bytes;i++) if (!counts[raw[i]]++) order[n++]=raw[i];
    double sum=0;
    for (u32 i=0;i<n;i++) {
        double p=(double)counts[order[i]]/bytes;
        sum+=p*log2(p);
    }
    char text[32];
    snprintf(text,sizeof text,"%.2f",-sum);
    return text[0]=='-' ? -2 : atoi(text)*100+atoi(strchr(text,'.')+1);
}

static int sections(PcModule *m,const u8 *raw,u32 length,u32 at,u32 headers,int dll)
{
    PcSection *main=NULL;
    u32 last=headers;
    for (u32 i=0;i<m->sections;i++,at+=40) {
        PcSection *s=m->section+i;
        const u8 *p=raw+at;
        memcpy(s->name,p,8);
        s->rva=pc_word(p+12);
        s->raw=pc_word(p+20);
        s->bytes=pc_word(p+16);
        s->size=pc_word(p+8);
        if (!s->size) s->size=s->bytes;
        s->flags=pc_word(p+36);
        if (s->bytes && (s->raw<headers || !pc_inside(s->raw,s->bytes,length))) return 0;
        if (s->rva<last || !pc_inside(s->rva,s->size,m->rec.size)) return 0;
        if (s->bytes>s->size) s->bytes=s->size;
        if (s->bytes) memcpy(m->mem+s->rva,raw+s->raw,s->bytes);
        last=s->rva+s->size;
        s->entropy=-1;
        if (s->bytes && (s->flags&0x20000020)) {
            s->entropy=entropy(raw+s->raw,s->bytes);
            s->code=s->entropy<=720;
            if (!main || main->bytes<s->bytes) main=s;
        }
    }
    if (!main) {
        IMAGE_DATA_DIRECTORY d=m->dir[2];
        PcSection *s=pc_section(m,d.VirtualAddress,d.Size);
        if (!dll || m->rec.entry || !s || !d.Size || !(s->flags&0x40000000) ||
            !pc_inside(d.VirtualAddress-s->rva,d.Size,s->bytes)) return 0;
        for (unsigned i=0;i<16;i++) if (i!=2 && i!=5 && m->dir[i].VirtualAddress) return 0;
    } else {
        PcSection *entry=m->rec.entry ? pc_section(m,m->rec.entry-m->rec.base,1) : main;
        if (!main->code || !entry || !entry->code) return 0;
    }
    return relocate(m,!main);
}

static int parse(PcModule *m,const u8 *raw,u32 n,unsigned id)
{
    if (n<64 || memcmp(raw,"MZ",2)) return 0;
    u32 pe=pc_word(raw+60);
    if (pe<64 || !pc_inside(pe,248,n) || memcmp(raw+pe,"PE\0\0",4)) return 0;
    const u8 *o=raw+pe+24;
    u32 ndir=pc_word(o+92),headers=pc_word(o+60),entry=pc_word(o+16),flags=pc_short(o-2);
    WModule *r=&m->rec;
    r->preferred=pc_word(o+28);
    m->sections=pc_short(o-18);
    if (pc_short(o-20)!=0x14c || pc_short(o-4)!=224 || pc_short(o)!=267 ||
        !m->sections || m->sections>96 || ndir>16 || headers>n || headers>r->size ||
        pe+248+40*m->sections>headers || pc_word(o+56)!=r->size || entry>=r->size ||
        (id && !(flags&IMAGE_FILE_DLL)) || (!id && (!entry || (flags&IMAGE_FILE_DLL)))) return 0;
    r->entry=entry ? r->base+entry : 0;
    memcpy(m->dir,o+96,ndir*8);
    for (unsigned i=0;i<ndir;i++) {
        IMAGE_DATA_DIRECTORY d=m->dir[i];
        if ((!d.VirtualAddress && d.Size) || (d.VirtualAddress && !d.Size && i!=8) ||
            !pc_inside(d.VirtualAddress,d.Size,i==4 ? n : r->size)) return 0;
    }
    if (r->base!=r->preferred && (!id || (flags&1) || !m->dir[5].VirtualAddress)) return 0;
    m->mem=calloc(r->size,1);
    if (!m->mem) return 0;
    memcpy(m->mem,raw,headers);
    return sections(m,raw,n,pe+248,headers,flags&IMAGE_FILE_DLL);
}

int pc_map(PcModule *m,unsigned id,const char *root)
{
    const PcPlan *plan=pc_profile.plan+id;
    const PcFile *file=pc_profile.files+plan->file;
    char path[MAX_PATH];
    WModule *r=&m->rec;
    r->base=plan->base;
    r->size=plan->size;
    if (r->base<65536 || (r->base&65535) || !pc_inside(r->base,r->size,0x20000000) ||
        r->size<512 || file->length>0x30000000 || strncmp(file->path,"media/",6) ||
        strlen(file->path+6)>=256 || !pc_join(path,root,file->path) || !pc_plain(path)) return 5;
    strcpy_s(r->name,sizeof r->name,file->path+6);
    for (unsigned i=1;i<=id;i++) {
        WModule *prev=&(m-i)->rec;
        if ((prev->base<r->base+r->size && r->base<prev->base+prev->size) ||
            !_stricmp(w_basename(prev->name),w_basename(r->name))) return 5;
    }
    u32 n=(u32)file->length;
    u8 *raw=malloc(n);
    if (!raw) return 1;
    FILE *f=NULL;
    int code=4;
    if (!fopen_s(&f,path,"rb") && fread(raw,1,n,f)==n && fgetc(f)==EOF && !ferror(f)) {
        code=port_sha256_hex(raw,n,r->sha) && !strcmp(file->sha,r->sha) &&
             parse(m,raw,n,id) && pc_tables(m) && pc_imports(m) ? 0 : 5;
    }
    if (!code && m->nsites && !m->dir[9].Size && !m->dir[13].Size && m->code_exports==r->exports)
        qsort(m->sites,m->nsites,4,compare_site);
    if (f) fclose(f);
    free(raw);
    return code;
}
