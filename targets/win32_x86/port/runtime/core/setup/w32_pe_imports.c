/* Normal and delay descriptors are decoded before changing any import slot. */
#include "w32_pe.h"

static char *string_at(PcModule *m,u32 r,int lower)
{
    if (!r || r>=m->rec.size) return NULL;
    const char *p=(const char *)m->mem+r;
    size_t len=strnlen(p,m->rec.size-r);
    if (!len || len>1024 || len==m->rec.size-r || !pc_section(m,r,(u32)len+1)) return NULL;
    char *copy=_strdup(p);
    if (!copy) return NULL;
    for (char *q=copy;*q;q++) {
        if ((u8)*q>127) { free(copy); return NULL; }
        if (lower && *q>='A' && *q<='Z') *q=(char)(*q+32);
    }
    return copy;
}

static int thunks(PcModule *m,u8 *p,int delay)
{
    u32 attrs=delay ? pc_word(p) : 1;
    u32 off=attrs ? 0 : m->rec.base;
    u32 dll=pc_word(p+(delay ? 4 : 12)),slots=pc_word(p+(delay ? 12 : 16));
    u32 names=pc_word(p+(delay ? 16 : 0)),handle=pc_word(p+8);
    if (!names && !delay) names=slots;
    if (attrs>1 || dll<=off || names<=off || slots<=off) return 0;
    if (delay) {
        PcSection *s=pc_section(m,handle-off,4);
        if (!s || !(s->flags&IMAGE_SCN_MEM_WRITE)) return 0;
    }
    u32 iat=slots-off;
    for (u32 at=names-off;;at+=4,iat+=4) {
        PcSection *s=pc_section(m,iat,4);
        if (!pc_section(m,at,4) || !s || (delay && !(s->flags&IMAGE_SCN_MEM_WRITE))) return 0;
        u32 v=pc_word(m->mem+at);
        if (!v) return !delay || !pc_word(m->mem+iat);
        u32 k=m->rec.count;
        if (k>=1u<<20) return 0;
        if (!(k&255)) {
            PcImport *rows=realloc(m->imports,(k+256)*sizeof *rows);
            if (!rows) return 0;
            m->imports=rows;
        }
        PcImport *row=m->imports+m->rec.count++;
        *row=(PcImport){0};
        row->dll=string_at(m,dll-off,1);
        if (!row->dll) return 0;
        row->slot=m->rec.base+iat;
        if (v>>31) {
            if (v&0x7fff0000) return 0;
            row->ordinal=v&65535;
        } else {
            if (v<=off) return 0;
            row->name=string_at(m,v-off+2,0);
            if (!row->name) return 0;
        }
        if (delay) {
            row->delay=1;
            row->attrs=attrs;
            row->thunk=pc_word(m->mem+iat);
            row->hmod=m->rec.base+handle-off;
        }
    }
}

static int descriptors(PcModule *m,int delay)
{
    IMAGE_DATA_DIRECTORY d=m->dir[delay ? 13 : 1];
    u32 at=d.VirtualAddress,end=at+d.Size,step=delay ? 32 : 20;
    if (!at) return 1;
    if (delay && d.Size%step) return 0;
    for (;at+step<=end;at+=step) {
        u8 *p=m->mem+at;
        if (!memcmp(p,(u8[32]){0},step)) return 1;
        if (!thunks(m,p,delay)) return 0;
    }
    return 0;
}

static int by_slot(const void *a,const void *b)
{
    return (int)((const PcImport *)a)->slot-(int)((const PcImport *)b)->slot;
}

int pc_imports(PcModule *m)
{
    if (!descriptors(m,0) || !descriptors(m,1)) return 0;
    if (m->rec.count) qsort(m->imports,m->rec.count,sizeof *m->imports,by_slot);
    for (u32 i=1;i<m->rec.count;i++)
        if (m->imports[i].slot<m->imports[i-1].slot+4) return 0;
    return 1;
}

static u32 resolve(PcModule *modules,u32 id,PcImport *row)
{
    for (u32 i=0;i<pc_profile.modules;i++) {
        PcModule *m=modules+i;
        if (_stricmp(row->dll,w_basename(m->rec.name))) continue;
        if (!row->delay && i && i!=id) modules[id].rec.dependencies|=1u<<i;
        for (u32 j=m->rec.exports;j>m->code_exports;j--) {
            WExport *e=m->exports+j-1;
            if (row->name ? !strcmp(row->name,e->name) : row->ordinal && row->ordinal==e->ordinal)
                return m->rec.base+e->rva;
        }
        return 0;
    }
    if (!strcmp(row->dll,"msvcrt.dll") && row->name) {
        const char *variables[]={"_osver","_winmajor","_winminor","_adjust_fdiv"};
        for (u32 k=0;k<4;k++) if (!strcmp(row->name,variables[k])) return 0x20000000+4*k;
    }
    return 0;
}

int pc_bind(PcModule *modules)
{
    u32 index=0;
    for (u32 i=0;i<pc_profile.modules;i++) {
        PcModule *m=modules+i;
        m->rec.first=index;
        if (index+m->rec.count>=1u<<28) return 0;
        for (u32 k=0;k<m->rec.count;k++,index++) {
            PcImport *row=m->imports+k;
            row->data=resolve(modules,i,row);
            if (row->data && row->delay) return 0;
            u32 v=row->data ? row->data : 0x80000000u|index;
            memcpy(m->mem+(row->slot-m->rec.base),&v,4);
        }
        if (!port_sha256_hex(m->mem,m->rec.size,m->rec.mapped) ||
            strcmp(m->rec.mapped,pc_profile.plan[i].mapped)) return 0;
    }
    return 1;
}
