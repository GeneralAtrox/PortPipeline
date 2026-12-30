/* Temporary, never executable, PE32 mapping used to reproduce w32_bundle.package. */
#ifndef W32_PE_H
#define W32_PE_H
#include "w32_setup.h"
typedef struct {
    char name[9];
    u32 rva,size,raw,bytes,flags;
    int entropy,code;
} PcSection;
typedef struct {
    u32 slot,ordinal,attrs,hmod,thunk,data;
    char *dll,*name;
    int delay;
} PcImport;
typedef struct {
    WModule rec;
    u8 *mem;
    IMAGE_DATA_DIRECTORY dir[16];
    PcSection section[96];
    u32 sections,*sites,nsites;
    u32 tls[6],*calls,ncalls;
    WExport *exports;
    u32 code_exports;
    PcImport *imports;
} PcModule;

static inline u32 pc_word(const u8 *p)
{
    u32 x;
    memcpy(&x,p,4);
    return x;
}
static inline unsigned pc_short(const u8 *p)
{
    unsigned short x;
    memcpy(&x,p,2);
    return x;
}
static inline int pc_inside(u32 at,u32 n,u32 limit)
{
    return at<=limit && n<=limit-at;
}
PcSection *pc_section(PcModule *m,u32 rva,u32 size);
int pc_map(PcModule *m,unsigned id,const char *root);
int pc_tables(PcModule *m);
int pc_imports(PcModule *m);
int pc_bind(PcModule *modules);
int pc_json(PcModule *modules,char *dst,size_t cap,size_t *length);
#endif
