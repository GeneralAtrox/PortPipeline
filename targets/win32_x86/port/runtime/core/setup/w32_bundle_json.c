/* json.dumps(..., sort_keys=True). The ordinary catalog path drops raw
 * offsets and entropy. TLS, delay, data-export and resource workspaces keep both. */
#include "w32_pe.h"
#include <stdarg.h>

typedef struct { char *p; size_t cap,n; int failed; } JsonOut;
static void put(JsonOut *j,const char *fmt,...)
{
    if (j->failed) return;
    va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(j->p+j->n,j->cap-j->n,fmt,ap);
    va_end(ap);
    if (n<0 || (size_t)n>=j->cap-j->n) j->failed=1;
    else j->n+=(size_t)n;
}

static void quote(JsonOut *j,const char *s)
{
    if (!s) { put(j,"null"); return; }
    put(j,"\"");
    for (;*s;s++) {
        int c=(u8)*s;
        const char *esc="\b\f\n\r\t",*p=strchr(esc,c);
        if (p) put(j,"\\%c","bfnrt"[p-esc]);
        else if (c=='"' || c=='\\') put(j,"\\%c",c);
        else if (c<32 || c>=127) put(j,"\\u%04x",c);
        else put(j,"%c",c);
    }
    put(j,"\"");
}

static void numbers(JsonOut *j,const u32 *values,u32 n)
{
    put(j,"[");
    for (u32 i=0;i<n;i++) put(j,"%s%u",i ? ", " : "",values[i]);
    put(j,"]");
}

static void imports(JsonOut *j,PcModule *m)
{
    for (u32 i=0;i<m->rec.count;i++) {
        PcImport *r=m->imports+i;
        put(j,"%s{",m->rec.first+i ? ", " : "");
        if (r->delay) put(j,"\"attrs\": %u, ",r->attrs);
        if (r->data) put(j,"\"data_va\": %u, ",r->data);
        put(j,"\"delay\": %s, \"dll\": ",r->delay ? "true" : "false");
        quote(j,r->dll);
        if (r->delay) put(j,", \"hmod\": %u",r->hmod);
        put(j,", \"name\": ");
        quote(j,r->name);
        put(j,", \"ordinal\": ");
        if (r->name) put(j,"null"); else put(j,"%u",r->ordinal);
        put(j,", \"slot\": %u",r->slot);
        if (r->delay) put(j,", \"thunk\": %u",r->thunk);
        put(j,"}");
    }
}

static void sections(JsonOut *j,PcModule *m)
{
    int code=0;
    for (u32 i=0;i<m->sections;i++) code|=m->section[i].code;
    int full=!code || m->dir[9].Size || m->dir[13].Size || m->code_exports<m->rec.exports;
    for (u32 i=0;i<m->sections;i++) {
        PcSection *s=m->section+i;
        put(j,"%s{\"code\": %s",i ? ", " : "",s->code ? "true" : "false");
        if (full && s->entropy!=-1) {
            int e=s->entropy;
            if (e<0) put(j,", \"entropy\": -0.0");
            else if (e%10) put(j,", \"entropy\": %d.%02d",e/100,e%100);
            else put(j,", \"entropy\": %d.%d",e/100,e%100/10);
        }
        put(j,", \"flags\": %u, \"name\": ",s->flags);
        quote(j,s->name);
        if (full) put(j,", \"raw\": %u",s->raw);
        put(j,", \"rawsize\": %u, \"va\": %u, \"vsize\": %u}",s->bytes,s->rva+m->rec.base,s->size);
    }
}

static void module(JsonOut *j,PcModule *m,u32 id)
{
    WModule *r=&m->rec;
    put(j,"%s{\"base\": %u, \"count\": %u, \"dependencies\": ",id ? ", " : "",r->base,r->count);
    u32 deps[32],n=0;
    for (u32 i=0;i<32;i++) if (r->dependencies&(1u<<i)) deps[n++]=i;
    numbers(j,deps,n);
    put(j,", \"entry\": %u, \"exports\": [",r->entry);
    for (u32 i=0;i<r->exports;i++) {
        WExport *e=m->exports+i;
        put(j,"%s{%s\"name\": ",i ? ", " : "",i>=m->code_exports ? "\"data\": true, " : "");
        quote(j,e->name);
        put(j,", \"ordinal\": %u, \"rva\": %u}",e->ordinal,e->rva);
    }
    put(j,"], \"first\": %u, \"highlow\": ",r->first);
    numbers(j,m->sites,m->nsites);
    put(j,", \"id\": %u, \"mapped\": \"%s\", \"media\": ",id,r->mapped);
    quote(j,r->name);
    put(j,", \"path\": ");
    quote(j,w_basename(r->name));
    put(j,", \"preferred\": %u, \"sections\": [",r->preferred);
    sections(j,m);
    put(j,"], \"sha256\": \"%s\", \"size\": %u, \"tls\": ",r->sha,r->size);
    if (!m->dir[9].Size) put(j,"null");
    else {
        put(j,"{\"callbacks\": ");
        numbers(j,m->calls,m->ncalls);
        put(j,", \"end\": %u, \"fields\": ",m->tls[1]);
        numbers(j,m->tls,6);
        put(j,", \"index\": %u, \"start\": %u, \"zero\": %u}",m->tls[2],m->tls[0],m->tls[4]);
    }
    put(j,"}");
}

int pc_json(PcModule *modules,char *dst,size_t cap,size_t *length)
{
    JsonOut j={dst,cap,0,0};
    put(&j,"{\"imports\": [");
    for (u32 i=0;i<pc_profile.modules;i++) imports(&j,modules+i);
    put(&j,"], \"modules\": [");
    for (u32 i=0;i<pc_profile.modules;i++) module(&j,modules+i,i);
    put(&j,"]}");
    *length=j.n;
    return !j.failed;
}
