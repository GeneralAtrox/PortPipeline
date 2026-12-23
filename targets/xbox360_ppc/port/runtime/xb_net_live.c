#include "xb_net_internal.h"

static u32 stats(u32 p)
{
    if (!valid(p,28)) return ERROR_INVALID_PARAMETER;
    u32 count = rd32(p+12), specs = rd32(p+16), out = rd32(p+24);
    if (count > 64 || (specs && !valid(specs,count*0x88))) return ERROR_INVALID_PARAMETER;
    u32 need = 8+16*count, size = rd32(p+20);
    if (!out || size < need) {
        wr32(p+20,need);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (!valid(out,need)) return ERROR_INVALID_PARAMETER;
    /* All of the caller's buffer, so the first view reads as zeros even when there is none. */
    memset(guest(out),0,valid(out,size) ? size : need);
    wr32(out,count);
    wr32(out+4,out+8);
    if (specs) for (u32 i = 0; i < count; ++i) wr32(out+8+16*i,rd32(specs+0x88*i));
    return 0;
}

/* The X_ARGUMENT_LIST entries hold guest addresses in the low halves
 * of 64-bit values. The response is packed (WORD, pointer, HRESULTs). */
static u32 verify(u32 p, u32 args)
{
    u32 count, out, size;
    if (!p && !args) return 0;
    if (valid(args,0x204) && rd32(args+512) >= 6 && rd32(args+512) <= 32) {
        u32 n = rd32(args+44), bytes = rd32(args+76);
        if (!valid(n,4) || !valid(bytes,4)) return ERROR_INVALID_PARAMETER;
        count = rd32(n);
        size = rd32(bytes);
        out = rd32(args+92);
    } else {
        /* StartIORequest passes a pointer to the marshalled Live task. */
        if (!valid(p,4)) return ERROR_INVALID_PARAMETER;
        u32 task = rd32(p);
        if (!valid(task,52)) return ERROR_INVALID_PARAMETER;
        if (rd32(task) != 0x801) return 0;
        u32 request = rd32(task+24);
        if (!valid(request,12) || rd32(task+28) < 12) return ERROR_INVALID_PARAMETER;
        count = rd16(request+10);
        if (count > 0xff && !(count & 0xff)) count >>= 8;
        out = rd32(task+44);
        size = rd32(task+48);
    }
    if (count > 65535 || size < 6+4*count || !valid(out,6+4*count)) return ERROR_INVALID_PARAMETER;
    wr16(out,(u16)count);
    wr32(out+2,out+6);
    memset(guest(out+6),0,count*4);
    return 0;
}

u32 xb_live_request(u32 msg, u32 p, u32 len)
{
    if (msg == 0x21) return stats(p);
    if (msg == 0x5801e) return verify(p,len);
    if (msg == 0x58020) {
        if (valid(p,4)) wr32(p,0);
        return 0;
    }
    if (!valid(p,4)) return ERROR_INVALID_PARAMETER;
    /* Some LiveBase wrappers use this message for mute-list queries
     * (user, XUID, BOOL*). Never treat a user index as a pointer. */
    u32 out = rd32(p);
    if (out <= 3 && valid(len,4)) wr32(len,0);
    else if (valid(out,4)) wr32(out,1);
    else return ERROR_INVALID_PARAMETER;
    return 0;
}
