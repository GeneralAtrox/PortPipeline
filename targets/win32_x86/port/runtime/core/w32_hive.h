/* The boot snapshot owns the initial registry. Read the disk once, before
 * taking it. Only committed live changes may replace the private hive.
 * Never store heap addresses, open handles or C struct padding on disk. */
#include "w32_files.h"
#include <errno.h>

static int published;
static int seeding;

static int valid_key(u32 key)
{
    for (u32 i=0;i<=KEYS;++i) {
        if (key-0x80000000u<=6) return 1;
        if (!key || key>KEYS) return 0;
        key=keys[key-1].parent;
    }
    return 0;
}

static int transfer(FILE *file,int load,void *p,size_t n)
{
    return (load ? fread(p,1,n,file) : fwrite(p,1,n,file))==n;
}

static int hive(FILE *file,int load)
{
    u32 version=0x31524757; /* WGR1 */
    if (!transfer(file,load,&version,4) || version!=0x31524757) return 0;
    for (u32 i=0;i<KEYS;++i) {
        Key *k=keys+i;
        if (!transfer(file,load,&k->parent,4)) return 0;
        if (!k->parent) continue;
        if (!transfer(file,load,k->name,sizeof k->name) || !k->name[0] || k->name[255]) return 0;
    }
    for (u32 i=0;i<KEYS;++i)
        if (keys[i].parent && !valid_key(i+1)) return 0;
    for (u32 i=0;i<VALUES;++i) {
        Value *v=values+i;
        if (!transfer(file,load,&v->key,4)) return 0;
        if (!v->key) continue;
        if (!valid_key(v->key) || !transfer(file,load,&v->type,4) ||
            !transfer(file,load,&v->wide,4) || v->wide>1 ||
            !transfer(file,load,v->name,sizeof v->name) || v->name[255] ||
            !transfer(file,load,&v->size,4) || v->size>65536) return 0;
        if (!v->size) continue;
        if (load) {
            u32 args[]={0,v->size};
            v->data=w_heap(A_GlobalAlloc,args);
        }
        if (!v->data || !transfer(file,load,w_ptr(v->data,v->size,load),v->size)) return 0;
    }
    return !load || (fgetc(file)==EOF && !ferror(file));
}

void w_registry_load(void)
{
    char path[MAX_PATH];
    FILE *file=NULL;
    if (!w_hive_path(path,0)) w_fail("invalid registry path",0);
    errno_t error=fopen_s(&file,path,"rb");
    if (error==ENOENT) return;
    if (error || !hive(file,1)) w_fail("invalid portable registry",0);
    fclose(file);
}

void w_registry_commit(void)
{
    if (!published) return;
    char path[MAX_PATH],temp[MAX_PATH];
    FILE *file=NULL;
    if (!w_hive_path(path,0) || !w_hive_path(temp,1) ||
        fopen_s(&file,temp,"wbx")) w_fail("create portable registry",0);
    int ok=hive(file,0);
    if (fclose(file) || !ok || !MoveFileExA(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(temp);
        w_fail("save portable registry",0);
    }
}

static void publish(void)
{
    if (!seeding && !w_replaying) {
        published=1;
        w_registry_commit();
    }
}
