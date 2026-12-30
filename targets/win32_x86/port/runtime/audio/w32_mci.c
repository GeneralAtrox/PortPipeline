/* MCI transport is clocked by the shared mixer. Only scalar positions and
 * virtual paths survive rewind. The optional decoder is application-local. */
#include "w32_files.h"
#include "w32_loader.h"
#include "w32_history.h"
#include "w32_packs.h"
#include <mmsystem.h>

typedef struct { s64 frames; int rate,channels,format,sections,seekable; } Info;
typedef struct {
    u32 id,mode,track,format,notify,rate,count,at,end,phase;
    char path[260];
} Device;
typedef struct {
    void *file;
    Info info;
    u32 start,count;
    s16 pcm[8192];
    char path[260];
} Decoder;
static Device devices[2];
static Decoder cache[2];
static u32 volume=UINT32_MAX;
static HMODULE codec;
static void *(*open_file)(const char *,int,Info *);
static int (*close_file)(void *);
static s64 (*read_frames)(void *,s16 *,s64);
static s64 (*seek_frame)(void *,s64,int);

static int available(void)
{
    if (!codec) {
        codec=LoadLibraryExW(L"libsndfile_x64.dll",NULL,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!codec) return 0;
#define LOAD(fn,sym) do { FARPROC addr=GetProcAddress(codec,sym); memcpy(&fn,&addr,sizeof fn); } while (0)
        LOAD(open_file,"sf_open"); LOAD(close_file,"sf_close");
        LOAD(read_frames,"sf_readf_short"); LOAD(seek_frame,"sf_seek");
#undef LOAD
    }
    return open_file && close_file && read_frames && seek_frame;
}

static void drop(Decoder *c)
{
    if (c->file) close_file(c->file);
    c->file=NULL; c->count=0;
}

void w_music_close(void)
{
    drop(cache); drop(cache+1);
    if (codec) FreeLibrary(codec);
    codec=NULL;
}

void w_state_mci(Snapshot *s)
{
    SAVE(devices); SAVE(volume);
    if (s->load) { drop(cache); drop(cache+1); }
}

static int decode(Decoder *c,const char *name)
{
    if (c->file && !_stricmp(c->path,name)) return 1;
    WPath path;
    if (!available() || !w_path(&path,name,0)) return 0;
    const char *file=GetFileAttributesA(path.save)!=INVALID_FILE_ATTRIBUTES ? path.save : path.media;
    Info info={0};
    void *f=open_file(file,0x10,&info);
    if (!f) return 0;
    if (info.channels<1 || info.channels>2 || info.rate<1000 || info.rate>192000 ||
        info.frames<=0 || info.frames>INT32_MAX || !info.seekable) {
        close_file(f); return 0;
    }
    drop(c); c->file=f; c->info=info;
    strcpy_s(c->path,sizeof c->path,name);
    return 1;
}

static int select_track(Device *d,u32 track,const char *name)
{
    char path[260];
    if (!name) {
        if (track<2 || track>99) return 0;
        snprintf(path,sizeof path,GUEST_ROOT "MUSIC\\%02u.ogg",track);
        name=path;
    }
    Decoder *c=cache+(track ? 0 : 1);
    if (!decode(c,name)) return 0;
    strcpy_s(d->path,sizeof d->path,name);
    d->track=track; d->rate=(u32)c->info.rate; d->count=(u32)c->info.frames;
    d->end=d->count; d->at=d->phase=0;
    return 1;
}

static void notify(Device *d,u32 result)
{
    if (d->notify) {
        u32 msg[]={d->notify,MM_MCINOTIFY,result,d->id};
        d->notify=0; w_message(A_PostMessageA,msg);
    }
}

int w_music_mix(s32 mix[][2],u32 n,u32 rate)
{
    int active=0;
    for (u32 i=0;i<2;++i) {
        Device *d=devices+i;
        if (d->mode!=MCI_MODE_PLAY) continue;
        Decoder *c=cache+i;
        u32 before=d->at;
        int ok=decode(c,d->path);
        for (u32 j=0;ok && j<n && d->at<d->end;++j) {
            if (d->at-c->start>=c->count) {
                if (seek_frame(c->file,d->at,SEEK_SET)!=d->at) { ok=0; break; }
                c->start=d->at;
                s64 got=read_frames(c->file,c->pcm,4096);
                if (got<=0) { ok=0; break; }
                c->count=(u32)got;
            }
            u32 ch=(u32)c->info.channels;
            s16 *v=c->pcm+(d->at-c->start)*ch;
            for (u32 k=0;k<2;++k) {
                u32 gain=i ? 65535 : (volume>>(16*k))&65535;
                mix[j][k]+=(s32)v[k%ch]*(s32)gain/65535;
            }
            active=1;
            d->phase+=d->rate;
            d->at+=d->phase/rate; d->phase%=rate;
        }
        if (w_trace && !w_replaying && before<d->rate && d->at>=d->rate)
            fprintf(stderr,"mci advanced %s frames=%u rate=%u\n",d->path,d->at,d->rate);
        if (!ok || d->at>=d->end) {
            d->mode=MCI_MODE_STOP; d->at=d->end;
            notify(d,ok ? MCI_NOTIFY_SUCCESSFUL : MCI_NOTIFY_FAILURE);
        }
    }
    return active;
}

static u32 pack_time(const Device *d,u32 frame,int length)
{
    if (d->format==MCI_FORMAT_MILLISECONDS) return (u32)((u64)frame*1000/d->rate);
    u32 cd=(u32)(((u64)frame*75+d->rate-1)/d->rate);
    u32 msf=cd/4500+((cd/75%60)<<8)+((cd%75)<<16);
    return length || d->format==MCI_FORMAT_MSF ? msf : (msf<<8)|d->track;
}

static u32 unpack(const Device *d,u32 time)
{
    u64 value;
    if (d->format==MCI_FORMAT_MILLISECONDS) value=(u64)time*d->rate/1000;
    else {
        if (d->format==MCI_FORMAT_TMSF) time>>=8;
        u32 cd=((time&255)*60+((time>>8)&255))*75+((time>>16)&255);
        value=(u64)cd*d->rate/75;
    }
    return value>d->count ? d->count : (u32)value;
}

static u32 status(Device *d,u32 flags,u32 p)
{
    u32 item=rd32(p+8),value;
    Device temp=*d;
    if ((flags&MCI_TRACK) && d->track && rd32(p+12)!=d->track) {
        if (!select_track(&temp,rd32(p+12),NULL)) return MCIERR_OUTOFRANGE;
        d=&temp;
    }
    switch (item) {
    case MCI_STATUS_LENGTH: value=pack_time(d,d->count,1); break;
    case MCI_STATUS_POSITION: value=pack_time(d,flags&(MCI_TRACK|MCI_STATUS_START) ? 0 : d->at,0); break;
    case MCI_STATUS_MODE: value=d->mode; break;
    case MCI_STATUS_MEDIA_PRESENT: case MCI_STATUS_READY: value=1; break;
    case MCI_STATUS_TIME_FORMAT: value=d->format; break;
    case MCI_STATUS_CURRENT_TRACK: value=d->track ? d->track : 1; break;
    case MCI_STATUS_NUMBER_OF_TRACKS:
        value=1;
        if (d->track) for (u32 i=2;i<=99;++i) {
            WPath path; char name[32];
            snprintf(name,sizeof name,GUEST_ROOT "MUSIC\\%02u.ogg",i);
            if (!w_path(&path,name,0) || GetFileAttributesA(path.media)==INVALID_FILE_ATTRIBUTES) break;
            value=i;
        }
        break;
    default: return MCIERR_UNSUPPORTED_FUNCTION;
    }
    wr32(p+4,value); return 0;
}

static u32 command(u32 id,u32 msg,u32 flags,u32 p)
{
    Device *d=devices+(id==2);
    if (msg==MCI_OPEN) {
        if (!p) return MCIERR_NULL_PARAMETER_BLOCK;
        u32 type=flags&MCI_OPEN_TYPE ? rd32(p+8) : 0;
        int cd=flags&MCI_OPEN_TYPE_ID ? (type&65535)==MCI_DEVTYPE_CD_AUDIO :
            type>65535 && !_stricmp(w_str(type),"cdaudio");
        const char *name=!cd && (flags&MCI_OPEN_ELEMENT) && rd32(p+12) ? w_str(rd32(p+12)) : NULL;
        d=devices+(!cd);
        if (d->id) return MCIERR_DEVICE_OPEN;
        if ((!cd && !name) || !select_track(d,cd ? 2 : 0,name)) return MCIERR_DEVICE_NOT_READY;
        d->id=cd ? 1 : 2; d->mode=MCI_MODE_STOP; d->format=cd ? MCI_FORMAT_MSF : 0;
        wr32(p+4,d->id); return 0;
    }
    if (!id || id!=d->id) return MCIERR_INVALID_DEVICE_ID;
    switch (msg) {
    case MCI_CLOSE: notify(d,MCI_NOTIFY_ABORTED); *d=(Device){0}; return 0;
    case MCI_PAUSE: d->mode=MCI_MODE_PAUSE; return 0;
    case MCI_RESUME: d->mode=MCI_MODE_PLAY; return 0;
    case MCI_STOP: notify(d,MCI_NOTIFY_ABORTED); d->mode=MCI_MODE_STOP; return 0;
    case MCI_SET:
        if (flags&MCI_SET_TIME_FORMAT) {
            u32 f=rd32(p+4);
            if (f!=MCI_FORMAT_TMSF && f!=MCI_FORMAT_MSF && f!=0) return MCIERR_BAD_TIME_FORMAT;
            d->format=f;
        }
        return 0;
    case MCI_STATUS: return status(d,flags,p);
    case MCI_SEEK: case MCI_PLAY: {
        int seek=msg==MCI_SEEK;
        u32 pos=flags&(seek ? MCI_TO : MCI_FROM) ? rd32(p+4) : 0;
        if (d->format==MCI_FORMAT_TMSF && (pos&255) && (pos&255)!=d->track &&
            !select_track(d,pos&255,NULL)) return MCIERR_OUTOFRANGE;
        notify(d,MCI_NOTIFY_ABORTED);
        if (flags&(seek ? MCI_TO : MCI_FROM)) d->at=unpack(d,pos);
        else if (seek) d->at=flags&MCI_SEEK_TO_END ? d->count : 0;
        d->phase=0;
        if (seek) { d->mode=MCI_MODE_STOP; return 0; }
        d->end=flags&MCI_TO ? unpack(d,rd32(p+8)) : d->count;
        if (flags&MCI_NOTIFY) d->notify=rd32(p);
        d->mode=MCI_MODE_PLAY;
        if (w_trace) fprintf(stderr,"mci play %s [%u,%u)\n",d->path,d->at,d->end);
        return 0;
    }
    default: return MCIERR_UNSUPPORTED_FUNCTION;
    }
}

static u32 string_command(const char *cmd,u32 callback)
{
    if (!_strnicmp(cmd,"open waveaudio!",15)) {
        const char *name=cmd+15;
        size_t len=strcspn(name," ");
        if (!len || len>=260 || _strnicmp(name+len," alias connectsound",19)) return MCIERR_UNRECOGNIZED_COMMAND;
        char path[260]; memcpy(path,name,len); path[len]=0;
        u32 p=w_thread->cpu.esp-48;
        wr32(p+12,w_string(path));
        return command(0,MCI_OPEN,MCI_OPEN_ELEMENT,p);
    }
    if (!_strnicmp(cmd,"play connectsound",17)) {
        u32 p=w_thread->cpu.esp-48; wr32(p,callback); wr32(p+4,0);
        return command(2,MCI_PLAY,MCI_FROM|(strstr(cmd,"notify") ? MCI_NOTIFY : 0),p);
    }
    if (!_strnicmp(cmd,"stop connectsound",17)) return command(2,MCI_STOP,0,0);
    if (!_strnicmp(cmd,"close connectsound",18)) return command(2,MCI_CLOSE,0,0);
    return MCIERR_UNRECOGNIZED_COMMAND;
}

u32 w_mci(WApi api,const u32 *a)
{
    if (api==A_mciSendCommandA) return command(a[0],a[1],a[2],a[3]);
    if (api==A_mciSendStringA) return string_command(w_str(a[0]),a[3]);
    if (api==A_mciGetErrorStringA)
        return a[2] && (u32)mciGetErrorStringA(a[0],(char *)w_ptr(a[1],a[2],1),a[2]);
    if (api==A_auxGetNumDevs) return 1;
    if (a[0]) return MMSYSERR_BADDEVICEID;
    if (api==A_auxSetVolume) { volume=a[1]; return 0; }
    AUXCAPSA caps={1,1,0x100,"Virtual CD",AUXCAPS_CDAUDIO,0,AUXCAPS_VOLUME|AUXCAPS_LRVOLUME};
    u32 n=a[2]<sizeof caps ? a[2] : sizeof caps;
    if (!a[1] || !n) return MMSYSERR_INVALPARAM;
    memcpy(w_ptr(a[1],n,1),&caps,n); return 0;
}
