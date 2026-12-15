/* XDK 4831 layouts. Keep results in guest memory until the next request. */
#include "xbp_ma.h"
#include <bcrypt.h>

enum { LOGIN=0x4d4101, CHANGE, SEARCH, ROW_SIZE=1024, USER_SIZE=112 };
static u32 work, limit, find_id[2];
static u8 registered[8];
static MaRow results[NP_MATCH_ROOMS];
static u32 rows;

void ma_live_reset(void)
{
    if (work) xbp_free(work);
    work = rows = 0;
    memset(&ma_host,0,sizeof ma_host);
}

static void users(u32 out, u32 count)
{
    ma_zero(out,USER_SIZE*count);
    wr32(out,xb_ip);
    wr32(out+4,0x00090000);
    ma_write(out+12,ma_name,16);
}

static u32 task(u32 out, u32 event, u32 id)
{
    if (!out) return (u32)E_INVALIDARG;
    wr32(out,id);
    if (event) xbp_event_signal(event);
    return 0;
}

static void new_key(int live)
{
    BCryptGenRandom(NULL,ma_host.kid,8,BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    BCryptGenRandom(NULL,ma_host.key,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    ma_host.kid[0] = (u8)((ma_host.kid[0]&63) | (live ? 0x80 : 0));
    ma_addr(ma_host.addr,xb_ip);
}

static u32 change(const u32 *a, int create)
{
    if (create) new_key(1);
    /* Game slot groups +254/+255 and +258/+259 are filled/free.
     * Transfer any private capacity to the public pool. */
    u32 used = a[0]+a[2], max = used+a[1]+a[3];
    ma_host.used = !used ? 1 : used>8 ? 8 : used;
    ma_host.max = !max || max>8 ? 8 : max;
    ma_host.count = a[4] > 32 ? 32 : a[4];
    u32 pos = 0;
    memset(ma_host.values,0,sizeof ma_host.values);
    for (u32 i=0; i<ma_host.count; ++i) {
        u32 p = a[5]+16*i;
        u32 id = rd32(p);
        ma_host.attr[i].id = id;
        /* Never publish an XBE pointer as an attribute. */
        u32 type = id & 0xf00000;
        if (type) {
            /* The staging menu resolves the original UTF-16 mission name
             * into the level database. Room names and missions differ. */
            u32 ptr = rd32(p+8), len = 0;
            u32 left = (u32)sizeof ma_host.values-pos;
            if (ptr && type==0x100000) {
                while (len+2<=left && rd16(ptr+len)) len+=2;
            } else if (ptr && type==0x200000 && rd32(p+12)<=left) len=rd32(p+12);
            ma_host.attr[i].lo = pos;
            ma_host.attr[i].hi = len;
            if (len) ma_read(ma_host.values+pos,ptr,len);
            pos += len;
        } else {
            ma_host.attr[i].lo = rd32(p+8);
            ma_host.attr[i].hi = rd32(p+12);
        }
    }
    if (!ma_publish()) return (u32)E_FAIL;
    return task(a[7],a[6],CHANGE);
}

static u32 search_results(u32 out, u32 count)
{
    u32 table = work+0x400;
    rows = 0;
    for (int i=0; i<ma_count && rows<limit; ++i) {
        MaRow *r = ma_rows+i;
        MaAdvert *ad = &r->ad;
        if (!r->valid || ad->used >= ad->max) continue;
        if ((find_id[0] || find_id[1]) && memcmp(find_id,ad->kid,8)) continue;
        u32 p = work+0x1000+rows*ROW_SIZE;
        wr32(table+4*rows,p);
        results[rows++] = *r;
        ma_zero(p,ROW_SIZE);
        ma_write(p+4,ad->kid,8);
        ma_write(p+12,ad->addr,36);
        ma_write(p+48,ad->key,16);
        wr32(p+64,ad->max-ad->used);
        wr32(p+72,ad->used);
        wr32(p+80,ad->count);
        u32 pos = 84+ad->count*4;
        for (u32 j=0; j<ad->count; ++j) {
            wr32(p+84+4*j,pos);
            wr32(p+pos,ad->attr[j].id & 0xf00000);
            wr32(p+pos+4,ad->attr[j].lo);
            wr32(p+pos+8,ad->attr[j].hi);
            pos += 12;
        }
        wr32(p,pos);
    }
    wr32(out,table);
    wr32(count,rows);
    return 0;
}

static u32 parse(const u32 *a)
{
    u32 index = (a[0]-work-0x1000)/ROW_SIZE;
    if (index>=rows || a[1]>64) return (u32)E_INVALIDARG;
    MaRow *r = results+index;
    u32 d = a[3];
    for (u32 j=0; j<a[1]; ++j) {
        u32 type = rd32(a[2]+j*8), n = rd32(a[2]+j*8+4);
        if (n>4096) return (u32)E_INVALIDARG;
        if (j>=r->ad.count) break;
        u32 offset = r->ad.attr[j].lo, size = r->ad.attr[j].hi;
        if (type && (offset>sizeof r->ad.values || size>sizeof r->ad.values-offset)) return (u32)E_FAIL;
        if (type==0) {
            wr32(d,r->ad.attr[j].lo);
            wr32(d+4,r->ad.attr[j].hi);
        } else if (type==0x100000) {
            ma_zero(d,n);
            if (n>=2) ma_write(d,r->ad.values+offset,(size<n ? size : n-2)&~1u);
        } else if (type==0x200000) {
            if (size>n) return (u32)E_FAIL;
            wr16(d,size);
            ma_write(d+2,r->ad.values+offset,size);
            d+=2;
        }
        d+=n;
    }
    return 0;
}

static u32 qos(const u32 *a)
{
    if (!a[11] || a[0]>NP_MATCH_ROOMS) return WSAEINVAL;
    u32 q = work+0x9000;
    ma_zero(q,0x1000);
    wr32(q,a[0]);
    for (u32 i=0; i<a[0]; ++i) {
        u32 p = q+8+i*24;
        wr8(p,1);
        u8 kid[8];
        if (!a[2] || !rd32(a[2]+4*i)) continue;
        ma_read(kid,rd32(a[2]+4*i),8);
        for (int j=0; j<ma_count; ++j) {
            MaRow *r = ma_rows+j;
            if (!r->valid || memcmp(r->ad.kid,kid,8)) continue;
            u32 data = q+0x400+i*64;
            wr8(p,3 | (r->ad.qos_size ? 8 : 0));
            wr16(p+2,1);
            wr16(p+4,1);
            wr16(p+6,r->ad.qos_size);
            wr32(p+8,data);
            ma_write(data,r->ad.qos,r->ad.qos_size);
            wr16(p+12,r->ms>0 ? (u32)r->ms : 1);
            wr16(p+14,rd16(p+12));
            wr32(p+16,1000000);
            wr32(p+20,1000000);
            break;
        }
    }
    wr32(a[11],q);
    if (a[10]) xbp_event_signal(a[10]);
    return 0;
}

u32 ma_live_call(u32 fn, const u32 *a)
{
    if (!work) {
        u32 phys = xbp_alloc(0xa000,4096,0,XBP_KRES,1);
        if (phys==~0u) return (u32)E_OUTOFMEMORY;
        work = XBP_KSEG|phys;
        ma_zero(work,0xa000);
        users(work,4);
    }
    switch (fn) {
    case 0x16000: return 7;
    case 0x238673: /* XOnlineFriendsGetAcceptedGameInvite. No pending invitation. */
        ma_zero(a[0],156);
        return (u32)E_FAIL;
    case 0x238476: users(a[0],1); wr32(a[1],1); return 0;
    case 0x238481: users(work,4); return task(a[4],a[3],LOGIN);
    case 0x238460:
        if (a[0]==LOGIN) return 0x1510f0;
        if (a[0]==SEARCH && !ma_scanned()) return 0;
        return 0x151000;
    case 0x23849b: return work;
    case 0x2384a6:
        if (a[1]) { ma_zero(a[1],16); wr32(a[1],a[0]); }
        return 0;
    case 0x2384b1: ma_zero(a[0],500); users(a[0]+4,4); return 0;
    case 0x2384bc: users(a[1],4); wr32(a[3],0); return 0;
    case 0x2384d2: return change(a,1);
    case 0x2384e1: return change(a+2,0);
    case 0x238511:
        ma_write(a[1],ma_host.kid,8);
        ma_write(a[2],ma_host.key,16);
        return 0;
    case 0x23851c: ma_leave(); return task(a[3],a[2],CHANGE);
    case 0x23853a:
        memcpy(find_id,a,8);
        limit = 1;
        ma_scan();
        return task(a[3],a[2],SEARCH);
    case 0x238558:
        find_id[0] = find_id[1] = 0;
        limit = a[1] > NP_MATCH_ROOMS ? NP_MATCH_ROOMS : a[1];
        ma_scan();
        return task(a[6],a[5],SEARCH);
    case 0x238567: return search_results(a[1],a[2]);
    case 0x238572: return parse(a);
    case 0x23857d: return a[0]*ROW_SIZE;
    case 0x251222: {
        u8 random[256];
        if (a[1]>sizeof random) return WSAEINVAL;
        BCryptGenRandom(NULL,random,a[1],BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        ma_write(a[0],random,a[1]);
        return 0;
    }
    case 0x25122d:
        new_key(0);
        ma_write(a[0],ma_host.kid,8);
        ma_write(a[1],ma_host.key,16);
        ma_host.used=1;
        ma_host.max=8;
        ma_host.count=0;
        return ma_publish() ? 0 : WSAENETDOWN;
    case 0x251238: ma_read(registered,a[0],8); return 0;
    case 0x251243: ma_leave(); return 0;
    case 0x25124e: {
        u8 kid[8];
        ma_read(kid,a[1],8);
        u32 ip = ntohl(rd32(a[0]));
        if (ip!=xb_ip && !ma_active()) {
            if (!ma_select(ip,kid)) return WSAEHOSTUNREACH;
            ip = XB_HOST_IP;
        }
        wr32(a[2],htonl(ip));
        return 0;
    }
    case 0x2513e4:
    case 0x2512bd: {
        u8 addr[36];
        int local = fn==0x2512bd;
        ma_addr(addr,local ? xb_ip : ntohl(a[0]));
        ma_write(local ? a[0] : a[1],addr,sizeof addr);
        if (!local && a[2]) ma_write(a[2],registered,8);
        return local ? 0x44 : 0;
    }
    case 0x251287:
        if (a[1] && a[2]<=sizeof ma_host.qos) {
            ma_host.qos_size=a[2];
            ma_read(ma_host.qos,a[1],a[2]);
            ma_refresh();
        }
        return 0;
    case 0x251296: return qos(a);
    case 0x238965: ma_leave(); return 0;
    default: return 0;
    }
}
