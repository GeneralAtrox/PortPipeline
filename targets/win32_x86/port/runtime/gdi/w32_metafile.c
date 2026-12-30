/* In-memory WMF records for CDC drawing. No file device, escape command,
 * embedded host handle or guest-provided WMF is passed to a host player. */
#include "dc.h"

typedef struct { u16 code,n; u16 words[8]; } Record;
typedef struct { u32 id,dc,count; Record records[256]; } Meta;
static Meta files[16];
static u32 serial;
static const struct { WApi api; u16 code,n; } ops[]={
    {A_MoveToEx,META_MOVETO,2},{A_LineTo,META_LINETO,2},{A_Rectangle,META_RECTANGLE,4},
    {A_SetBkMode,META_SETBKMODE,1},{A_SetROP2,META_SETROP2,1},{A_SetPolyFillMode,META_SETPOLYFILLMODE,1},
    {A_SetMapMode,META_SETMAPMODE,1},{A_SetTextAlign,META_SETTEXTALIGN,1},
    {A_SetWindowOrgEx,META_SETWINDOWORG,2},{A_SetWindowExtEx,META_SETWINDOWEXT,2},
    {A_SetViewportOrgEx,META_SETVIEWPORTORG,2},{A_SetViewportExtEx,META_SETVIEWPORTEXT,2},
    {A_IntersectClipRect,META_INTERSECTCLIPRECT,4},{A_ExcludeClipRect,META_EXCLUDECLIPRECT,4},
    {A_SetBkColor,META_SETBKCOLOR,2},{A_SetTextColor,META_SETTEXTCOLOR,2}
};

void g_meta_state(Snapshot *s) { SAVE(files); SAVE(serial); }

static Meta *file(u32 id)
{
    for (u32 i=0;i<16;++i) if (files[i].id==id) return files+i;
    return NULL;
}

static int color(u16 code) { return code==META_SETBKCOLOR || code==META_SETTEXTCOLOR; }

static u32 play(u32 dc,const Record *r)
{
    if (!r->code) return 1;
    for (u32 i=0;i<sizeof ops/sizeof *ops;++i) if (ops[i].code==r->code && ops[i].n==r->n) {
        u32 args[8]={dc};
        if (color(r->code)) args[1]=r->words[0]|((u32)r->words[1]<<16);
        else for (u32 j=0;j<r->n;++j) args[j+1]=(u32)(s16)r->words[r->n-1-j];
        w_gdi(ops[i].api,args); return 1;
    }
    return w_error(120);
}

static u32 record(Meta *m,WApi api,const u32 *a)
{
    if (m->count==256) return w_error(8);
    for (u32 i=0;i<sizeof ops/sizeof *ops;++i) if (ops[i].api==api) {
        Record *r=m->records+m->count++;
        r->code=ops[i].code; r->n=ops[i].n;
        if (color(r->code)) { r->words[0]=(u16)a[1]; r->words[1]=(u16)(a[1]>>16); }
        else for (u32 j=0;j<r->n;++j) r->words[j]=(u16)a[r->n-j];
        return 1;
    }
    return w_error(120);
}

u32 g_metafile(WApi api,const u32 *a)
{
    u32 p=a[0];
    if (api==A_CreateMetaFileA || api==A_CopyMetaFileA) {
        Meta *m=file(0),*src=p ? file(p) : NULL;
        if (!m) return w_error(8);
        if (api==A_CopyMetaFileA) {
            if (a[1] || !src || src->dc) return w_error(87);
            *m=*src;
        } else {
            if (p) return w_error(120);
            *m=(Meta){0};
            m->dc=1;
        }
        return m->id=0x66000000u+(++serial);
    }
    if (api==A_PlayMetaFileRecord) {
        u32 size=rd32(a[2]);
        if (size<3 || size>11) return 0;
        Record r={.code=(u16)rd16(a[2]+4),.n=(u16)(size-3)};
        if (r.n) memcpy(r.words,w_ptr(a[2]+6,2*r.n,0),2*r.n);
        return play(p,&r);
    }
    if (api==A_PlayMetaFile || api==A_EnumMetaFile) {
        Meta *m=a[1] ? file(a[1]) : NULL;
        if (!m || m->dc || !g_context(p)) return 0;
        u32 buf=api==A_EnumMetaFile ? w_alloc(24) : 0;
        for (u32 i=0;i<m->count;++i) {
            Record *r=m->records+i;
            if (api==A_PlayMetaFile) {
                if (!play(p,r)) return 0;
            } else {
                wr32(buf,3+r->n); wr16(buf+4,r->code);
                memcpy(w_ptr(buf+6,2*r->n,1),r->words,2*r->n);
                u32 args[]={p,0,buf,0,a[3]};
                if (!w_callback(a[2],args,5,0)) return 0;
            }
        }
        return 1;
    }
    Meta *m=p ? file(p) : NULL;
    if (!m) return w_error(6);
    if (api==A_DeleteMetaFile && !m->dc) { m->id=0; return 1; }
    if (!m->dc) return w_error(6);
    if (api==A_CloseMetaFile) { m->dc=0; return m->id; }
    if (api==A_GetObjectType) return OBJ_METADC;
    return record(m,api,a);
}
