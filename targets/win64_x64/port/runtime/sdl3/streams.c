#include "w64.h"
#include <windows.h>

static void mix(Machine *m)
{
    Device *d=&m->d;
    if(!d->stream || d->paused || d->locked) return;
    d->sample_rem+=d->rate;
    u32 need=(d->sample_rem/60)*4;
    d->sample_rem%=60;
    if(d->callback && d->pcm_bytes<need)
        w_call(m,d->callback,d->user,d->stream,(need-d->pcm_bytes)>>d->pcm_u8,need>>d->pcm_u8);
    if(d->pcm_bytes<need) need=d->pcm_bytes;
    if(!need) return;
    u8 *p=M(d->pcm,d->pcm_bytes);
    if(m->output) m->output(m,(const s16 *)p,need/4);
    d->pcm_bytes-=need;
    memmove(p,p+need,d->pcm_bytes);
}

static u64 audio(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1);
    if(IS("SDL_GetCurrentAudioDriver")) return w_copy(m,"shared",7);
    if(IS("SDL_GetAudioDeviceName")) return w_copy(m,"PCM",4);
    if(IS("SDL_OpenAudioDeviceStream")){
        if(d->stream || !b || (GET(b,4)!=0x8010 && GET(b,4)!=8) || GET(b+4,4)!=2) return 0;
        u32 hz=(u32)GET(b+8,4);
        if(hz<8000 || hz>192000) return 0;
        d->pcm_u8=GET(b,4)==8;
        d->pcm=w_alloc(m,hz*4);
        if(!d->pcm) return 0;
        d->stream=0x53540001;d->rate=hz;d->paused=1;d->callback=A(2);d->user=A(3);
        d->pcm_bytes=d->locked=d->sample_rem=0;m->mix_frame=mix;
        return d->stream;
    }
    if(!a || a!=d->stream) return 0;
    if(IS("SDL_GetAudioStreamDevice")) return 3;
    if(IS("SDL_LockAudioStream")) d->locked++;
    if(IS("SDL_UnlockAudioStream") && d->locked) d->locked--;
    if(IS("SDL_ResumeAudioStreamDevice")) d->paused=0;
    if(IS("SDL_PauseAudioStreamDevice")) d->paused=1;
    if(IS("SDL_DestroyAudioStream")){
        w_free(m,d->pcm);d->stream=d->pcm=d->callback=0;
    }
    if(IS("SDL_PutAudioStreamData")){
        u32 n=U(2);
        if(!n) return 1;
        if(n%(4u>>d->pcm_u8) || n>((d->rate*4-d->pcm_bytes)>>d->pcm_u8)) return 0;
        if(d->pcm_u8){
            const u8 *src=R(b,n);
            s16 *dst=(s16 *)M(d->pcm+d->pcm_bytes,2ull*n);
            for(u32 j=0;j<n;j++) dst[j]=(s16)(((s32)src[j]-128)*256);
        }else memcpy(M(d->pcm+d->pcm_bytes,n),R(b,n),n);
        d->pcm_bytes+=n<<d->pcm_u8;
    }
    return 1;
}

static u64 wide(Machine *m,u64 a)
{
    wchar_t out[260];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,STR(a),-1,out,260);
    return n?w_copy(m,out,2ull*(u32)n):0;
}

u64 w_streams(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(strstr(name,"Audio")) return audio(m,name);
    if(IS("SDL_IOFromFile")){
        u64 path=wide(m,a),mode=wide(m,b);
        u64 h=path && mode?w_open(m,path,w_wide(m,mode)):0;
        w_free(m,path);w_free(m,mode);return h;
    }
    FILE *f=w_file(m,a);
    if(!f) return 0;
    if(IS("SDL_GetIOSize")){
        s64 old=_ftelli64(f);
        _fseeki64(f,0,SEEK_END);
        s64 n=_ftelli64(f);
        _fseeki64(f,old,SEEK_SET);return (u64)n;
    }
    if(IS("SDL_SeekIO")) return _fseeki64(f,(s64)b,(int)A(2))?BAD64:(u64)_ftelli64(f);
    if(IS("SDL_ReadIO")) return A(2)?fread(M(b,A(2)),1,A(2),f):0;
    if(IS("SDL_CloseIO")) return !w_files(m,"fclose");
    return 0;
}
