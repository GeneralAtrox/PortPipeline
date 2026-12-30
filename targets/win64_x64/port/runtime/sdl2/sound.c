#include "w64.h"

static s16 clamp(int x){return (s16)(x>32767?32767:x<-32768?-32768:x);}

void w_mix(Machine *m,u32 frames)
{
    Device *d=&m->d;
    if(!frames || frames>4096) return;
    if(!d->pcm) d->pcm=w_alloc(m,16384);
    s16 *out=(s16 *)M(d->pcm,frames*4);
    memset(out,0,frames*4);
    if(d->callback) w_call(m,d->callback,d->user,d->pcm,frames*4,0);
    for(u32 j=0;j<64;j++){
        Voice *v=d->voice+j;
        if(v->cursor>=v->length) continue;
        u32 n=v->length-v->cursor;
        if(n>frames) n=frames;
        const s16 *in=(const s16 *)R(v->samples+4ull*v->cursor,4*n);
        for(u32 i=0;i<2*n;i++){
            int gain=(int)(i&1?v->right:v->left);
            out[i]=clamp(out[i]+gain*in[i]/255);
        }
        v->cursor+=n;
    }
    if(d->effect) w_call(m,d->effect,0xfffffffeu,d->pcm,frames*4,d->effect_user);
    if(m->output) m->output(m,out,frames);
}

static u64 convert(Machine *m,u64 a)
{
    /* SDL_AudioCVT is packed on Win64. Stage 1 accepts U8 mono to S16 stereo. */
    u64 buf=GET(a+16,8);
    u32 n=(u32)GET(a+24,4);
    double rate;
    memcpy(&rate,R(a+8,8),8);
    if(!(rate>0 && rate<=32) || n>m->capacity/128 || n>UINT32_MAX/128) return BAD64;
    u32 count=(u32)(n*rate);
    s16 *dest=(s16 *)M(buf,4*count);
    u8 *src=malloc(n);
    if(!src) return BAD64;
    memcpy(src,R(buf,n),n);
    for(u32 i=0;i<count;i++) dest[2*i]=dest[2*i+1]=(s16)(((int)src[(u32)(i/rate)]-128)*256);
    PUT(a+28,4,count*4);free(src);return 0;
}

u64 w_sound(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("Mix_OpenAudioDevice")){
        if(!U(0) || U(0)>96000 || (u16)b!=0x8010 || (u32)c!=2) return BAD64;
        d->rate=U(0);return 0;
    }
    if(IS("Mix_QuerySpec")){
        if(a) PUT(a,4,d->rate);
        if(b) PUT(b,2,0x8010);
        if(c) PUT(c,4,2);
        return d->rate!=0;
    }
    if(IS("Mix_CloseAudio")){d->rate=0;d->callback=0;return 0;}
    if(IS("Mix_RegisterEffect") && U(0)==0xfffffffeu){d->effect=b;d->effect_user=A(3);return 1;}
    if(IS("Mix_HookMusic")){d->callback=a;d->user=b;return 0;}
    if(IS("Mix_AllocateChannels")) return U(0)>64?64:U(0);
    if(IS("Mix_PlayChannel")){
        u32 k=U(0);
        if(k==0xffffffffu) for(k=0;k<64 && d->voice[k].cursor<d->voice[k].length;k++){}
        if(k>=64 || !b) return BAD64;
        Voice *v=d->voice+k;
        v->samples=GET(b+8,8);v->length=(u32)GET(b+16,4)/4;v->cursor=0;v->left=v->right=255;
        return k;
    }
    if(IS("Mix_SetPanning") && U(0)<64){
        Voice *v=d->voice+U(0);v->left=(u8)b;v->right=(u8)c;return 1;
    }
    if(IS("Mix_Playing") || IS("Mix_HaltChannel")){
        u32 count=0;
        for(u32 j=0;j<64;j++) if(U(0)==j || U(0)==0xffffffffu){
            Voice *v=d->voice+j;
            if(IS("Mix_HaltChannel")) v->length=0;
            else count+=v->cursor<v->length;
        }
        return count;
    }
    if(IS("SDL_BuildAudioCVT")){
        if((u16)b!=8 || (u8)c!=1 || !U(3) || (u16)A(4)!=0x8010 || U(5)!=2) return BAD64;
        double rate=(double)U(6)/U(3);
        if(rate>32) return BAD64;
        PUT(a,4,1); PUT(a+4,2,b); PUT(a+6,2,A(4)); memcpy(M(a+8,8),&rate,8);
        PUT(a+32,4,4*((u32)rate+1));return 1;
    }
    if(IS("SDL_ConvertAudio")) return convert(m,a);
    if(IS("SDL_MixAudioFormat") && (u16)c==0x8010){
        u32 n=U(3)/2;
        s16 *out=(s16 *)M(a,2*n),*in=(s16 *)R(b,2*n);
        for(u32 j=0;j<n;j++) out[j]=clamp(out[j]+in[j]*(int)(u8)U(4)/128);
    }
    if(IS("src_simple")){
        /* SRC_DATA, Windows long is 32 bits. Linear interpolation. */
        u32 ni=(u32)GET(a+16,4),no=(u32)GET(a+20,4),nc=U(2);
        double ratio;memcpy(&ratio,R(a+40,8),8);
        if(!nc || nc>8 || !ni || !(ratio>0 && ratio<=256)) return 1;
        float *in=(float *)R(GET(a,8),4ull*ni*nc),*out=(float *)M(GET(a+8,8),4ull*no*nc);
        u32 j=0;
        for(;j<no && j/ratio<ni;j++){
            u32 k=(u32)(j/ratio),l=k+1<ni?k+1:k;
            float t=(float)(j/ratio-k);
            for(u32 ch=0;ch<nc;ch++) out[j*nc+ch]=in[k*nc+ch]*(1-t)+in[l*nc+ch]*t;
        }
        PUT(a+24,4,ni);PUT(a+28,4,j);return 0;
    }
    if(IS("Mix_PlayMusic") || IS("Mix_SetMusicCMD")) return BAD64;
    return 0;
}
