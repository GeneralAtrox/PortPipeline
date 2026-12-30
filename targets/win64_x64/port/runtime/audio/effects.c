/* DirectSound playback and XAPOFX 1.5. COM identities and both interface
   tables are guest addresses. There is no microphone or host COM activation. */
#include "extensions.h"
#include <math.h>
enum { DEVICE=1, BUFFER, FX, LIMIT=64 };
#define INVALID 0x80070057u
#define UNSUPPORTED 0x80004001u
#define NOFACE 0x80004002u
#define NOMEM 0x8007000eu
typedef struct Object {
    u64 vt,params,methods[24],parameters[5];
    u32 kind,refs;
    u64 bytes;
    u32 length,rate,start,at,play,loop,locked,volume,pan;
    u32 cls,size,channels,max_frames;
    float max_delay,envelope,history[2][4][2];
    u8 data[48];
} Object;
typedef struct Effects {u64 objects[LIMIT];} Effects;
static Object *create(Machine *m,Effects *s,u32 kind,u64 out)
{
    u32 i=0;
    while(i<LIMIT && s->objects[i]) i++;
    if(i==LIMIT) return NULL;
    u64 p=w_alloc(m,sizeof(Object));
    if(!p) return NULL;
    Object *o=(Object *)M(p,sizeof *o);
    s->objects[i]=p;o->vt=p+offsetof(Object,methods);o->params=p+offsetof(Object,parameters);
    o->kind=kind;o->refs=1;
    for(u32 j=0;j<24;j++) o->methods[j]=FXPROC+8*(i*32+j);
    for(u32 j=0;j<5;j++) o->parameters[j]=FXPROC+8*(i*32+24+j);
    PUT(out,8,p);return o;
}
static u32 position(Machine *m,Object *o)
{
    if(!o->play) return o->at;
    u64 pos=o->at+4*((u64)(m->d.ms-o->start)*o->rate/1000);
    if(pos>=o->length && !o->loop){o->play=0;o->at=0;return 0;}
    return (u32)(pos%o->length);
}
static u64 stream(Machine *m,Object *o,u32 k)
{
    u64 b=A(1),c=A(2),d=A(3);
    u32 pos=position(m,o);
    switch(k){
    case 3:
        if(!b || GET(b,4)<20) return INVALID;
        PUT(b+4,4,0x80);PUT(b+8,4,o->length);PUT(b+12,8,0);return 0;
    case 4:
        if(b) PUT(b,4,pos);
        if(c) PUT(c,4,(pos+4*(o->rate/100))%o->length);
        return 0;
    case 6:case 7:case 8:case 9:
        if(!b) return INVALID;
        PUT(b,4,k==6?o->volume:k==7?o->pan:k==8?o->rate:o->play|(o->loop&&o->play?4:0));return 0;
    case 11:{
        u32 offset=U(1),n=U(2);
        if(U(7)&2){offset=0;n=o->length;}
        if(U(7)&1) offset=(pos+4*(o->rate/100))%o->length;
        if(o->locked || offset>=o->length || n>o->length || !d || !A(4)) return INVALID;
        u32 first=n>o->length-offset?o->length-offset:n;
        if(first<n && (!A(5) || !A(6))) return INVALID;
        PUT(d,8,o->bytes+offset);PUT(A(4),4,first);
        if(A(5)) PUT(A(5),8,n>first?o->bytes:0);
        if(A(6)) PUT(A(6),4,n-first);
        o->locked=1;return 0;
    }
    case 12:
        if(!o->play && m->output) m->output(m,(s16 *)R(o->bytes+pos,o->length-pos),(o->length-pos)/4);
        o->loop=U(3)&1;o->at=pos;o->start=m->d.ms;o->play=1;return 0;
    case 13:if(b>=o->length) return INVALID;o->at=U(1)&~3u;o->start=m->d.ms;return 0;
    case 15:o->volume=U(1);return 0;
    case 16:o->pan=U(1);return 0;
    case 17:if(b<100 || b>200000) return INVALID;o->at=pos;o->start=m->d.ms;o->rate=U(1);return 0;
    case 18:o->at=pos;o->play=0;return 0;
    case 19:if(!o->locked) return INVALID;o->locked=0;return 0;
    case 20:return 0;
    default:return UNSUPPORTED;
    }
}
static u64 device(Machine *m,Effects *s,u32 k)
{
    u64 b=A(1),c=A(2);
    if(k==3){
        if(!c) return INVALID;
        PUT(c,8,0);
        if(!b || GET(b,4)<24 || A(3)) return INVALID;
        u32 n=(u32)GET(b+8,4);
        u64 fmt=GET(b+16,8);
        if(!fmt || GET(fmt,2)!=1 || GET(fmt+2,2)!=2 || GET(fmt+14,2)!=16 ||
           GET(fmt+12,2)!=4 || !GET(fmt+4,4) || GET(fmt+4,4)>192000) return 0x88780064u;
        if(!n || n>0xfffffff || (n&3)) return INVALID;
        u64 p=w_alloc(m,n);if(!p) return NOMEM;
        Object *o=create(m,s,BUFFER,c);
        if(!o){w_free(m,p);return NOMEM;}
        o->bytes=p;o->length=n;o->rate=(u32)GET(fmt+4,4);m->d.rate=o->rate;return 0;
    }
    if(k==4){
        if(!b || GET(b,4)<96) return INVALID;
        memset(M(b+4,92),0,92);PUT(b+4,4,0x8f);PUT(b+8,4,100);PUT(b+12,4,192000);PUT(b+16,4,1);
        return 0;
    }
    if(k==6) return b && b==m->d.window && c>=1 && c<=4?0:INVALID;
    if(k==7) return 0;
    if(k==8 && b){PUT(b,4,4);return 0;}
    return UNSUPPORTED;
}
static const u8 legacy_iid[]={1,0xc0,0x0b,0xa9,0x97,0xe8,0x97,0xe8,0x55,0xe4,0x9e,0x47,0,0,0,0};
static const u8 clsid[]={1,0xc0,0x0b,0xa9,0x97,0xe8,0x97,0xe8,0x74,0x39,0x43,0x55,0,0,0,0};
/* The offline float bus accepts matching mono/stereo formats. These small
   filters approximate the guest controls on the Win64 mix bus. */
static u32 format(Machine *m,u64 f)
{
    if(!f || GET(f,2)!=3 || GET(f+14,2)!=32 || GET(f+4,4)<8000 || GET(f+4,4)>192000) return 0;
    u32 channels=(u32)GET(f+2,2);
    return channels<=2 && GET(f+12,2)==4*channels?channels:0;
}
static float clamp(float x,float lo,float hi){return !(x>=lo)?lo:x>hi?hi:x;}
static float process_sample(Object *o,float *ring,float x,u32 ch)
{
    float par[12];
    memcpy(par,o->data,sizeof par);
    if(o->cls==0){
        for(u32 k=0;k<4;k++){
            float *h=o->history[ch][k];
            float freq=clamp(par[3*k],20,0.45f*(float)o->rate);
            float gain=clamp(par[3*k+1],0.126f,7.94f);
            float width=clamp(par[3*k+2],0.1f,2);
            float g=tanf(3.14159265f*freq/(float)o->rate);
            float band=(h[0]+g*(x-h[1]))/(1+g*(g+width));
            h[1]+=2*g*band;h[0]=2*band-h[0];
            x+=(gain-1)*width*band;
        }
        return x;
    }
    if(o->cls==1){
        u32 values[2];memcpy(values,o->data,8);
        float release=clamp((float)values[0],1,20);
        float target=clamp((float)values[1]/1000,0.1f,1.8f);
        float y=x*target;
        o->envelope=fmaxf(fabsf(y),o->envelope*(1-10/(release*(float)o->rate)));
        return y/fmaxf(1,o->envelope);
    }
    float ms=o->cls==3?clamp(par[2],1,o->max_delay):15+60*clamp(par[1],0,1);
    float wet=clamp(par[0],0,1),feedback=clamp(par[1],0,0.99f);
    u32 delay=(u32)((float)o->rate*ms/1000)*o->channels;
    float tail=ring[(o->at+o->length-delay)%o->length];
    ring[o->at]=x+feedback*tail;
    o->at=(o->at+1)%o->length;
    return x*(1-wet)+tail*wet;
}
static u64 fx_method(Machine *m,Object *o,u32 k)
{
    u64 b=A(1),c=A(2);
    if(k==3){
        if(!b) return INVALID;
        u64 r=w_alloc(m,1068);if(!r) return NOMEM;
        PUT(b,8,r);memcpy(M(r,16),clsid,16);PUT(r+15,1,o->cls);
        memcpy(M(r+16,14),L"W64 FX",14);PUT(r+1040,4,1);PUT(r+1048,4,31);
        for(u32 j=0;j<4;j++) PUT(r+1052+4*j,4,1);
        return 0;
    }
    if(k==4 || k==5){
        if(A(3)) PUT(A(3),8,0);
        return format(m,c) && (!b || !memcmp(R(b,16),R(c,16),16))?0:0x88970001u;
    }
    if(k==6){
        if(!c) return 0;
        if(o->locked || !b || c!=4 || o->cls!=3) return INVALID;
        float ms;memcpy(&ms,R(b,4),4);
        if(!(ms>=1 && ms<=2000)) return INVALID;
        o->max_delay=ms;return 0;
    }
    if(k==7){
        o->at=0;o->envelope=0;memset(o->history,0,sizeof o->history);
        if(o->bytes) memset(M(o->bytes,4*o->length),0,4*o->length);
        return 0;
    }
    if(k==8){
        if(o->locked || b!=1 || A(3)!=1 || !c || !A(4)) return INVALID;
        u64 in=GET(c,8),out=GET(A(4),8);
        if(!format(m,in) || !format(m,out) || memcmp(R(in,16),R(out,16),16)) return 0x88970001u;
        o->rate=(u32)GET(in+4,4);o->channels=format(m,in);
        o->max_frames=(u32)GET(c+8,4);
        if(!o->max_frames || o->max_frames>GET(A(4)+8,4)) return INVALID;
        if(o->cls>=2){
            o->length=o->rate*o->channels*2;
            o->bytes=w_alloc(m,4*o->length);if(!o->bytes) return NOMEM;
        }
        o->locked=1;return 0;
    }
    if(k==9){w_free(m,o->bytes);o->bytes=0;o->locked=o->at=0;return 0;}
    if(k==10){
        u64 dst=A(4);
        if(!o->locked || b!=1 || A(3)!=1 || !c || !dst) return INVALID;
        u32 frames=(u32)GET(c+12,4);
        if(frames>o->max_frames || !GET(dst,8)) return INVALID;
        u64 bytes=4ull*frames*o->channels;
        const float *in=GET(c+8,4)?(const float *)R(GET(c,8),bytes):NULL;
        float *out=(float *)M(GET(dst,8),bytes);
        float *ring=o->bytes?(float *)M(o->bytes,4*o->length):NULL;
        int enabled=!!U(5),valid=0;
        for(u64 i=0;i<bytes/4;i++){
            float x=in?in[i]:0;
            out[i]=enabled?process_sample(o,ring,x,(u32)(i%o->channels)):x;
            valid|=out[i]!=0;
        }
        PUT(dst+8,4,valid);PUT(dst+12,4,frames);return 0;
    }
    if(k==11 || k==12) return U(1);
    return UNSUPPORTED;
}
static u64 dispatch(Machine *m,Effects *s)
{
    u32 token=(u32)((m->cpu.rip-FXPROC)/8),id=token/32,k=token%32;
    if(id>=LIMIT || !s->objects[id]) return INVALID;
    u64 p=s->objects[id],b=A(1),c=A(2);
    Object *o=(Object *)M(p,sizeof *o);
    int params=k>=24;
    if(params) k-=24;
    if(A(0)!=p+(params?8:0)) return INVALID;
    if(!k){
        if(!b || !c) return INVALID;
        PUT(c,8,0);
        static const u8 unknown[16]={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
        if(memcmp(R(b,16),unknown,16)){
            if(o->kind==FX){
                if(memcmp(R(b,15),legacy_iid,15) || GET(b+15,1)>1) return NOFACE;
                if(GET(b+15,1)) p+=8;
            }else if(GET(b,4)!=(o->kind==DEVICE?0x279afa83u:0x279afa85u)) return NOFACE;
        }
        PUT(c,8,p);o->refs++;return 0;
    }
    if(k==1) return ++o->refs;
    if(k==2){
        if(--o->refs) return o->refs;
        w_free(m,o->bytes);w_free(m,p);s->objects[id]=0;return 0;
    }
    if(o->kind==DEVICE) return device(m,s,k);
    if(o->kind==BUFFER) return stream(m,o,k);
    if(params){
        if(b && U(2)==o->size){
            if(k==3) memcpy(o->data,R(b,o->size),o->size);
            if(k==4) memcpy(M(b,o->size),o->data,o->size);
        }
        return 0;
    }
    return fx_method(m,o,k);
}
u64 w_effects(Machine *m,const char *name)
{
    Effects *s=extension(m,X_FX,sizeof *s);
    if(!s) return NOMEM;
    if(IS("@dispatch")) return dispatch(m,s);
    u64 a=A(0),b=A(1);
    if(IS("GetDeviceID")){
        /* Map playback and voice-playback defaults to our one endpoint. */
        static const u32 playback[]={0xdef00000,0x47ed9c6d,0xda4df1aa,0x035c2b8f};
        if(!w_try_ptr(m,a,16,0) || !w_try_ptr(m,b,16,1)) return INVALID;
        if((GET(a,4)!=playback[0] && GET(a,4)!=playback[0]+2) ||
           memcmp(R(a+4,12),playback+1,12)) return 0x88780078u;
        memcpy(M(b,16),playback,16);
        return 0;
    }
    if(IS("DirectSoundEnumerateW") || IS("DirectSoundCaptureEnumerateW")){
        if(!a) return INVALID;
        if(IS("DirectSoundEnumerateW")){
            static const wchar_t label[]=L"Primary Sound Driver";
            u64 text=w_copy(m,label,sizeof label);if(!text) return NOMEM;
            w_call(m,a,0,text,text+sizeof label-2,b);w_free(m,text);
        }
        return 0;
    }
    if(!b) return INVALID;
    PUT(b,8,0);
    if(IS("CreateFX")){
        if(!a || memcmp(R(a,15),clsid,15) || GET(a+15,1)>3) return 0x80040154u;
        Object *o=create(m,s,FX,b);if(!o) return NOMEM;
        static const u32 bytes[]={48,8,8,12};
        o->cls=(u32)GET(a+15,1);o->size=bytes[o->cls];
        o->max_delay=500;
        if(o->cls==0){const float values[]={100,1,1,800,1,1,2000,1,1,10000,1,1};memcpy(o->data,values,48);}
        if(o->cls==1){const u32 values[]={6,1000};memcpy(o->data,values,8);}
        if(o->cls==2){const float values[]={0.9f,0.6f};memcpy(o->data,values,8);}
        if(o->cls==3){const float values[]={0.5f,0.5f,500};memcpy(o->data,values,12);}
        return 0;
    }
    if(A(2)) return 0x80040110u;
    if(!IS("DirectSoundCreate") || (a && GET(a,4)!=0xdef00000)) return 0x88780078u;
    return create(m,s,DEVICE,b)?0:NOMEM;
}
