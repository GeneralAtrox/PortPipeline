/* File mappings and views have independent lifetimes. A shared view uses
   a common guest backing store. FILE pointers stay in the host file table. */
#include "w64.h"
#include <windows.h>
#include <io.h>

static u64 fail(Machine *m,u32 err,u64 value)
{
    PUT(m->d.scratch+48,4,err);return value;
}
/* Objects are visible only in this guest. Open references share the
   object, with the final close releasing the name. */
typedef struct Named {u64 h;u32 kind,refs;wchar_t name[260];} Named;
u64 w_named(Machine *m,u64 h,u64 text,u32 kind,int wide)
{
    if(!text) return h;
    wchar_t buf[260];
    if(wide){
        const wchar_t *s=w_wide(m,text);
        if(wcslen(s)>=260) return fail(m,123,0);
        wcscpy(buf,s);
    }else if(!MultiByteToWideChar(1252,0,STR(text),-1,buf,260)) return fail(m,123,0);
    if(!buf[0]) return h;
    u64 slot=m->d.scratch+W_NAMES,addr=GET(slot,8);
    if(!addr && h){addr=w_alloc(m,sizeof(Named)*64);PUT(slot,8,addr);}
    if(!addr) return fail(m,h?8:2,0);
    Named *list=(Named *)M(addr,64*sizeof(Named)),*empty=NULL;
    for(u32 j=0;j<64;j++){
        Named *n=list+j;
        if(!n->h){empty=n;continue;}
        if(wcscmp(buf,n->name)) continue;
        if(n->kind!=kind) return fail(m,6,0);
        n->refs++;return fail(m,h?183:0,n->h);
    }
    if(!h || !empty) return fail(m,h?8:2,0);
    empty->h=h;empty->kind=kind;empty->refs=1;wcscpy(empty->name,buf);
    return fail(m,0,h);
}
int w_forget_name(Machine *m,u64 h)
{
    u64 addr=GET(m->d.scratch+W_NAMES,8);
    if(!addr || !h) return 0;
    Named *list=(Named *)M(addr,64*sizeof(Named));
    for(u32 i=0;i<64;i++) if(list[i].h==h){
        if(--list[i].refs) return 1;
        list[i].h=0;break;
    }
    return 0;
}
static void dispose(Machine *m,SectionMap *s)
{
    if(s->open || s->refs) return;
    if(s->file){
        u32 index=s->file;
        if(!--m->d.pins[index] && m->d.closed[index]){
            fclose(m->files[index]);m->files[index]=NULL;m->d.closed[index]=0;
        }
    }
    w_free(m,s->raw);w_free(m,s->handle);memset(s,0,sizeof *s);
}
int w_close_map(Machine *m,u64 h)
{
    for(u32 i=0;i<64;i++){
        SectionMap *s=m->d.maps+i;
        if(s->handle!=h || !s->open) continue;
        s->open=0;dispose(m,s);return 1;
    }
    return 0;
}
static int transfer(FILE *f,u8 *data,u64 offset,u64 n,int write)
{
    s64 pos=_ftelli64(f);
    if(pos<0 || _fseeki64(f,(s64)offset,SEEK_SET)) return 0;
    int ok=write?fwrite(data,1,n,f)==n && !fflush(f):fread(data,1,n,f)==n;
    return !_fseeki64(f,pos,SEEK_SET) && ok;
}
static u64 create(Machine *m)
{
    FILE *f=w_file(m,A(0));
    u64 size=((u64)U(3)<<32)|U(4);
    u32 prot=U(2),file=0;
    if(prot!=PAGE_READONLY && prot!=PAGE_READWRITE && prot!=PAGE_WRITECOPY) return fail(m,87,0);
    if(A(0)!=BAD64){
        if(!f || A(0)<m->d.streams+96) return fail(m,6,0);
        file=(u32)((A(0)-m->d.streams)/32);
        if(prot==PAGE_READWRITE && !m->d.writable[file]) return fail(m,5,0);
        if(fflush(f)) return fail(m,5,0);
        s64 len=_filelengthi64(_fileno(f));
        if(len<0) return fail(m,5,0);
        if(!size) size=(u64)len;
        if(size>m->capacity) return fail(m,8,0);
        if(size>(u64)len && (prot!=PAGE_READWRITE || _chsize_s(_fileno(f),(s64)size))) return fail(m,5,0);
    }
    if(!size || size>m->capacity) return fail(m,size?8:1006,0);
    for(u32 i=0;i<64;i++){
        SectionMap *s=m->d.maps+i;
        if(s->handle) continue;
        u64 raw=w_alloc(m,size+65536),h=w_alloc(m,8),base=(raw+65535)&~65535ull;
        if(!raw || !h || (f && !transfer(f,M(base,size),0,size,0))){
            w_free(m,raw);w_free(m,h);return fail(m,8,0);
        }
        s->handle=h;s->open=1;s->file=file;s->size=size;s->base=base;s->raw=raw;
        s->write=prot==PAGE_READWRITE;
        if(file) m->d.pins[file]++;
        return h;
    }
    return fail(m,8,0);
}
u64 w_mapping(Machine *m,const char *name)
{
    if(!strncmp(name,"CreateFileMapping",17)){
        u64 h=create(m);
        if(!h) return 0;
        u64 result=w_named(m,h,A(5),4,IS("CreateFileMappingW"));
        if(h!=result) w_close_map(m,h);
        return result;
    }
    u64 a=A(0);
    if(IS("MapViewOfFile") || IS("MapViewOfFileEx")){
        u64 offset=((u64)U(2)<<32)|U(3),n=A(4);
        if(offset&65535) return fail(m,1132,0);
        for(u32 i=0;i<64;i++){
            SectionMap *s=m->d.maps+i;
            if(!s->open || s->handle!=a) continue;
            if(offset>=s->size || n>s->size-offset) return fail(m,87,0);
            if(!n) n=s->size-offset;
            if((U(1)&FILE_MAP_WRITE) && !s->write) return fail(m,5,0);
            if(IS("MapViewOfFileEx") && A(5) && (A(5)!=s->base+offset || U(1)==FILE_MAP_COPY))
                return fail(m,487,0);
            for(u32 j=0;j<128;j++){
                FileView *v=m->d.views+j;
                if(v->base) continue;
                v->base=s->base+offset;
                if(U(1)==FILE_MAP_COPY){
                    v->raw=w_alloc(m,n+65536);
                    if(!v->raw){v->base=0;return fail(m,8,0);}
                    v->base=(v->raw+65535)&~65535ull;
                    memcpy(M(v->base,n),R(s->base+offset,n),n);
                }
                v->index=i;v->size=n;v->write=!!(U(1)&FILE_MAP_WRITE);
                s->refs++;return v->base;
            }
            return fail(m,8,0);
        }
        return fail(m,6,0);
    }
    int flush=IS("FlushViewOfFile");
    for(u32 j=0;j<128;j++){
        FileView *v=m->d.views+j;
        if(!v->base || (flush?a-v->base>=v->size:a!=v->base)) continue;
        SectionMap *s=m->d.maps+v->index;
        u64 n=v->size-(a-v->base);
        if(flush && A(1)>n) return fail(m,87,0);
        if(flush && A(1)) n=A(1);
        if(v->write && s->file && (!m->files[s->file] ||
           !transfer(m->files[s->file],R(a,n),a-s->base,n,1))) return fail(m,5,0);
        if(!flush){
            ++m->generation;
            w_free(m,v->raw);memset(v,0,sizeof *v);s->refs--;dispose(m,s);
        }
        return 1;
    }
    return fail(m,487,0);
}

/* Explicit guest FILETIMEs survive closed/reopened handles and F6,
   including scripted runs where disk timestamps are deliberately hidden. */
typedef struct Stamp {wchar_t path[260];u64 times[3];} Stamp;
void w_move_times(Machine *m,const wchar_t *x,const wchar_t *y)
{
    u64 addr=GET(m->d.scratch+W_TIMES,8);
    if(!addr) return;
    Stamp *s=(Stamp *)M(addr,64*sizeof(Stamp));
    for(int i=0;i<64;i++){
        if(!_wcsicmp(s[i].path,x)){
            if(y) wcscpy(s[i].path,y);
            else memset(s+i,0,sizeof(Stamp));
        }
        else if(y && !_wcsicmp(s[i].path,y)) memset(s+i,0,sizeof(Stamp));
    }
}
int w_stamps(Machine *m,const wchar_t *path,void *out)
{
    u64 root=m->d.scratch+W_TIMES,addr=GET(root,8);
    if(!addr && !out){addr=w_alloc(m,64*sizeof(Stamp));PUT(root,8,addr);}
    if(!addr) return 0;
    Stamp *s=(Stamp *)M(addr,64*sizeof(Stamp)),*empty=NULL;
    for(int i=0;i<64;i++){
        if(!s[i].path[0]) empty=s+i;
        else if(!_wcsicmp(s[i].path,path)){empty=s+i;break;}
    }
    if(!empty || (out && !empty->path[0])) return 0;
    if(!out) wcscpy(empty->path,path);
    for(u32 j=0;j<3;j++){
        if(out){
            if(empty->times[j]) memcpy((u8 *)out+8*j,empty->times+j,8);
        }else if(A(j+1)){
            u64 v=GET(A(j+1),8);
            if(v && v!=BAD64) empty->times[j]=v;
        }
    }
    return 1;
}
u64 w_file_info(Machine *m,const char *name)
{
    FILE *f=w_file(m,A(0));
    if(!f || A(0)<m->d.streams+96) return fail(m,6,0);
    HANDLE h=(HANDLE)_get_osfhandle(_fileno(f));
    u32 slot=(u32)((A(0)-m->d.streams)/32);
    if(IS("SetFileTime")){
        if(!m->d.writable[slot] || !(m->d.open[slot]&1)) return fail(m,5,0);
        if(!m->steady && !SetFileTime(h,A(1)?(FILETIME *)R(A(1),8):NULL,
                A(2)?(FILETIME *)R(A(2),8):NULL,A(3)?(FILETIME *)R(A(3),8):NULL))
            return fail(m,GetLastError(),0);
        return w_stamps(m,m->d.paths[slot],NULL)?1:fail(m,8,0);
    }
    if(IS("GetFileInformationByHandleEx")){
        FILE_INFO_BY_HANDLE_CLASS k=(FILE_INFO_BY_HANDLE_CLASS)U(1);
        if(k==FileNameInfo){
            const wchar_t *path=m->d.paths[(A(0)-m->d.streams)/32]+2;
            u32 bytes=(u32)(2*wcslen(path));
            if(!A(2) || U(3)<4) return fail(m,122,0);
            PUT(A(2),4,bytes);
            if(U(3)-4<bytes) return fail(m,ERROR_MORE_DATA,0);
            memcpy(M(A(2)+4,bytes),path,bytes);return 1;
        }
        if(k!=FileBasicInfo && k!=FileStandardInfo && k!=FileAttributeTagInfo && k!=FileIdInfo)
            return fail(m,87,0);
        if(!A(2) || !U(3)) return fail(m,122,0);
        if(!GetFileInformationByHandleEx(h,k,M(A(2),U(3)),U(3))) return fail(m,GetLastError(),0);
        if(k==FileBasicInfo){w_times(m,M(A(2),32),4);w_stamps(m,m->d.paths[slot],M(A(2),24));}
    }else{
        BY_HANDLE_FILE_INFORMATION data;
        if(!GetFileInformationByHandle(h,&data)) return fail(m,GetLastError(),0);
        w_times(m,&data.ftCreationTime,3);w_stamps(m,m->d.paths[slot],&data.ftCreationTime);
        if(IS("GetFileTime")){
            if(A(1)) memcpy(M(A(1),8),&data.ftCreationTime,8);
            if(A(2)) memcpy(M(A(2),8),&data.ftLastAccessTime,8);
            if(A(3)) memcpy(M(A(3),8),&data.ftLastWriteTime,8);
        }else memcpy(M(A(1),sizeof data),&data,sizeof data);
    }
    return 1;
}
