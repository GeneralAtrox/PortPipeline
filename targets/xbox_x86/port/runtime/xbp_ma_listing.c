/* OptiMatch needs the title's twelve ordered attributes before a guest can
 * select a host. Carry the settings in the public name's unused 24 bytes.
 * Never publish XNet keys, guest pointers or file paths to the directory. */
#include "xbp_ma.h"
#include <wincrypt.h>
#include <stdlib.h>
#pragma comment(lib,"crypt32.lib")

/* Both peers have the same retail release. Use the sorted multiplayer
 * archive stems so repacking an XISO cannot change a mission's number. */
static char levels[64][48];
static unsigned count;

static int compare(const void *a, const void *b)
{
    return _stricmp(a,b);
}

static void catalog(void)
{
    XbpDiscEnt root, e;
    char name[256];
    if (count || !xbp_disc_find("",&root)) return;
    for (u32 i=0; count<XB_COUNT(levels) && xbp_disc_entry(&root,i,name,sizeof name,&e); ++i) {
        char *ext = strrchr(name,'.');
        if (e.dir || !ext || _stricmp(ext,".mgf") || !strchr(name,'_')) continue;
        *ext = 0;
        if (strlen(name)<sizeof levels[0]) strcpy_s(levels[count++],sizeof levels[0],name);
    }
    qsort(levels,count,sizeof levels[0],compare);
}

static void mission(char path[80], unsigned i)
{
    snprintf(path,80,"\\Multiplay\\%s.wdf",levels[i]);
}

/* One mission index, two 32-bit identifiers, two 16-bit limits and four
 * byte settings. Attribute 6 (capacity) is already in the listing. */
static const unsigned fields[] = {3,9,2,4,6,7,10,11};
static const unsigned widths[] = {4,4,2,2,1,1,1,1};

void ma_listing(char name[33])
{
    strcpy_s(name,33,ma_name);
    if (ma_host.count!=12 || strlen(name)!=8) return;
    catalog();
    for (unsigned i=0; i<count; ++i) {
        char path[80];
        mission(path,i);
        u32 len = ma_host.attr[1].hi, pos = ma_host.attr[1].lo;
        if (len!=2*strlen(path) || pos>sizeof ma_host.values-len) continue;
        char actual[80];
        for (u32 j=0; j<len/2; ++j) actual[j]=(char)ma_host.values[pos+2*j];
        actual[len/2]=0;
        if (_stricmp(path,actual)) continue;
        u8 data[17] = {(u8)i};
        unsigned off=1;
        for (unsigned j=0; j<XB_COUNT(fields); ++j) {
            memcpy(data+off,&ma_host.attr[fields[j]].lo,widths[j]);
            off+=widths[j];
        }
        char encoded[25];
        DWORD size=sizeof encoded;
        if (CryptBinaryToStringA(data,sizeof data,CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,encoded,&size))
            snprintf(name+8,25,".%.23s",encoded);
        return;
    }
}

static void string_attr(MaAdvert *ad, unsigned index, u32 pos, const char *s)
{
    ad->attr[index].id |= 0x100000;
    ad->attr[index].lo = pos;
    for (; *s && pos+2<=sizeof ad->values; ++s,pos+=2) ad->values[pos]=(u8)*s;
    ad->attr[index].hi = pos-ad->attr[index].lo;
}

int ma_directory_ad(MaRow *r, u64 nonce)
{
    NpMatchRoom *m=&r->match;
    if (!m->listed || m->used<1 || m->used>=m->max || m->max>8) return 0;
    if (strlen(m->name)!=32 || m->name[8]!='.') return 0;
    u8 data[17];
    DWORD size=sizeof data;
    char encoded[25];
    snprintf(encoded,sizeof encoded,"%.23s=",m->name+9);
    if (!CryptStringToBinaryA(encoded,24,CRYPT_STRING_BASE64,data,&size,NULL,NULL) || size!=sizeof data) return 0;
    catalog();
    if (data[0]>=count) return 0;
    MaAdvert *ad=&r->ad;
    memset(ad,0,sizeof *ad);
    /* The local XNet handle identifies this row. ma_select joins with
     * the original directory code and signals the host via np_match. */
    memcpy(ad->kid,&nonce,8);
    ad->kid[0]=(u8)((ad->kid[0]&63)|0x80);
    ma_addr(ad->addr,XB_HOST_IP+r->serial);
    ad->used=(u32)m->used;
    ad->max=(u32)m->max;
    ad->count=12;
    for (unsigned i=0; i<ad->count; ++i) ad->attr[i].id=i+1;
    unsigned off=1;
    for (unsigned j=0; j<XB_COUNT(fields); ++j) {
        memcpy(&ad->attr[fields[j]].lo,data+off,widths[j]);
        off+=widths[j];
    }
    ad->attr[5].lo=ad->max;
    char host[9], path[80];
    snprintf(host,sizeof host,"%.8s",m->name);
    mission(path,data[0]);
    string_attr(ad,0,0,host);
    string_attr(ad,1,32,path);
    string_attr(ad,8,192,strchr(levels[data[0]],'_')+1);
    return 1;
}
