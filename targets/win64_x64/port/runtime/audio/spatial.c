/* X3DAudio 1.7 packed x64 records. Guest addresses are never host pointers.
   Default distance attenuation and equal-power projection to the stereo bus. */
#include "w64.h"
#include <math.h>
typedef struct Vec {float x,y,z;} Vec;
typedef struct Listener {Vec front,up,pos,vel;u64 cone;} Listener;
typedef struct Emitter {
    u64 cone;
    Vec front,up,pos,vel;
    float inner,angle;
    u32 channels;
    float radius;
    u64 azimuths,volume,lfe,direct,wet,reverb;
    float scale,doppler;
} Emitter;
typedef struct Settings {
    u64 matrix,delay;
    u32 src,dst;
    float direct,wet,reverb,doppler,angle,distance,speed,listener;
} Settings;
_Static_assert(sizeof(Emitter)==128 && sizeof(Listener)==56 && sizeof(Settings)==56,"x64 spatial");
static float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static float bound(float f,float low,float high){return f<low?low:f>high?high:f;}
static float curve(Machine *m,u64 p,float x,float fallback)
{
    if(!p) return fallback;
    u64 a=GET(p,8);
    u32 n=(u32)GET(p+8,4);
    if(!a || n<2 || n>1024) return fallback;
    const float *v=(const float *)R(a,8*n);
    for(u32 j=1;j<n;j++,v+=2) if(x<=v[2] && v[2]>v[0])
        return v[1]+(v[3]-v[1])*bound((x-v[0])/(v[2]-v[0]),0,1);
    return v[1];
}
u64 w_spatial(Machine *m,const char *name)
{
    float speed;
    u64 a=A(0);
    if(IS("X3DAudioInitialize")){
        memcpy(&speed,&m->cpu.ymm[1],4);
        if(!U(0) || !A(2) || !(speed>0) || !isfinite(speed)) return 0x80070057u;
        memset(M(A(2),20),0,20);PUT(A(2),4,U(0));memcpy(M(A(2)+4,4),&speed,4);return 0;
    }
    if(!a || !A(1) || !A(2) || !A(4)) return 0;
    memcpy(&speed,R(a+4,4),4);
    Listener l;Emitter e;Settings s;
    memcpy(&l,R(A(1),sizeof l),sizeof l);memcpy(&e,R(A(2),sizeof e),sizeof e);
    memcpy(&s,R(A(4),sizeof s),sizeof s);
    if(!(speed>0) || !s.src || s.src!=e.channels || s.src>64 || !s.dst ||
       s.dst!=__popcnt((u32)GET(a,4))) return 0;
    Vec v={l.pos.x-e.pos.x,l.pos.y-e.pos.y,l.pos.z-e.pos.z};
    s.distance=sqrtf(dot(v,v));
    if(s.distance>0){v.x/=s.distance;v.y/=s.distance;v.z/=s.distance;}
    float x=e.scale>0?s.distance/e.scale:s.distance;
    float volume=curve(m,e.volume,x,x<=1?1:1/x);
    u32 f=U(3);
    if(f&4) s.direct=curve(m,e.direct,x,1-0.25f*bound(x,0,1));
    if(f&8) s.wet=curve(m,e.wet,x,0.75f);
    if(f&16) s.reverb=curve(m,e.reverb,x,1-bound(x,0,1));
    if(f&32){
        s.speed=dot(v,e.vel);s.listener=dot(v,l.vel);
        float num=speed-e.doppler*s.listener,den=speed-e.doppler*s.speed;
        s.doppler=den>0?bound(num/den,0.5f,4):4;
    }
    if(f&64) s.angle=acosf(bound(dot(e.front,v),-1,1));
    if((f&2) && s.delay && s.dst==2) memset(M(s.delay,8),0,8);
    if((f&1) && s.matrix){
        Vec right={l.up.y*l.front.z-l.up.z*l.front.y,l.up.z*l.front.x-l.up.x*l.front.z,
                   l.up.x*l.front.y-l.up.y*l.front.x};
        float pan=bound(-dot(v,right),-1,1);
        float *out=(float *)M(s.matrix,4*s.src*s.dst);
        for(u32 j=0;j<s.dst;j++) for(u32 i=0;i<s.src;i++){
            float gain=s.dst==1?1:j==0?sqrtf((1-pan)*0.5f):j==1?sqrtf((1+pan)*0.5f):0;
            out[j*s.src+i]=volume*gain;
        }
    }
    memcpy(M(A(4),sizeof s),&s,sizeof s);return 0;
}
