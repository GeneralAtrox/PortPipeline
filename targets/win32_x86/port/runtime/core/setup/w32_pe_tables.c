/* Preserve code-before-data export order, including ordinal holes and aliases. */
#include "w32_pe.h"

static int tls(PcModule *m)
{
    u32 at=m->dir[9].VirtualAddress,n=m->dir[9].Size;
    if (!at) return 1;
    PcSection *s=pc_section(m,at,n);
    if (n<24 || !s || !(s->flags&IMAGE_SCN_MEM_READ)) return 0;
    memcpy(m->tls,m->mem+at,24);
    u32 base=m->rec.base,lo=m->tls[0],hi=m->tls[1],p=m->tls[3];
    s=pc_section(m,m->tls[2]-base,4);
    if (!s || !(s->flags&IMAGE_SCN_MEM_WRITE) || hi<lo ||
        (uint64_t)(hi-lo)+m->tls[4]>(1u<<24) || ((m->tls[5]>>20)&15)==15) return 0;
    if (hi!=lo) {
        s=pc_section(m,lo-base,hi-lo);
        if (!s || !(s->flags&IMAGE_SCN_MEM_READ)) return 0;
    }
    if (p) {
        u32 start=p-base;
        for (u32 r=start;;r+=4) {
            s=pc_section(m,r,4);
            if (!s || !(s->flags&IMAGE_SCN_MEM_READ)) return 0;
            u32 va=pc_word(m->mem+r);
            if (!va) break;
            s=pc_section(m,va-base,1);
            if (!s || !(s->flags&IMAGE_SCN_MEM_EXECUTE) || ++m->ncalls>65536) return 0;
        }
        if (m->ncalls) {
            m->calls=malloc(m->ncalls*4);
            if (!m->calls) return 0;
            memcpy(m->calls,m->mem+start,m->ncalls*4);
        }
    }
    return 1;
}

typedef struct { u32 first,next; const char *name; } Alias;

static int exports(PcModule *m,u32 at,u32 size,Alias *list,u32 count,u32 names)
{
    u8 *p=m->mem+at;
    u32 base=pc_word(p+16),table=pc_word(p+28),text=pc_word(p+32),ords=pc_word(p+36);
    if (!pc_inside(table,4*count,m->rec.size) || !pc_inside(text,4*names,m->rec.size) ||
        !pc_inside(ords,2*names,m->rec.size) || (count && base>UINT32_MAX-count+1)) return 0;
    /* Prepend backwards so aliases stay in original name-table order. */
    for (u32 j=names;j;j--) {
        u32 k=pc_short(m->mem+ords+(j-1)*2),r=pc_word(m->mem+text+(j-1)*4);
        if (k>=count || !r || r>=m->rec.size) return 0;
        const char *name=(char *)m->mem+r;
        size_t len=strnlen(name,m->rec.size-r);
        if (!len || len>=248 || len==m->rec.size-r) return 0;
        for (size_t i=0;i<len;i++) if ((u8)name[i]>127) return 0;
        list[j].next=list[k].first;
        list[j].name=name;
        list[k].first=j;
    }
    for (int code=1;code>=0;--code) {
        for (u32 i=0;i<count;i++) {
            u32 r=pc_word(m->mem+table+4*i);
            if (!r) continue;
            PcSection *s=pc_section(m,r,1);
            if (!s || (r>=at && r<at+size)) return 0;
            if (s->code!=code) continue;
            u32 j=list[i].first;
            do {
                if (m->rec.exports==65536) return 0;
                WExport *e=m->exports+m->rec.exports++;
                e->ordinal=base+i;
                e->rva=r;
                if (j) strcpy_s(e->name,sizeof e->name,list[j].name);
                j=list[j].next;
            } while (j);
        }
        if (code) m->code_exports=m->rec.exports;
    }
    return 1;
}

int pc_tables(PcModule *m)
{
    if (!tls(m)) return 0;
    u32 r=m->dir[0].VirtualAddress,n=m->dir[0].Size;
    if (!r) return 1;
    if (n<40) return 0;
    u32 count=pc_word(m->mem+r+20),names=pc_word(m->mem+r+24);
    if (count>65536 || names>65536) return 0;
    Alias *list=calloc(1+count+names,sizeof *list);
    m->exports=calloc(1+count+names,sizeof *m->exports);
    int ok=list && m->exports && exports(m,r,n,list,count,names);
    free(list);
    return ok;
}
