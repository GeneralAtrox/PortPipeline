#include <math.h>
#include "w32_packs.h"
#include "audio_out.h"
#define INVALID 0x80070057u

u32 w_stride(WObject *o) { return o->audio.channels*(o->audio.bits/8); }

int w_format(WObject *o,u32 p)
{
    if (!p || rd16(p)!=1) return 0;
    u32 rate=rd32(p+4),channels=rd16(p+2),bits=rd16(p+14);
    if (rate<1000 || rate>192000 || !channels || channels>2 || (bits!=8 && bits!=16) ||
        channels*bits/8!=rd16(p+12)) return 0;
    if (o->flags&1) {
        w_mix_format(rate,channels,bits);
        o->audio.cursor=o->audio.fraction=0;
        memset(w_ptr(o->data,o->bytes,1),bits==8 ? 128 : 0,o->bytes);
    }
    o->audio.channels=channels; o->audio.bits=bits; o->audio.original=o->audio.rate=rate;
    return 1;
}

/* Both queries expose the same block-aligned, 10 ms write lead. */
static u32 write_cursor(WObject *o)
{
    return o->bytes ? (o->audio.cursor+o->audio.rate/100*w_stride(o))%o->bytes : 0;
}

static u32 lock(WObject *o,const u32 *a)
{
    u32 off=(a[7]&1) ? write_cursor(o) : a[1];
    u32 n=(a[7]&2) ? o->bytes : a[2];
    if ((a[7]&~3u) || o->locked || !w_span(a[3],4,1) || !w_span(a[4],4,1) || off>=o->bytes || !n || n>o->bytes) return INVALID;
    u32 first=n<o->bytes-off ? n : o->bytes-off;
    if ((first<n && (!a[5] || !a[6])) || (a[5] && !w_span(a[5],4,1)) ||
        (a[6] && !w_span(a[6],4,1))) return INVALID;
    wr32(a[3],o->data+off); wr32(a[4],first);
    if (a[5]) wr32(a[5],first<n ? o->data : 0);
    if (a[6]) wr32(a[6],n-first);
    o->locked=1; o->audio.offset=off; o->audio.length=n;
    return 0;
}

u32 w_buffer(WObject *o,u32 slot,const u32 *a)
{
    if (o->audio.lost && (slot==11 || slot==12)) return 0x88780096u;
    switch (slot) {
    case 0: return w_sound_query(o,a);
    case 5: {
        u32 n=a[2]<18 ? a[2] : 18;
        if (a[3]) wr32(a[3],a[1] ? n : 18);
        if (a[1] && n) {
            u32 fmt[]={1+65536*o->audio.channels,o->audio.original,o->audio.original*w_stride(o),
                w_stride(o)+65536*o->audio.bits,0};
            memcpy(w_ptr(a[1],n,1),fmt,n);
        }
        return 0;
    }
    case 7: wr32(a[1],(u32)o->audio.pan); return 0;
    case 8: wr32(a[1],o->audio.rate); return 0;
    case 3:
        if (rd32(a[1])<20) return INVALID;
        wr32(a[1]+4,o->flags); wr32(a[1]+8,o->bytes); wr32(a[1]+12,0); wr32(a[1]+16,0);
        return 0;
    case 4:
        if (a[1]) wr32(a[1],o->audio.cursor);
        if (a[2]) wr32(a[2],write_cursor(o));
        return 0;
    case 6: wr32(a[1],(u32)o->audio.volume); return 0;
    case 9: wr32(a[1],o->audio.lost ? 2 : o->audio.playing ? 1+4*o->audio.loop : 0); return 0;
    case 11: return o->bytes && (!(o->flags&1) || o->audio.write_primary) ? lock(o,a) : INVALID;
    case 12:
        if (a[1]) return INVALID;
        o->audio.playing=1; o->audio.loop=a[3]&1;
        return 0;
    case 13:
        if (a[1]>=o->bytes) return INVALID;
        o->audio.cursor=a[1]-a[1]%w_stride(o); o->audio.fraction=0;
        return 0;
    case 14: return (o->flags&1) && w_format(o,a[1]) ? 0 : INVALID;
    case 15:
        if ((s32)a[1]>0 || (s32)a[1]<-10000) return INVALID;
        o->audio.volume=(s32)a[1];
        o->audio.gain=o->audio.volume==-10000 ? 0 : (u32)(65536.0*pow(10.0,o->audio.volume/2000.0)+0.5);
        return 0;
    case 16:
        if ((s32)a[1]<-10000 || (s32)a[1]>10000) return INVALID;
        o->audio.pan=(s32)a[1];
        o->audio.attenuation=(u32)(65536.0*pow(10.0,-abs(o->audio.pan)/2000.0)+0.5);
        return 0;
    case 17:
        if (a[1] && (a[1]<100 || a[1]>200000)) return INVALID;
        o->audio.rate=a[1] ? a[1] : o->audio.original;
        return 0;
    case 18:
        o->audio.playing=0;
        return 0;
    case 19: {
        u32 first=o->bytes-o->audio.offset;
        if (first>o->audio.length) first=o->audio.length;
        if (!o->locked || a[1]!=o->data+o->audio.offset || a[2]!=first ||
            a[4]!=o->audio.length-first || a[3]!=(a[4] ? o->data : 0)) return INVALID;
        o->locked=0; return 0;
    }
    case 20:
        if (!w_focused) return 0x88780096u;
        o->audio.lost=0; return 0;
    default: return 0x80004001u;
    }
}
