#include "xb_net_internal.h"

static int matches(XbRoom *r, u32 ctx, u32 count, u32 synthetic)
{
    if (!count) return 1;
    if (synthetic) {
        /* A listed room can precede its first successful metadata probe.
         * Echo the requested contexts only in this search result. */
        memcpy(r->contexts,guest(ctx),8*count);
        r->nctx = (u8)count;
        return 1;
    }
    if (!r->nctx) return 1;
    for (u32 i = 0; i < count; ++i,ctx+=8) {
        if (rd32(ctx+4) == UINT32_MAX) continue;
        unsigned j = 0;
        while (j < r->nctx && memcmp(r->contexts[j],guest(ctx),4)) ++j;
        if (j == r->nctx) return 0;
        u32 value;
        memcpy(&value,r->contexts[j]+4,4);
        if (value != UINT32_MAX && _byteswap_ulong(value) != rd32(ctx+4)) return 0;
    }
    return 1;
}

u32 xb_search(u32 msg, u32 p)
{
    u32 offset = msg == 0x65 ? 36 : msg == 0x1b || msg == 0x60 ? 12 : 24;
    if (!valid(p,offset+8)) return ERROR_INVALID_PARAMETER;
    u32 size = rd32(p+offset), out = rd32(p+offset+4);
    u32 limit = msg == 0x1b ? 1 : rd32(p+(msg == 0x60 ? 4 : 8));
    if (limit > 32) limit = 32;
    if (!out || size < 8) {
        wr32(p+offset,8+limit*(92+16*32));
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (!valid(out,size)) return ERROR_INVALID_PARAMETER;
    u32 contexts = 0, nctx = 0;
    if (offset >= 24) {
        contexts = rd32(p+offset-4);
        /* XGI packs two WORD counts before the two pointers. Some
         * wrappers pass just a DWORD count and context pointer. */
        nctx = rd16(p+offset-10);
        if (!rd32(p+offset-12) && rd32(p+offset-8) <= 16) nctx = rd32(p+offset-8);
        if (nctx > 16 || (nctx && !valid(contexts,8*nctx))) return ERROR_INVALID_PARAMETER;
    }
    /* An empty result still names a readable, zeroed first entry: Too Human reads it without looking at the count. */
    memset(guest(out),0,size);
    wr32(out+4,out+8);
    XbRoom rooms[32];
    u32 synthetic;
    int n = xb_find_rooms(rooms,32,&synthetic);
    u32 count = 0, end = size & ~3u;
    for (int i = 0; i < n && count < limit; ++i) {
        XbRoom *r = rooms+i;
        if (!matches(r,contexts,nctx,synthetic & (1u<<i))) continue;
        if (msg == 0x1b && memcmp(guest(p+4),r->info,8)) continue;
        if (msg == 0x60) {
            u32 ids = rd32(p+8), k = 0;
            if (!valid(ids,limit*8)) return ERROR_INVALID_PARAMETER;
            while (k < limit && memcmp(guest(ids+8*k),r->info,8)) ++k;
            if (k == limit) continue;
        }
        u32 bytes = r->nprop*24u + r->nctx*8u;
        if (end < 8+92*(count+1)+bytes) {
            if (!count) { wr32(p+offset,100+bytes); return ERROR_INSUFFICIENT_BUFFER; }
            break;
        }
        u32 result = out+8+92*count++;
        memcpy(guest(result),r->info,XB_INFO);
        memcpy(guest(result+60),r->slots,16);
        wr32(result+76,r->nprop);
        wr32(result+80,r->nctx);
        end -= bytes;
        u32 props = out+end, ctx = props+24*r->nprop;
        wr32(result+84,r->nprop ? props : 0);
        wr32(result+88,r->nctx ? ctx : 0);
        memcpy(guest(props),r->properties,r->nprop*24u);
        memcpy(guest(ctx),r->contexts,r->nctx*8u);
    }
    wr32(out,count);
    port_log("XSession: search returned %u room(s)\n",count);
    return 0;
}
