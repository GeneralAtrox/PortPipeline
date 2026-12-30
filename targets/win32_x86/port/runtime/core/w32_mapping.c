/* Section views are guest VM, never host handles or pointers. File transfers
 * use the same journal as ReadFile, including 64-bit offset restoration. */
#include "w32_files.h"
#include "w32_history.h"
#include "w32_threads.h"

typedef struct { u32 va,mapping,size,write,copy,refs; u64 offset; } View;
enum { VIEW_COUNT=512, CHUNK=65536 };
static View views[VIEW_COUNT];

int w_view_fault(u32 va)
{
    if (!w_lazy[va>>12]) return 0;
    for (u32 i=0;i<VIEW_COUNT;++i) {
        View *v=views+i;
        u32 delta=(va-v->va)&~(CHUNK-1u);
        if (!v->va || delta>=v->size) continue;
        WHandle *map=w_handle(v->mapping,W_MAPPING);
        WHandle *file=map ? w_handle(map->owner,W_FILE) : NULL;
        if (!w_media(file)) return 0;
        u8 *p=w_ram+v->va+delta;
        u32 n=v->size-delta<CHUNK ? v->size-delta : CHUNK;
        DWORD got,old;
        if (!VirtualAlloc(p,n,MEM_COMMIT,PAGE_READWRITE)) return 0;
        if (!w_media_read(file,p,n,v->offset+delta,&got) || got!=n ||
            !VirtualProtect(p,n,PAGE_READONLY,&old) || ResetWriteWatch(p,n)) {
            VirtualFree(p,n,MEM_DECOMMIT);
            return 0;
        }
        return 1;
    }
    return 0;
}

void w_state_mappings(Snapshot *s) { SAVE(views); }

static int seek(u32 file,u64 offset)
{
    u32 args[]={file,(u32)offset,(u32)(offset>>32),0,FILE_BEGIN};
    return (int)w_journal(A_SetFilePointerEx,args,w_file);
}

static int transfer(const View *v,int write)
{
    WHandle *h=w_handle(v->mapping,W_MAPPING);
    if (!h) return 0;
    if (!h->owner) {
        if (!h->manual && write) {
            u32 alloc[]={0,h->count,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE};
            h->manual=w_virtual(A_VirtualAlloc,alloc);
            if (!h->manual) return 0;
        }
        if (h->manual) {
            u8 *back=w_ptr(h->manual+(u32)v->offset,v->size,write);
            u8 *view=w_ptr(v->va,v->size,!write);
            if (write) memcpy(back,view,v->size);
            else memcpy(view,back,v->size);
        }
        return 1;
    }
    WHandle *file=w_handle(h->owner,W_FILE);
    if (!file) return 0;
    u64 pos=file->position;
    u32 io[]={h->owner,v->va,v->size,w_thread->cpu.esp-20,0};
    int ok=seek(h->owner,v->offset) &&
        w_journal(write ? A_WriteFile : A_ReadFile,io,w_file) && rd32(io[3])==v->size;
    return seek(h->owner,pos) && ok;
}

static u32 section(WApi api,const u32 *a)
{
    int open=api==A_OpenFileMappingA || api==A_OpenFileMappingW;
    u32 name=a[open ? 2 : 5];
    if (name && (api==A_OpenFileMappingW || api==A_CreateFileMappingW)) {
        name=w_narrow(name);
        if (!name) return w_error(123);
    }
    const char *text=name ? w_str(name) : "";
    if (strlen(text)>=260) return w_error(123);
    for (u32 i=1;*text && i<512;++i) {
        WHandle *h=handles+i;
        if (!h->type || h->type==W_FILE || strcmp(h->name,text)) continue;
        if (h->type!=W_MAPPING) return w_error(6);
        if (open && (a[0]&FILE_MAP_WRITE) && h->access!=PAGE_READWRITE) return w_error(5);
        ++h->refs;
        w_error(open ? 0 : 183);
        return i+256;
    }
    if (open) return w_error(2);
    WHandle *file=w_handle(a[0],W_FILE);
    if (!file && a[0]!=UINT32_MAX) return w_error(6);
    u32 protect=a[2]&~SEC_COMMIT;
    if (protect!=PAGE_READONLY && protect!=PAGE_READWRITE && protect!=PAGE_WRITECOPY) return w_error(87);
    if (file && file->name[0]=='D' && protect!=PAGE_READONLY) return w_error(ERROR_ACCESS_DENIED);
    u64 size=((u64)a[3]<<32)|a[4];
    if (file) {
        if (!(file->access&GENERIC_READ) || (protect==PAGE_READWRITE && !(file->access&GENERIC_WRITE)))
            return w_error(5);
        u32 args[]={a[0],w_thread->cpu.esp-24};
        if (!w_journal(A_GetFileSizeEx,args,w_file)) return 0;
        u64 length=((u64)rd32(args[1]+4)<<32)|rd32(args[1]);
        if (!size) size=length;
        if (!size) return w_error(1006);
        if (size>length) {
            if (protect!=PAGE_READWRITE || size>INT64_MAX) return w_error(5);
            u64 pos=file->position;
            int ok=seek(a[0],size) && w_journal(A_SetEndOfFile,a,w_file);
            if (!seek(a[0],pos) || !ok) return w_error(29);
        }
    } else if (!size || size>0x40000000) return w_error(87);
    u32 id=w_new(W_MAPPING,NULL);
    WHandle *h=w_handle(id,W_MAPPING);
    strcpy_s(h->name,sizeof h->name,text);
    h->position=size; h->count=(u32)size; h->access=protect;
    if (file) { ++file->refs; h->owner=a[0]; }
    w_error(0);
    return id;
}

static u32 release_view(WApi api,const u32 *a)
{
    for (u32 i=0;i<VIEW_COUNT;++i) {
        View *v=views+i;
        if (!v->va || a[0]-v->va>=v->size) continue;
        if (api==A_FlushViewOfFile) {
            View part=*v;
            u32 delta=a[0]-v->va;
            if (a[1]>v->size-delta) return w_error(87);
            part.va+=delta; part.offset+=delta;
            part.size=a[1] ? a[1] : v->size-delta;
            return !v->write || transfer(&part,1) ? 1 : w_error(29);
        }
        if (a[0]!=v->va) break;
        if (v->refs>1) { --v->refs; return 1; }
        WHandle *h=w_handle(v->mapping,W_MAPPING);
        if (v->write && h && (h->owner || h->refs>1) && !transfer(v,1)) return w_error(29);
        u32 release[]={v->va,0,MEM_RELEASE};
        if (w_lazy[v->va>>12]) memset(w_lazy+(v->va>>12),0,(v->size+4095)/4096);
        if (!w_virtual(A_VirtualFree,release)) return 0;
        w_close(v->mapping);
        *v=(View){0};
        return 1;
    }
    return w_error(487);
}

u32 w_mapping(WApi api,const u32 *a)
{
    if (api==A_UnmapViewOfFile || api==A_FlushViewOfFile) return release_view(api,a);
    if (api!=A_MapViewOfFile && api!=A_MapViewOfFileEx) return section(api,a);
    WHandle *h=w_handle(a[0],W_MAPPING);
    if (!h) return w_error(6);
    u64 offset=((u64)a[2]<<32)|a[3];
    u32 address=api==A_MapViewOfFileEx ? a[5] : 0;
    if ((address|a[3])&65535) return w_error(ERROR_MAPPED_ALIGNMENT);
    if (offset>=h->position || a[4]>h->position-offset) return w_error(87);
    u64 length=a[4] ? a[4] : h->position-offset;
    if (length>0x40000000) return w_error(8);
    int write=!!(a[1]&FILE_MAP_WRITE),copy=a[1]==FILE_MAP_COPY;
    if (write && h->access!=PAGE_READWRITE) return w_error(5);
    View *slot=NULL;
    for (u32 i=0;i<VIEW_COUNT;++i) {
        View *v=views+i;
        if (!v->va) { if (!slot) slot=v; continue; }
        if (v->mapping!=a[0] || v->copy || copy || (!write && !v->write)) continue;
        if (v->offset==offset && length==v->size && !address && v->write==(u32)write) {
            ++v->refs; return v->va;
        }
        /* Distinct writable aliases cannot be kept coherent by a flat byte array. */
        if (v->offset<offset+length && offset<v->offset+v->size) return w_error(487);
    }
    if (!slot) return w_error(8);
    /* Mutable overlays and writable aliases still need journal semantics. */
    int lazy=!write && !copy && w_media(w_handle(h->owner,W_FILE));
    u32 alloc[]={address,(u32)length,lazy ? MEM_RESERVE : MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE};
    u32 va=w_virtual(A_VirtualAlloc,alloc);
    if (!va) return 0;
    View v={va,a[0],(u32)length,(u32)write,(u32)copy,1,offset};
    u32 protect[]={va,v.size,PAGE_READONLY,w_thread->cpu.esp-16};
    if (lazy) w_view_reserve(va,v.size);
    else if (!transfer(&v,0) || (!write && !copy && !w_virtual(A_VirtualProtect,protect))) {
        u32 release[]={va,0,MEM_RELEASE};
        w_virtual(A_VirtualFree,release);
        return w_error(30);
    }
    ++h->refs;
    *slot=v;
    return va;
}
