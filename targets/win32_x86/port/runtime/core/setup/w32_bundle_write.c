/* W32B directory and payload, using the runtime's little-endian record layout. */
#include "w32_pe.h"
_Static_assert(sizeof(WModule)==428 && sizeof(WExport)==256,"W32B ABI");

static u32 aligned(u32 bytes) { return (bytes+4095)&~4095u; }

static int directory(PcModule *modules,u8 *data,u32 length,u32 version)
{
    u32 header[4]={0x42323357,version,pc_profile.modules,length};
    memcpy(data,header,16);
    u32 at=16,offset=length,width=version==1 ? 128 : 256;
    for (u32 i=0;i<pc_profile.modules;i++) {
        WModule *r=&modules[i].rec;
        if (at+428+width*r->exports>length) return 0;
        r->offset=offset;
        offset+=aligned(r->size);
        memcpy(data+at,r,sizeof *r);
        at+=428;
        for (u32 k=0;k<r->exports;k++,at+=width) memcpy(data+at,modules[i].exports+k,width);
    }
    size_t n;
    char hash[65];
    return pc_json(modules,(char *)data+at,length-at+1,&n) && aligned(at+(u32)n)==length &&
        port_sha256_hex(data,length,hash) && !strcmp(hash,pc_profile.directory);
}

static int write_bundle(PcModule *modules,const char *root)
{
    u32 n=pc_profile.length,version=1;
    for (u32 i=0;i<pc_profile.modules;i++) {
        u32 bytes=aligned(modules[i].rec.size);
        if (bytes>=n) return 5;
        n-=bytes;
        for (u32 k=0;k<modules[i].rec.exports;k++)
            if (strlen(modules[i].exports[k].name)>=120) version=2;
    }
    if (version!=pc_profile.version || (n&4095) || n<4096) return 5;
    u8 *data=calloc(n+1,1);
    if (!data) return 1;
    int ok=directory(modules,data,n,version);
    if (!ok) { free(data); return 5; }
    FILE *f=NULL;
    char path[MAX_PATH];
    ok=pc_join(path,root,"image.bin") && !fopen_s(&f,path,"wbx") && fwrite(data,1,n,f)==n;
    free(data);
    for (u32 i=0;ok && i<pc_profile.modules;i++) {
        static const u8 zeros[4096]={0};
        u32 bytes=modules[i].rec.size,pad=aligned(bytes)-bytes;
        ok=fwrite(modules[i].mem,1,bytes,f)==bytes && fwrite(zeros,1,pad,f)==pad;
    }
    if (f && fclose(f)) ok=0;
    return ok ? 0 : 1;
}

int pc_bundle(const char *root)
{
    if (!pc_profile.modules || pc_profile.modules>32 || pc_profile.length>0x30000000) return 5;
    PcModule *modules=calloc(pc_profile.modules,sizeof *modules);
    if (!modules) return 1;
    int code=0;
    for (u32 i=0;!code && i<pc_profile.modules;i++) code=pc_map(modules+i,i,root);
    if (!code) code=pc_bind(modules) ? write_bundle(modules,root) : 5;
    for (u32 i=0;i<pc_profile.modules;i++) {
        PcModule *m=modules+i;
        for (u32 k=0;k<m->rec.count;k++) {
            free(m->imports[k].dll);
            free(m->imports[k].name);
        }
        free(m->mem);
        free(m->sites);
        free(m->calls);
        free(m->exports);
        free(m->imports);
    }
    free(modules);
    return code;
}
