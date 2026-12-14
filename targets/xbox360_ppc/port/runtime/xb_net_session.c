/* XGI request blocks are guest addresses, including the output pointers.
 * One advertised peer session per process. Stats handles are independent. */
#include "xb_net_internal.h"

SRWLOCK xb_room_lock = SRWLOCK_INIT;
XbAdvert xb_host, xb_remote;
static XbRoom metadata, invitation;
static u32 published;
static int accepted;

typedef struct {
    u32 token, flags, slots[2], used[2], state, count;
    u64 nonce;
    u8 info[XB_INFO];
    struct { u64 id; u32 index, reserved; } member[32];
} Session;
static Session sessions[16];

static void publish(Session *s)
{
    if (!published || s->token != published) return;
    xb_host.room = metadata;
    memcpy(xb_host.room.info,s->info,XB_INFO);
    u64 owner = _byteswap_uint64(xb_online_id);
    memcpy(xb_host.room.owner,&owner,8);
    for (unsigned i = 0; i < 2; ++i) {
        u32 open = _byteswap_ulong(s->slots[i]-s->used[i]), used = _byteswap_ulong(s->used[i]);
        memcpy(xb_host.room.slots+i*4,&open,4);
        memcpy(xb_host.room.slots+8+i*4,&used,4);
    }
}

static void withdraw(Session *s)
{
    if (s->token && s->token == published) {
        memset(&xb_host.room,0,sizeof xb_host.room);
        published = 0;
    }
}

void xb_net_closed(u32 token)
{
    AcquireSRWLockExclusive(&xb_room_lock);
    for (unsigned i = 0; i < XB_COUNT(sessions); ++i)
        if (sessions[i].token == token) {
            withdraw(sessions+i);
            memset(sessions+i,0,sizeof(Session));
        }
    ReleaseSRWLockExclusive(&xb_room_lock);
}

void xb_invite(const XbRoom *room)
{
    AcquireSRWLockExclusive(&xb_room_lock);
    if (!room) {
        memset(&invitation,0,sizeof invitation);
        accepted = 0;
        ReleaseSRWLockExclusive(&xb_room_lock);
        return;
    }
    int changed = memcmp(invitation.info,room->info,8) != 0;
    invitation = *room;
    if (changed) accepted = 1;
    ReleaseSRWLockExclusive(&xb_room_lock);
    if (changed) {
        port_log("XSession: posting XN_LIVE_INVITE_ACCEPTED for user 0\n");
        xb_net_notify(XB_INVITE,0);
    }
}

static u32 invite_info(u32 block, u32 args)
{
    /* LiveBase passes the task and an X_ARGUMENT_LIST as the two message
     * words. Older wrappers pass a {user, out} pair. */
    u32 out = 0;
    if (valid(args,0x204) && rd32(args+0x200) == 2) {
        u32 user = rd32(args+12);
        if (!valid(user,4) || rd32(user)) return ERROR_NO_SUCH_USER;
        out = rd32(args+28);
    } else if (valid(block,8) && !rd32(block)) out = rd32(block+4);
    if (!valid(out,84)) return ERROR_INVALID_PARAMETER;
    if (!accepted) return ERROR_NOT_FOUND;
    wr64(out,xb_online_id);
    memcpy(guest(out+8),invitation.owner,8);
    wr32(out+16,xb_title);
    memcpy(guest(out+20),invitation.info,XB_INFO);
    wr32(out+80,1);
    accepted = 0;
    return 0;
}

static u32 attributes(u32 msg, u32 p, u32 size)
{
    u32 at = p + (size && size <= (msg == 6 ? 16u : 20u) ? 8 : 16);
    int get = msg == 0x41, context = get ? rd32(p+16) != 0 : msg == 6;
    u32 dest = get ? rd32(p+(context ? 16 : 24)) : at;
    u32 width = context ? 8 : 24;
    u8 *list = context ? (u8 *)metadata.contexts : (u8 *)metadata.properties;
    u8 *count = context ? &metadata.nctx : &metadata.nprop;
    if (!valid(dest,get ? width : 8)) return ERROR_INVALID_PARAMETER;
    unsigned i = 0;
    while (i < *count && memcmp(list+width*i,guest(dest),4)) ++i;
    if (get) {
        if (i == *count) return ERROR_NOT_FOUND;
        memcpy(guest(dest),list+width*i,width);
    } else if (i < 16) {
        u8 *entry = list+width*i;
        if (context) memcpy(entry,guest(at),8);
        else {
            u32 n = rd32(at+4), value = rd32(at+8), type = rd32(at)>>28;
            /* Only scalar values may cross the wire. */
            if (!n || n > 8 || type == 4 || type == 6 || !valid(value,n)) return 0;
            memset(entry,0,width);
            memcpy(entry,guest(at),4);
            entry[8] = (u8)type;
            memcpy(entry+16,guest(value),n);
        }
        if (i == *count) ++*count;
        for (i = 0; published && i < XB_COUNT(sessions); ++i) publish(sessions+i);
    }
    return 0;
}

static u32 search(u32 msg, u32 p)
{
    u32 offset = msg == 0x65 ? 36 : msg == 0x1b || msg == 0x60 ? 12 : 24;
    u32 size = rd32(p+offset), out = rd32(p+offset+4);
    u32 limit = msg == 0x1b ? 1 : rd32(p+(msg == 0x60 ? 4 : 8));
    if (limit > 32) limit = 32;
    if (!out || size < 8) {
        wr32(p+offset,8+limit*(92+16*32));
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (!valid(out,size)) return ERROR_INVALID_PARAMETER;
    XbRoom rooms[32];
    int n = xb_find_rooms(rooms,32);
    u32 count = 0, end = size & ~3u;
    for (int i = 0; i < n && count < limit; ++i) {
        const XbRoom *r = rooms+i;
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
    wr32(out+4,count ? out+8 : 0);
    port_log("XSession: search returned %u room(s)\n",count);
    return 0;
}

static u32 details(Session *s, u32 p)
{
    u32 n = rd32(p+4), out = rd32(p+8), need = 128+16*s->count;
    if (!out || n < need) { wr32(p+4,need); return ERROR_INSUFFICIENT_BUFFER; }
    if (!valid(out,need)) return ERROR_INVALID_PARAMETER;
    memset(guest(out),0,need);
    wr32(out,s->flags & 1 ? 0 : 0xff);
    wr32(out+12,s->flags);
    for (unsigned i = 0; i < 2; ++i) {
        wr32(out+16+i*4,s->slots[i]);
        wr32(out+24+i*4,s->slots[i]-s->used[i]);
    }
    wr32(out+32,s->count);
    wr32(out+36,s->count);
    wr32(out+40,s->state);
    wr64(out+48,s->nonce);
    memcpy(guest(out+56),s->info,XB_INFO);
    memcpy(guest(out+116),s->info,8);
    wr32(out+124,s->count ? out+128 : 0);
    for (unsigned i = 0; i < s->count; ++i) {
        wr64(out+128+i*16,s->member[i].id);
        wr32(out+136+i*16,s->member[i].index);
        wr32(out+140+i*16,s->member[i].reserved);
    }
    return 0;
}

static u32 members(Session *s, u32 p, int join)
{
    u32 n = rd32(p+4), ids = rd32(p+8), users = rd32(p+12), priv = join ? rd32(p+16) : 0;
    if (n > 32 || (priv && !valid(priv,4*n)) ||
        !(ids ? valid(ids,8*n) : valid(users,4*n))) return ERROR_INVALID_PARAMETER;
    Session copy = *s;
    for (u32 i = 0; i < n; ++i) {
        u64 id = ids ? rd64(ids+i*8) : xb_online_id;
        unsigned j = 0;
        while (j < copy.count && copy.member[j].id != id) ++j;
        if (join && j == copy.count) {
            unsigned k = ((priv && rd32(priv+i*4)) || !copy.slots[0]) && copy.used[1] < copy.slots[1];
            if (j == 32 || copy.used[k] >= copy.slots[k]) return ERROR_NOT_ENOUGH_QUOTA;
            copy.member[j].id = id;
            copy.member[j].index = ids ? UINT32_MAX : rd32(users+i*4);
            copy.member[j].reserved = k;
            ++copy.used[k];
            ++copy.count;
        } else if (!join && j < copy.count) {
            --copy.used[copy.member[j].reserved];
            copy.member[j] = copy.member[--copy.count];
        }
    }
    *s = copy;
    publish(s);
    return 0;
}

static u32 operate(Session *s, u32 msg, u32 p)
{
    switch (msg) {
    case 0x10: case 0x1e: {
        int create = msg == 0x10;
        u32 info = rd32(p+(create ? 20 : 4));
        if (!valid(info,XB_INFO)) return ERROR_INVALID_PARAMETER;
        if (create) {
            s->flags = rd32(p+4);
            s->slots[0] = rd32(p+8);
            s->slots[1] = rd32(p+12);
        } else if (rd32(p+8) == 0) s->flags |= 1;
        else { withdraw(s); s->flags &= ~1u; }
        if (s->flags & 1) {
            if (xb_key(info,info+44,(s->flags & 0x1e) != 0)) return ERROR_GEN_FAILURE;
            xb_address(info+8,xb_ip);
            s->nonce = rd64(info+44);
            if (create && rd32(p+24)) wr64(rd32(p+24),s->nonce);
            if (s->flags & 0x28) published = s->token;
        } else if (create && rd32(p+24)) s->nonce = rd64(rd32(p+24));
        memcpy(s->info,guest(info),XB_INFO);
        port_log("XSession: %s %016llx flags %08x\n",create ? "create" : "migrate",rd64(info),s->flags);
        break;
    }
    case 0x11: withdraw(s); s->state = 4; return 0;
    case 0x12: case 0x13: return members(s,p,msg == 0x12);
    case 0x14: s->state = 2; break;
    case 0x15: s->state = 3; break;
    case 0x18:
        if (rd32(p+8) < s->used[0] || rd32(p+12) < s->used[1]) return ERROR_INVALID_PARAMETER;
        s->flags = (s->flags & 1) | (rd32(p+4) & ~1u);
        s->slots[0] = rd32(p+8);
        s->slots[1] = rd32(p+12);
        break;
    case 0x1d: return details(s,p);
    default: return ERROR_NOT_SUPPORTED;
    }
    publish(s);
    return 0;
}

static u32 dispatch(unsigned ord, u32 msg, u32 p, u32 len)
{
    if (ord == 790) {
        if (!valid(p,4)) return ERROR_INVALID_PARAMETER;
        for (unsigned i = 0; i < XB_COUNT(sessions); ++i)
            if (!sessions[i].token) {
                HANDLE h = CreateEventA(NULL,TRUE,FALSE,NULL);
                if (!h) return ERROR_NOT_ENOUGH_MEMORY;
                sessions[i].token = xb_net_token(h);
                wr32(p,sessions[i].token);
                return 0;
            }
        return ERROR_TOO_MANY_OPEN_FILES;
    }
    if (ord == 791) {
        if (!valid(len,4)) return ERROR_INVALID_PARAMETER;
        for (unsigned i = 0; i < XB_COUNT(sessions); ++i)
            if (p && sessions[i].token == p) { wr32(len,p); return 0; }
        return ERROR_INVALID_HANDLE;
    }
    switch (msg) {
    case 0x58003: return 0;
    case 0x58004: case 0x58006: if (p) wr32(p,1); return 0;
    case 0x58023: return invite_info(p,len);
    case 6: case 7: case 0x41: return attributes(msg,p,len);
    case 0x19:
        if (!rd32(p+4)) return ERROR_INVALID_PARAMETER;
        memcpy(guest(rd32(p+4)),invitation.info,XB_INFO);
        return 0;
    case 0x1a: case 0x1f: case 0x20: case 0x25: case 0x26: return 0;
    }
    for (unsigned i = 0; i < XB_COUNT(sessions); ++i)
        if (sessions[i].token && sessions[i].token == rd32(p)) return operate(sessions+i,msg,p);
    return ERROR_INVALID_HANDLE;
}

int xb_session(unsigned ord, const TcArgs *a, u64 *result)
{
    int async = ord == 503 || ord == 508;
    u32 msg = arg(a,1), p = arg(a,async ? 3 : 2), len = arg(a,async ? 4 : 3);
    if (ord == 790 || ord == 791) p = arg(a,0), len = arg(a,1), msg = 0;
    else {
        if (!async && ord != 500 && ord != 502) return 0;
        if (arg(a,0) == 0xfb && (msg >> 16) == 11) {
            msg &= 0xffff;
            if (msg != 6 && msg != 7 && msg != 0x41 && msg != 0x60 && msg != 0x65 &&
                msg != 0x25 && msg != 0x26 && (msg < 0x10 || msg > 0x20)) return 0;
        } else if (arg(a,0) != 0xfc || (msg != 0x58003 && msg != 0x58004 &&
                   msg != 0x58006 && msg != 0x58023)) return 0;
    }
    u32 rc;
    if (msg && msg < 0x58000 && !valid(p,len && len < 128 ? len : 4)) {
        *result = ERROR_INVALID_PARAMETER;
        return 1;
    }
    if (msg == 0x16 || msg == 0x1c || msg == 0x1b || msg == 0x60 || msg == 0x65)
        rc = search(msg,p);
    else {
        AcquireSRWLockExclusive(&xb_room_lock);
        rc = dispatch(ord,msg,p,len);
        ReleaseSRWLockExclusive(&xb_room_lock);
    }
    if (async && arg(a,2)) rc = xb_overlapped_finish(arg(a,2),rc,0);
    *result = XB_STATUS(rc);
    return 1;
}
