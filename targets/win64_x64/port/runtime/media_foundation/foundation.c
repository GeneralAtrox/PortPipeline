/* Guest-only Media Foundation. No host files, devices, transforms or codecs. */
#include "mf.h"
#include "iids.h"

static u32 reader(Machine *m,Object *o,u32 k)
{
    u32 stream=U(1);
    if(stream && stream<0xfffffffcu) return 0xc00d36b3;
    if(k==3) return output(m,A(2),4,o->flags);
    if(k==4){o->flags=U(2)!=0;return 0;}
    if(k==5 || k==6){
        if(output(m,A(k==5?3:2),8,0)) return PTRERR;
        return 0xc00d36b9; /* no media types */
    }
    if(o->callback && (k==9 || k==10)){
        if(k==9 && (A(3) || A(4) || A(5) || A(6))) return INVALID;
        return mf_read_async(m,o,k==10);
    }
    if(k==9){
        u64 index=A(3),flags=A(4),ts=A(5),sample=A(6);
        if((index && !WRITE(index,4)) || !WRITE(flags,4) || (ts && !WRITE(ts,8)) ||
           !WRITE(sample,8)) return PTRERR;
        if(index) PUT(index,4,0);
        PUT(flags,4,2); /* MF_SOURCE_READERF_ENDOFSTREAM */
        if(ts) PUT(ts,8,0);
        PUT(sample,8,0);return 0;
    }
    if(k==10) return 0;
    return UNSUPPORTED;
}

u64 w_mf_method(Machine *m,u32 k)
{
    Object *o=mf_find(m,A(0),0);
    if(!o) return INVALID;
    u32 kind=o->kind;
    int attributes=kind==ATTR || kind==TYPE || kind==SAMPLE || kind==EVENT;
    if(!k){
        u8 *id=READ(A(1),16);
        if(!id || output(m,A(2),8,0)) return PTRERR;
        if(!memcmp(id,iid[0],16) || !memcmp(id,iid[kind],16) ||
           (attributes && !memcmp(id,iid[ATTR],16)) ||
           (kind==CLOCK && !memcmp(id,iid[11],16)) ||
           (kind==SESSION && !memcmp(id,iid[12],16))) return mf_return(m,A(2),o->self);
        return 0x80004002;
    }
    if(k==1) return ++o->refs;
    if(k==2) return mf_release(m,o);
    if(attributes && (k<=32 || kind==TYPE || kind==ATTR)) return mf_attributes(m,o,k);
    if(kind==SAMPLE || kind==BUFFER) return mf_sample(m,o,k);
    if(kind==READER) return reader(m,o,k);
    return mf_events(m,o,k);
}
static u32 factory(Machine *m,u32 kind,u64 out,u32 size,u32 mask)
{
    if(output(m,out,8,0)) return PTRERR;
    if(kind==BUFFER && (!size || mask>65535 || (mask&(mask+1)))) return INVALID;
    Object *o=kind==BUFFER?mf_buffer(m,size,mask):mf_new(m,kind);
    if(!o) return NOMEM;
    if(kind==SESSION){
        Object *clock=mf_new(m,CLOCK);
        if(!clock){mf_release(m,o);return NOMEM;}
        o->object=clock->self;
    }
    PUT(out,8,o->self);
    return 0;
}
static u32 copy_image(Machine *m)
{
    u64 dst=A(0),src=A(2);
    u32 width=U(4),height=U(5);
    if(height>65536 || !height || !width || (u64)width*height>m->capacity) return INVALID;
    for(int pass=0;pass<2;pass++) for(u32 j=0;j<height;j++){
        u64 d=dst+(u64)(s64)(s32)U(1)*j,s=src+(u64)(s64)(s32)U(3)*j;
        if(!READ(s,width) || !WRITE(d,width)) return PTRERR;
        if(pass) memmove(M(d,width),R(s,width),width);
    }
    return 0;
}
static u32 stride(Machine *m)
{
    u32 format=U(0),width=U(1),bytes;
    switch(format){
    case 20:bytes=3;break; /* D3DFMT_R8G8B8 */
    case 21:case 22:bytes=4;break;
    case 23:case 24:case 0x32595559:bytes=2;break;
    case 0x3231564e:case 0x30323449:case 0x32315659:bytes=1;break;
    default:return 0xc00d36b4;
    }
    if(!width || width>(INT32_MAX-3u)/bytes) return INVALID;
    u32 pitch=bytes*width;
    if(format<25) pitch=(pitch+3)&~3u;
    return output(m,A(2),4,pitch);
}
u64 w_media_foundation(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("MFFrameRateToAverageTimePerFrame")){
        if(!U(0) || !U(1)) return INVALID;
        return output(m,c,8,(10000000ull*U(1)+U(0)/2)/U(0));
    }
    if(IS("MFCopyImage")) return copy_image(m);
    if(IS("MFGetStrideForBitmapInfoHeader")) return stride(m);
    Foundation *f=foundation(m);
    if(!f) return NOMEM;
    if(IS("MFStartup")){
        if(U(0)!=0x20070 && U(0)!=0x10070) return 0xc00d36e3;
        if(U(1)>1) return INVALID;
        f->started++;return 0;
    }
    if(!f->started) return 0xc00d36b0;
    if(IS("MFCreateAttributes")) return factory(m,ATTR,a,0,0);
    if(IS("MFCreateMediaType")) return factory(m,TYPE,a,0,0);
    if(IS("MFCreateSample")) return factory(m,SAMPLE,a,0,0);
    if(IS("MFCreateMemoryBuffer")) return factory(m,BUFFER,b,U(0),0);
    if(IS("MFCreateAlignedMemoryBuffer")) return factory(m,BUFFER,c,U(0),U(1));
    if(IS("MFCreateEventQueue")) return factory(m,QUEUE,a,0,0);
    if(IS("MFCreateMediaSession")) return factory(m,SESSION,b,0,0);
    if(IS("MFCreateSourceReaderFromURL") || IS("MFCreateSourceReaderFromMediaSource")){
        if(!READ(a,IS("MFCreateSourceReaderFromURL")?2:8)) return INVALID;
        Object *attrs=mf_find(m,b,ATTR);
        if(b && !attrs) return INVALID;
        u64 cb=attrs?mf_reader_callback(m,attrs):0;
        u32 hr=factory(m,READER,c,0,0);
        if(!hr && cb){
            Object *o=mf_find(m,GET(c,8),READER);
            o->callback=cb;mf_ref(m,cb,1);
        }
        return hr;
    }
    if(IS("MFCreateWaveFormatExFromMFMediaType")) return mf_wave(m,mf_find(m,a,TYPE));
    if(IS("MFEnumDeviceSources") || IS("MFTEnumEx")){
        u64 list=IS("MFTEnumEx")?A(4):b,count=IS("MFTEnumEx")?A(5):c;
        if(!WRITE(list,8) || !WRITE(count,4)) return PTRERR;
        PUT(list,8,0);PUT(count,4,0);return 0;
    }
    if(IS("MFShutdown") || IS("MFInvokeCallback") || IS("MFPutWorkItem") ||
       IS("MFPutWaitingWorkItem") || IS("MFCreateAsyncResult")) return mf_async(m,name);
    /* Sink, topology, capture, source resolution and GPU services are unavailable. */
    u64 out;
    if(IS("MFCreateDXGIDeviceManager")){
        if(output(m,a,4,0)) return PTRERR;
        out=b;
    }else if(IS("MFCreateDeviceSource") || IS("MFCreateTopologyNode")) out=b;
    else if(IS("MFCreateSampleGrabberSinkActivate")) out=c;
    else if(IS("MFGetService") || IS("MFCreateSinkWriterFromURL")) out=A(3);
    else if(IS("MFCreateAudioRendererActivate") || IS("MFCreateTopology") || IS("MFCreateSourceResolver")) out=a;
    else return UNSUPPORTED;
    return output(m,out,8,0)?PTRERR:UNSUPPORTED;
}
