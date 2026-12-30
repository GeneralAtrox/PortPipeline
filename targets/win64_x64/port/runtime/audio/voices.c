/* XAudio2 2.9. Guest COM objects, packets, resampling phase and callback
   addresses are part of the sparse arena. One present produces 800 frames. */
#include "mixing.h"
#include <math.h>
#define INVALID 0x88960001u
#define UNSUPPORTED 0x88960008u
#define NOMEM 0x8007000eu
enum { ENGINE, MASTER, SOURCE, SUBMIX, LIMIT=128, BLOCK=800 };
typedef struct Packet {
    u64 data,context;
    u32 frames,offset,eos,begun;
} Packet;
typedef struct Channel {
    u64 table,methods[32],callback,played,phase;
    u32 type,rate,channels,width,started,first,count,dest;
    float volume,ratio,maximum,matrix[16];
    Packet queue[64];
} Channel;
typedef struct Mixer {
    u64 obj[LIMIT],listeners[16];
    u32 running,refs,busy;
} Mixer;
static Mixer *state(Machine *m)
{
    u64 p=GET(m->d.scratch+96,8);
    return p?(Mixer *)M(p,sizeof(Mixer)):NULL;
}
static Channel *voice(Machine *m,Mixer *s,u32 id)
{
    return s->obj[id]?(Channel *)M(s->obj[id],sizeof(Channel)):NULL;
}
static float number(u32 bits)
{
    float f;memcpy(&f,&bits,4);return f;
}
static void notify(Machine *m,u64 obj,u32 method,u64 arg)
{
    if(!obj) return;
    u64 table=GET(obj,8);
    u64 fn=table?GET(table+8*method,8):0;
    if(fn) w_call(m,fn,obj,arg,0,0);
}
static void flush(Machine *m,Channel *v)
{
    u32 keep=v->started && v->count && v->queue[v->first].begun;
    u64 contexts[64],cb=v->callback;
    u32 n=v->count-keep;
    for(u32 i=0;i<n;i++) contexts[i]=v->queue[(v->first+keep+i)%64].context;
    v->count=keep;
    if(!keep) v->phase=0;
    for(u32 i=0;i<n;i++) notify(m,cb,4,contexts[i]);
}
static u64 submit(Machine *m,Channel *v,u64 p)
{
    if(!p || v->count==64 || !GET(p+8,8) || GET(p+32,4) || A(2)) return INVALID;
    u32 bytes=(u32)GET(p+4,4),start=(u32)GET(p+16,4),n=(u32)GET(p+20,4);
    u32 stride=v->channels*v->width;
    if(bytes%stride || start>=bytes/stride || n>bytes/stride-start) return INVALID;
    Packet *q=v->queue+(v->first+v->count++)%64;
    q->data=GET(p+8,8)+(u64)stride*start;q->frames=n?n:bytes/stride-start;
    q->context=GET(p+36,8);q->offset=q->begun=0;q->eos=(u32)GET(p,4)&64;
    return 0;
}
static double sample(const u8 *p,u32 width)
{
    if(width==2){s16 x;memcpy(&x,p,2);return x;}
    float x;memcpy(&x,p,4);
    return isfinite(x)?(double)x*32768:0;
}
static void route(const Channel *v,double *left,double *right)
{
    double l=*left,r=*right;
    *left=(v->matrix[0]*l+v->matrix[1]*r)*v->volume;
    *right=(v->matrix[2]*l+v->matrix[3]*r)*v->volume;
}
static void render(Machine *m,Mixer *s,Channel *v,double *mix)
{
    const u64 unit=48000ull<<24;
    u32 stride=v->channels*v->width;
    u64 step=(u64)((double)v->rate*v->ratio*16777216.0);
    u64 need=(step*BLOCK+v->phase+unit-1)/unit;
    for(u32 i=0;i<v->count && need;i++){
        const Packet *q=&v->queue[(v->first+i)%64];
        u32 available=q->frames-q->offset;
        need=need>available?need-available:0;
    }
    notify(m,v->callback,0,need*stride);
    for(u32 j=0;j<BLOCK && v->started && v->count;j++){
        Packet *q=&v->queue[v->first];
        if(!q->begun){
            q->begun=1;notify(m,v->callback,3,q->context);
            if(!v->started || !v->count) break;
        }
        double l=0,r=0,frac=(double)v->phase/(double)unit;
        u64 a=q->data+(u64)stride*q->offset;
        const u8 *cur=R(a,stride),*next=cur;
        if(frac && q->offset+1<q->frames) next=R(a+stride,stride);
        else if(frac && !q->eos && v->count>1) next=R(v->queue[(v->first+1)%64].data,stride);
        for(u32 i=0;i<v->channels;i++){
            double x=sample(cur+i*v->width,v->width);
            if(frac) x+=(sample(next+i*v->width,v->width)-x)*frac;
            l+=v->matrix[i]*x;r+=v->matrix[v->channels+i]*x;
        }
        l*=v->volume;r*=v->volume;
        Channel *bus=voice(m,s,v->dest);
        if(bus && v->dest!=MASTER) route(bus,&l,&r);
        if(bus){mix[2*j]+=l;mix[2*j+1]+=r;}
        v->phase+=step;
        u32 advance=(u32)(v->phase/unit);
        v->phase%=unit;
        while(advance && v->count && v->started){
            q=&v->queue[v->first];
            if(!q->begun){
                q->begun=1;notify(m,v->callback,3,q->context);
                if(!v->started || !v->count) break;
            }
            u32 n=q->frames-q->offset;
            if(n>advance) n=advance;
            v->played+=n;q->offset+=n;advance-=n;
            if(q->offset==q->frames){
                u32 eos=q->eos;
                v->first=(v->first+1)%64;v->count--;
                notify(m,v->callback,4,q->context);
                if(eos){notify(m,v->callback,2,0);v->phase=0;break;}
            }
        }
    }
    notify(m,v->callback,1,0);
}
static s16 clip(double x)
{
    return x>32767?32767:x< -32768?-32768:(s16)x;
}
static int engine_block(Machine *m,Mixer *s,s16 *pcm)
{
    if(!s->running || !s->obj[MASTER]) return 0;
    s->busy=1;
    double accum[2*BLOCK]={0};
    for(u32 j=0;j<16;j++) notify(m,s->listeners[j],0,0);
    for(u32 i=SOURCE;i<LIMIT;i++){
        Channel *v=voice(m,s,i);
        if(v && v->started) render(m,s,v,accum);
    }
    Channel *master=voice(m,s,MASTER);
    for(u32 j=0;j<BLOCK;j++){
        double l=accum[2*j],r=accum[2*j+1];
        route(master,&l,&r);pcm[2*j]=clip(l);pcm[2*j+1]=clip(r);
    }
    for(u32 j=0;j<16;j++) notify(m,s->listeners[j],1,0);
    s->busy=0;
    return 1;
}
static void mix(Machine *m)
{
    Mixer *s=state(m);
    s16 pcm[2*BLOCK]={0};
    if(!s || s->busy) return;
    int live=engine_block(m,s,pcm);
    if((w_blend(m,pcm,BLOCK) || live) && m->output) m->output(m,pcm,BLOCK);
}
static u32 destination(Machine *m,Mixer *s,u64 list)
{
    if(!list) return MASTER;
    if(GET(list,4)!=1 || !GET(list+4,8)) return 0;
    u64 target=GET(GET(list+4,8)+4,8);
    for(u32 i=MASTER;i<LIMIT;i++) if(target && s->obj[i]==target && voice(m,s,i)->type!=SOURCE) return i;
    return 0;
}
static u64 create(Machine *m,Mixer *s,u32 type,u64 out)
{
    if(!out) return INVALID;
    PUT(out,8,0);
    u32 id=type<2?type:SOURCE;
    if(id>=SOURCE) while(id<LIMIT && s->obj[id]) id++;
    if(id==LIMIT || s->obj[id]) return INVALID;
    u32 channels=2,rate=48000,width=0,dest=MASTER;
    if(type==SOURCE){
        u64 f=A(2);
        if(!f || A(7)) return UNSUPPORTED;
        u32 tag=(u32)GET(f,2);
        if(tag==0xfffe && GET(f+16,2)>=22) tag=(u32)GET(f+24,4);
        channels=(u32)GET(f+2,2);rate=(u32)GET(f+4,4);width=tag==1?2:tag==3?4:0;
        if(!channels || channels>8 || !width || rate<1000 || rate>200000 ||
           GET(f+12,2)!=channels*width || GET(f+14,2)!=8*width) return UNSUPPORTED;
        dest=destination(m,s,A(6));
        if(!dest) return UNSUPPORTED;
    }else if(type!=ENGINE){
        if((U(2) && U(2)!=2) || (U(3) && U(3)!=48000) ||
           (type==SUBMIX && (A(7) || destination(m,s,A(6))!=MASTER))) return UNSUPPORTED;
    }
    u64 obj=w_alloc(m,sizeof(Channel));
    if(!obj) return NOMEM;
    s->obj[id]=obj;
    Channel *v=voice(m,s,id);
    v->table=obj+8;v->type=type;v->channels=channels;v->rate=rate;v->width=width;v->dest=dest;
    v->callback=type==SOURCE?A(5):0;v->volume=v->ratio=1;
    v->maximum=type==SOURCE?number(U(4)):2;
    if(!(v->maximum>=1 && v->maximum<=1024)) v->maximum=2;
    for(u32 k=0;k<32;k++) v->methods[k]=XAPROC+8ull*(32*id+k);
    v->matrix[0]=v->matrix[channels+(channels>1)]=1;
    for(u32 i=2;i<channels;i++){
        /* Quad is FL FR BL BR, 5.1/7.1 add center, LFE and surrounds. */
        if(channels!=4 && i==2) v->matrix[i]=v->matrix[i+channels]=0.70710678f;
        else if(channels>=6 && i==3) v->matrix[i]=v->matrix[i+channels]=0.5f;
        else v->matrix[i+channels*((i+(channels==5))%2)]=0.70710678f;
    }
    PUT(out,8,obj);return 0;
}
static u64 engine(Machine *m,Mixer *s,u32 k,u64 b)
{
    if(k==1) return ++s->refs;
    if(k==2){
        if(s->busy) return s->refs;
        if(!--s->refs){
            for(u32 j=0;j<LIMIT;j++) w_free(m,s->obj[j]);
            memset(s,0,sizeof *s);
        }
        return s->refs;
    }
    if((k==3 || k==4) && b){
        for(u32 j=0;j<16;j++) if(s->listeners[j]==b){
            if(k==4) s->listeners[j]=0;
            return 0;
        }
        if(k==3) for(u32 j=0;j<16;j++) if(!s->listeners[j]){s->listeners[j]=b;return 0;}
        return k==4?0:NOMEM;
    }
    if(k>=5 && k<=7) return create(m,s,k==5?SOURCE:k==6?SUBMIX:MASTER,b);
    if(k==8 || k==9){s->running=k==8;return 0;}
    if(k==10 || k==12) return 0;
    if(k==11 && b){
        u32 active=0,total=0,buses=0,resampled=0;
        for(u32 j=SOURCE;j<LIMIT;j++){
            Channel *v=voice(m,s,j);
            if(!v) continue;
            if(v->type==SUBMIX){buses++;continue;}
            total++;active+=v->started;
            if(v->started && (v->rate!=48000 || v->ratio!=1)) resampled++;
        }
        memset(M(b,64),0,64);PUT(b+28,4,BLOCK);
        PUT(b+36,4,active);PUT(b+40,4,total);PUT(b+44,4,buses);PUT(b+48,4,resampled);
        PUT(b+52,4,active);return 0;
    }
    return INVALID;
}
/* A legacy enumeration probe may use ordinal 11. Only an actual translated
   entry can be called. A null pointer or device GUID retains Create8 semantics. */
static int translated(Machine *m,u64 target)
{
    if(!target) return 0;
    u64 pc=target-m->base+m->p->base;
    return w_lookup_code(m->p,pc,0)!=NULL;
}
static u64 enumerate(Machine *m)
{
    if(!A(0)) return 0x8878000a;
    static const char label[]="Primary Sound Driver";
    u64 text=w_copy(m,label,sizeof label);
    if(!text) return NOMEM;
    w_call(m,A(0),0,text,text+sizeof label-1,A(1));w_free(m,text);return 0;
}
u64 w_xaudio2(Machine *m,const char *name)
{
    Mixer *s=state(m);
    if(IS("dsound#2") || IS("DirectSoundEnumerateA") ||
       (IS("dsound#11") && translated(m,A(0)))) return enumerate(m);
    /* SDK ordinal 11 is DirectSoundCreate8, whose first argument is a GUID. */
    if(IS("dsound#11") || IS("DirectSoundCreate8")){
        if(A(1)) PUT(A(1),8,0);
        return 0x88780078;
    }
    if(IS("xaudio2_9redist#1") || IS("XAudio2Create")){
        if(!s){
            u64 addr=w_alloc(m,sizeof(Mixer));
            if(!addr) return NOMEM;
            PUT(m->d.scratch+96,8,addr);s=state(m);
        }
        u64 result=create(m,s,ENGINE,A(0));
        if(!result){
            m->d.rate=48000;m->mix_frame=mix;m->xa_service=w_xaudio2;s->running=s->refs=1;
        }
        return result;
    }
    u32 token=(u32)((m->cpu.rip-XAPROC)/8),id=token/32,k=token%32;
    u64 obj=A(0),b=A(1),c=A(2);
    if(!s || id>=LIMIT || !obj || obj!=s->obj[id]) return INVALID;
    if(!id) return engine(m,s,k,b);
    Channel *v=voice(m,s,id);
    if(!k && b){PUT(b,8,0);PUT(b+8,4,v->channels);PUT(b+12,4,v->rate);return 0;}
    if(k==1 && v->type==SOURCE){
        u32 dest=destination(m,s,b);
        if(!dest) return UNSUPPORTED;
        v->dest=dest;return 0;
    }
    if(k==12 || (k==26 && v->type==SOURCE)){
        float x=number((u32)m->cpu.ymm[1].q[0]);
        if(!isfinite(x) || (k==26 && (x<1.0f/1024 || x>v->maximum))) return INVALID;
        if(k==12) v->volume=x;else v->ratio=x;
        return 0;
    }
    if((k==13 || k==27) && b){memcpy(M(b,4),k==13?&v->volume:&v->ratio,4);return 0;}
    if((k==16 || k==17) && (!b || b==s->obj[v->dest]) && U(2)==v->channels && U(3)==2 && A(4)){
        u32 bytes=v->channels*8;
        if(k==16){
            const u8 *src=R(A(4),bytes);
            for(u32 i=0;i<bytes;i+=4){
                float x;memcpy(&x,src+i,4);if(!isfinite(x)) return INVALID;
            }
            memcpy(v->matrix,src,bytes);
        }else memcpy(M(A(4),bytes),v->matrix,bytes);
        return 0;
    }
    if(k==18 && !s->busy){s->obj[id]=0;w_free(m,obj);return 0;}
    if(id==MASTER && k==19 && b){PUT(b,4,3);return 0;}
    if(v->type!=SOURCE) return INVALID;
    if(k==19 || k==20){v->started=k==19;return 0;}
    if(k==21) return submit(m,v,b);
    if(k==22){flush(m,v);return 0;}
    if(k==23){if(v->count) v->queue[(v->first+v->count-1)%64].eos=1;return 0;}
    if(k==25 && b){
        PUT(b,8,v->count?v->queue[v->first].context:0);
        PUT(b+8,4,v->count);PUT(b+12,8,(c&0x100)?0:v->played);return 0;
    }
    return INVALID;
}
