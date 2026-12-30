/* Only authenticated, flat-file ISO9660/Joliet editions. Never materialize
 * names from the disc. Only profile paths can become output filenames. */
#include "w32_setup.h"

typedef struct { const PcFile *file; uint64_t offset; int found; } Member;
typedef struct {
    FILE *fp;
    uint64_t length;
    int joliet;
    u32 budget,count;
    Member *items;
} Disc;

static int both(const u8 *p,u32 *v)
{
    u32 big;
    memcpy(v,p,4);
    memcpy(&big,p+4,4);
    return *v==_byteswap_ulong(big);
}

static int extent(Disc *d,const u8 *row,uint64_t *offset,u32 *bytes)
{
    u32 sector;
    if (row[0]<34 || row[1] || (row[25]&0x84) || row[26] || row[27] ||
        !both(row+2,&sector) || !both(row+10,bytes)) return 0;
    *offset=(uint64_t)sector*2048;
    return *offset+*bytes<=d->length;
}

static int name_of(const u8 *p,int n,int wide,char *dst)
{
    if (!n || (wide && (n&1))) return 0;
    char *q=dst;
    for (int i=0;i<n;i++) {
        if (wide && p[i++]) return 0;
        u8 c=p[i];
        if (c<32 || c>=127 || strchr("\\/:*?\"<>|",c)) return 0;
        *q++=(char)c;
    }
    *q=0;
    if (q-dst>=2 && !strcmp(q-2,";1")) { q-=2; *q=0; }
    if (q>dst && q[-1]=='.') *--q=0;
    return q>dst && q[-1]!=' ' && q[-1]!='.' && !strchr(dst,';');
}

static const char *relative(const Member *m) { return strchr(m->file->path,'/')+1; }
static int order(const void *a,const void *b) { return _stricmp(relative(a),relative(b)); }

static int scan(Disc *d,const u8 *entry,const char *parent,const char *prefix,u32 depth)
{
    uint64_t offset;
    u32 bytes;
    if (depth>48 || !extent(d,entry,&offset,&bytes) || !(entry[25]&2) || !bytes || bytes>0x4000000) return 5;
    for (u32 pos=0;pos<bytes;pos+=2048) {
        u8 data[2048];
        u32 n=bytes-pos<2048 ? bytes-pos : 2048;
        if (_fseeki64(d->fp,(__int64)(offset+pos),SEEK_SET) || fread(data,1,n,d->fp)!=n) return 4;
        for (u32 k=0;k<n && data[k];k+=data[k]) {
            u8 *row=data+k;
            if (!d->budget-- || row[0]>n-k || row[0]<34 || row[32]>row[0]-33) return 5;
            if (row[32]==1 && row[33]<=1) continue;
            char name[256],path[MAX_PATH];
            if (!name_of(row+33,row[32],d->joliet,name) ||
                snprintf(path,sizeof path,"%s%s%s",parent,*parent ? "/" : "",name)>=MAX_PATH) return 5;
            if (row[25]&2) {
                int code=scan(d,row,path,prefix,depth+1);
                if (code) return code;
                continue;
            }
            size_t len=strlen(prefix);
            if (len && (_strnicmp(path,prefix,len) || path[len]!='/')) continue;
            const char *key=path+len+(len!=0);
            u32 lo=0,hi=d->count;
            while (lo<hi) {
                u32 mid=(lo+hi)/2;
                if (_stricmp(relative(d->items+mid),key)<0) lo=mid+1; else hi=mid;
            }
            if (lo==d->count || _stricmp(relative(d->items+lo),key)) continue;
            Member *m=d->items+lo;
            u32 size;
            if (m->found || !extent(d,row,&m->offset,&size) || m->file->length!=size) return 5;
            m->found=1;
        }
    }
    return 0;
}

static int locate(Disc *d,const char *prefix)
{
    u8 root[34]={0};
    for (unsigned i=16;i<80;i++) {
        u8 desc[2048];
        if (fseek(d->fp,(long)(2048*i),SEEK_SET) || fread(desc,1,2048,d->fp)!=2048) return 4;
        if (memcmp(desc+1,"CD001\1",6)) return 5;
        if (desc[0]==255) return scan(d,root,"",prefix,0);
        int wide=desc[0]==2 && !memcmp(desc+88,"%/",2) && desc[90] && strchr("@CE",desc[90]);
        if (!wide && (desc[0]!=1 || d->joliet)) continue;
        if (memcmp(desc+128,"\0\x08\x08\0",4) || desc[156]!=34) return 5;
        d->joliet=wide;
        memcpy(root,desc+156,34);
    }
    return 5;
}

int pc_extract(const char *path,const PcFile *iso,const char *dst,int disc)
{
    Disc d={0};
    d.length=iso->length;
    d.budget=1000000;
    if (fopen_s(&d.fp,path,"rb")) return 4;
    d.items=calloc(pc_profile.count,sizeof *d.items);
    if (!d.items) { fclose(d.fp); return 1; }
    for (u32 i=0;i<pc_profile.count;i++) {
        const PcFile *f=pc_profile.files+i;
        if ((*f->path=='d')==disc) d.items[d.count++].file=f;
    }
    qsort(d.items,d.count,sizeof *d.items,order);
    int code=locate(&d,iso->path);
    fclose(d.fp);
    for (u32 i=0;!code && i<d.count;i++) {
        Member *m=d.items+i;
        code=m->found ? pc_copy(path,dst,m->file,m->offset,1) : 4;
    }
    free(d.items);
    return code;
}
