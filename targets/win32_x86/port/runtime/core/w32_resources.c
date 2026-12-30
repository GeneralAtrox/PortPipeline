/* PE32 resources are offsets within the mapped guest image. Validate
 * both directory-relative nodes and image-relative payloads. */
#include "w32_loader.h"
#include "w32_history.h"
/* Some legacy clients remap the palette and pixels of locked RT_BITMAP
 * resources in place. Keep one private DIB per resource and module lifetime.
 * Never change section permissions or the PE resource directory. */
typedef struct { u32 entry,generation,data; } Dib;
static Dib dibs[1024];

void w_state_resources(Snapshot *s) { SAVE(dibs); }

static Dib *bitmap(u32 entry,int remember)
{
    u32 generation=w_instance(entry);
    Dib *empty=NULL;
    for (u32 i=0;i<sizeof dibs/sizeof *dibs;++i) {
        Dib *d=dibs+i;
        if (d->entry==entry && d->generation==generation) return d;
        if (!d->entry || d->generation!=w_instance(d->entry)) {
            if (!empty) empty=d;
            if (!d->entry) break;
        }
    }
    if (!remember || !empty) return NULL;
    *empty=(Dib){entry,generation,0};
    return empty;
}

static int matches(u32 tree,u32 size,u32 name,u32 key,int wide)
{
    if (!(name>>31)) return name==key;
    name&=0x7fffffff;
    if (key<65536 || name>size-2) return 0;
    u32 len=rd16(tree+name);
    if (len>(size-name-2)/2) return 0;
    for (u32 i=0;i<len;++i) {
        u32 c=wide ? rd16(key+2*i) : rd8(key+i),r=rd16(tree+name+2+2*i);
        if (!c) return 0;
        if (c>='a' && c<='z') c-=32;
        if (r>='a' && r<='z') r-=32;
        if (c!=r) return 0;
    }
    return !(wide ? rd16(key+2*len) : rd8(key+len));
}

static u32 find(const WModule *m,u32 type,u32 name,u32 lang,int wide)
{
    u32 base=m->base,opt=base+rd32(base+60)+24;
    if (rd32(opt+92)<=2) return 0;
    u32 root=rd32(opt+112),size=rd32(opt+116);
    if (!root || root>=m->size || size<16 || size>m->size-root) return 0;
    u32 tree=base+root,offset=0,keys[]={type,name,lang};
    for (u32 j=0;j<3;++j) {
        u32 p=tree+offset,n=rd16(p+12)+rd16(p+14);
        if (!n || n>(size-offset-16)/8) return 0;
        u32 next=0;
        for (u32 i=0;i<n;++i) {
            u32 entry=p+16+8*i,k=rd32(entry);
            if (j==2 && !lang) {
                if (!next || !k || k==0x409) next=rd32(entry+4);
                if (!k) break;
            } else if (matches(tree,size,k,keys[j],wide)) {
                next=rd32(entry+4); break;
            }
        }
        offset=next&0x7fffffff;
        if (!offset || offset>size-16 || (next>>31)!=(u32)(j!=2)) return 0;
    }
    return tree+offset;
}

static u32 enumerate(const WModule *m,const u32 *a)
{
    u32 opt=m->base+rd32(m->base+60)+24,r=rd32(opt+112),size=rd32(opt+116);
    if (!a[2] || !r || r>=m->size || size<16 || size>m->size-r) return w_error(1813);
    u32 tree=m->base+r,n=rd16(tree+12)+rd16(tree+14);
    if (n>(size-16)/8) return w_error(1812);
    for (u32 i=0;i<n;++i) {
        u32 p=tree+16+8*i,k=rd32(p+4);
        if (!matches(tree,size,rd32(p),a[1],0)) continue;
        if (!(k>>31) || (k&0x7fffffff)>size-16) return w_error(1812);
        p=tree+(k&0x7fffffff);
        u32 count=rd16(p+12)+rd16(p+14);
        if (count>(size-(p-tree)-16)/8) return w_error(1812);
        for (u32 j=0;j<count;++j) {
            u32 id=rd32(p+16+8*j);
            if (id>>31) {
                u32 off=id&0x7fffffff;
                if (off>size-2) return w_error(1812);
                u32 len=rd16(tree+off);
                if (len>(size-off-2)/2) return w_error(1812);
                id=w_alloc(len+1);
                for (u32 b=0;b<len;++b) wr8(id+b,rd16(tree+off+2+2*b));
                wr8(id+len,0);
            }
            u32 args[]={m->base,a[1],id,a[3]};
            if (!w_callback(a[2],args,4,0)) return w_error(15106);
        }
        return 1;
    }
    return w_error(1813);
}

u32 w_resource(WApi api,const u32 *a)
{
    if (api==A_LockResource) return a[0] && w_span(a[0],1,0) ? a[0] : 0;
    u32 id=a[0] ? w_owner(a[0]) : 0;
    if (id>=w_module_count) return w_error(6);
    const WModule *m=w_modules+id;
    if (!w_instance(m->base)) return w_error(6);
    if (api==A_EnumResourceNamesA) return enumerate(m,a);
    u32 entry=a[1];
    if (api==A_LoadStringA || api==A_LoadStringW) entry=find(m,6,1+((a[1]&65535)>>4),0,0);
    else if (api!=A_SizeofResource && api!=A_LoadResource) {
        int ex=api==A_FindResourceExA || api==A_FindResourceExW;
        entry=find(m,a[ex ? 1 : 2],a[ex ? 2 : 1],ex ? a[3] : 0,api==A_FindResourceW || api==A_FindResourceExW);
        if (entry && a[ex ? 1 : 2]==2 && !bitmap(entry,1)) return w_error(8);
        return entry ? entry : w_error(1814);
    }
    if (entry-m->base>m->size-16) return w_error(1814);
    u32 r=rd32(entry),size=rd32(entry+4);
    if (r>=m->size || size>m->size-r) return w_error(1812);
    if (api==A_SizeofResource) return size;
    u32 start=m->base+r;
    if (api==A_LoadResource) {
        Dib *d=bitmap(entry,0);
        if (!d || !size) return start;
        if (!d->data) {
            u8 *src=w_span(start,size,0);
            if (!src) return w_error(1812);
            d->data=w_try_alloc(size);
            if (!d->data) return w_error(8);
            memcpy(w_ptr(d->data,size,1),src,size);
        }
        return d->data;
    }
    if (!a[2] || (!a[3] && api!=A_LoadStringW)) return w_error(87);
    for (u32 i=0;i<=a[1]%16;++i) {
        if (size<2) return w_error(1812);
        u32 n=rd16(start);
        if (n>(size-2)/2) return w_error(1812);
        if (i==a[1]%16) {
            if (!a[3]) { wr32(a[2],start+2); return n; }
            if (n>=a[3]) n=a[3]-1;
            if (api==A_LoadStringW) {
                if (n) memmove(w_ptr(a[2],n*2,1),w_ptr(start+2,n*2,0),n*2);
                wr16(a[2]+2*n,0); return n;
            }
            for (u32 j=0;j<n;++j) {
                u32 ch=rd16(start+2+2*j);
                wr8(a[2]+j,ch<=255 ? ch : '?');
            }
            wr8(a[2]+n,0); return n;
        }
        start+=2+2*n; size-=2+2*n;
    }
    return 0;
}
