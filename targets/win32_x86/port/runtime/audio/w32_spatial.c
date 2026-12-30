#include "w32_packs.h"
#include <math.h>
#include <intrin.h>
extern u64 w_buffer_slots[W_OBJECTS/64];

static const u32 ds[]={0x279afa83,0x11ce4981,0x200021a5,0x60e50baf};
static const u32 ds8[]={0xc50a7e93,0x4834f395,0xa97ff69e,0x6609e59d};
static const u32 buffer[]={0x279afa85,0x11ce4981,0x200021a5,0x60e50baf};
static const u32 buffer8[]={0x6825a449,0x4d827524,0xe3500f92,0x1eabb36a};
static const u32 listener[]={0x279afa84,0x11ce4981,0x200021a5,0x60e50baf};
static const u32 emitter[]={0x279afa86,0x11ce4981,0x200021a5,0x60e50baf};

u32 w_sound_query(WObject *o,const u32 *a)
{
    if (o->type==W_DS) return w_query(o,a,w_guid(a[1],ds) || (o->data && w_guid(a[1],ds8)));
    int primary=o->flags&1;
    if ((o->flags&16) && a[2] && w_guid(a[1],primary ? listener : emitter)) {
        u32 type=primary ? W_LISTENER : W_EMITTER;
        for (u32 i=0;i<w_object_count;++i) {
            WObject *v=w_objects+i;
            if (v->refs && v->type==type && v->data==o->va) return w_query(v,a,1);
        }
        w_create(type,a[2])->data=o->va; ++o->refs; return 0;
    }
    return w_query(o,a,w_guid(a[1],buffer) || (!primary && w_guid(a[1],buffer8)));
}

void w_spatial_drop(WObject *v) { w_release(w_object(v->data,W_BUFFER)); }

void w_spatial_init(WObject *b)
{
    u32 *p=b->audio.spatial;
    p[0]=64;
    if (b->flags&1) p[9]=p[11]=p[13]=p[14]=p[15]=0x3f800000;
    else { p[7]=p[8]=360; p[11]=p[13]=0x3f800000; p[14]=0x4e6e6b28; }
}

u32 w_spatial(WObject *v,u32 slot,const u32 *a)
{
    WObject *b=w_object(v->data,W_BUFFER);
    WState_audio *s=&b->audio;
    if (!slot) return w_sound_query(b,a);
    int primary=v->type==W_LISTENER;
    if (primary && slot==17) {
        for (u32 i=0;i<w_object_count;++i) {
            WObject *o=w_objects+i;
            if (o->refs && o->type==W_BUFFER && o->audio.device==s->device && o->audio.deferred) {
                memcpy(o->audio.spatial,o->audio.pending,64); o->audio.deferred=0;
            }
        }
        return 0;
    }
    static const u32 pos[][9]={{0,7,9,12,14,13,15,1,4},{0,13,15,7,1,14,4}};
    static const u32 len[][9]={{16,2,3,1,1,1,1,3,3},{16,1,1,6,3,1,3}};
    u32 first=primary ? 10 : 12,k=slot>=first ? slot-first : slot-3;
    u32 off=pos[primary][k],n=len[primary][k];
    if (!k && rd32(a[1])!=64) return 0x80070057u;
    if (slot<first) {
        if (n==2 || n==6) {
            memcpy(w_ptr(a[1],2*n,1),s->spatial+off,2*n);
            memcpy(w_ptr(a[2],2*n,1),s->spatial+off+n/2,2*n);
        } else memcpy(w_ptr(a[1],4*n,1),s->spatial+off,4*n);
        return 0;
    }
    u32 deferred=a[k ? n+1 : 2];
    if (deferred>1) return 0x80070057u;
    if (deferred && !s->deferred) { memcpy(s->pending,s->spatial,64); s->deferred=1; }
    const void *src=k ? (const void *)(a+1) : w_ptr(a[1],64,0);
    if (s->deferred) memcpy(s->pending+off,src,n*4);
    if (!deferred) memcpy(s->spatial+off,src,n*4);
    return 0;
}

static float dot(const float *a,const float *b)
{
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}

u32 w_spatial_gain(WObject *b,float gain[2])
{
    float p[16],l[16]={0};
    memcpy(p,b->audio.spatial,64);
    if (b->flags&1 || b->audio.spatial[15]==2) return b->audio.rate;
    l[9]=l[11]=l[13]=l[14]=l[15]=1;
    for (u32 base=0;base<w_object_count;base+=64) {
        unsigned long bit;
        for (u64 mask=w_buffer_slots[base/64];_BitScanForward64(&bit,mask);mask&=mask-1) {
            WObject *o=w_objects+base+bit;
            if (o->refs && o->type==W_BUFFER && (o->flags&17)==17 && o->audio.device==b->audio.device)
                memcpy(l,o->audio.spatial,64);
        }
    }
    float d[3],right[3]={l[11]*l[9]-l[12]*l[8],l[12]*l[7]-l[10]*l[9],l[10]*l[8]-l[11]*l[7]};
    for (int i=0;i<3;++i) d[i]=p[i+1]-(b->audio.spatial[15] ? 0 : l[i+1]);
    float distance=sqrtf(dot(d,d)),min=fmaxf(.0001f,p[13]);
    if (distance<.0001f) return b->audio.rate;
    for (int i=0;i<3;++i) d[i]/=distance;
    float pan=fminf(1,fmaxf(-1,dot(d,right)));
    float att=min/(min+fmaxf(0,fminf(distance,p[14])-min)*fmaxf(l[14],0));
    if ((b->flags&0x20000) && distance>p[14]) att=0;
    if (b->audio.spatial[7]<360) {
        float angle=acosf(fminf(1,fmaxf(-1,-dot(d,p+9))))*114.59156f;
        float start=(float)b->audio.spatial[7],width=fmaxf(1,(float)b->audio.spatial[8]-start);
        att*=powf(10,fminf(1,fmaxf(0,(angle-start)/width))*(float)(s32)b->audio.spatial[12]/2000.f);
    }
    att=fminf(1,fmaxf(0,att));
    gain[0]=att*sqrtf(1-fmaxf(0,pan)); gain[1]=att*sqrtf(1+fminf(0,pan));
    float speed=l[13]*l[15],ratio=(343+speed*dot(l+4,d))/fmaxf(1,343+speed*dot(p+4,d));
    return (u32)((float)b->audio.rate*fminf(2,fmaxf(.5f,ratio)));
}
