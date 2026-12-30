/* Guest stream state is plain data. Recreate the system codec for each
 * synchronous block, with private formats, buffers and header. */
#include "w32_history.h"
#include "w32_packs.h"
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>
#pragma comment(lib,"msacm32.lib")

typedef union { WAVEFORMATEX fmt; u8 bytes[256]; } Format;
typedef struct { u32 id; Format src,dst; u32 headers[32]; } Stream;
/* A failed Close leaves the stream valid until Unprepare. Some legacy
 * callers ignore the error. Keep a bounded pool, snapshot only its used prefix. */
enum { STREAMS=4096 };
static Stream pool[STREAMS];
static u32 serial,used;

void w_state_acm(Snapshot *s)
{
    SAVE(serial); SAVE(used);
    if (used) w_bytes(s,pool,used*sizeof *pool);
}

static int format(Format *f,u32 p)
{
    if (!p || !w_span(p,16,0)) return 0;
    u32 tag=rd16(p),channels=rd16(p+2),rate=rd32(p+4),align=rd16(p+12);
    if (!channels || channels>2 || !rate || rate>192000 || !align) return 0;
    if (tag!=1 && tag!=2 && tag!=0x11 && tag!=0x50 && tag!=0x55) return 0;
    if (tag!=1 && !w_span(p,18,0)) return 0;
    if (tag==1 && (rd16(p+14)!=8 && rd16(p+14)!=16 && rd16(p+14)!=24 && rd16(p+14)!=32))
        return 0;
    if (tag==1 && (align!=channels*(rd16(p+14)/8) || rd32(p+8)!=align*rate)) return 0;
    u32 n=tag==1 ? 16 : 18+rd16(p+16);
    if (n>sizeof *f || !w_span(p,n,0) || (tag==2 && (n<22 || n<22+4*rd16(p+20)))) return 0;
    if (tag==2 || tag==0x11) {
        u32 prefix=(tag==2 ? 7u : 4u)*channels;
        if (n<20 || rd16(p+14)!=4 || align<=prefix || (tag==2 && !rd16(p+20))) return 0;
        if (rd16(p+18)!=(align-prefix)*2/channels+(tag==2 ? 2u : 1u)) return 0;
    }
    memset(f,0,sizeof *f);
    memcpy(f,w_ptr(p,n,0),n);
    return 1;
}

static u32 suggest(const u32 *a)
{
    Format src,dst={0};
    if (a[0] || !format(&src,a[1]) || !a[2] || a[3]<16) return MMSYSERR_INVALPARAM;
    u32 n=a[3]<sizeof dst ? a[3] : (u32)sizeof dst;
    if (!w_span(a[2],n,1)) return MMSYSERR_INVALPARAM;
    memcpy(&dst,w_ptr(a[2],16,0),16);
    if ((a[4]&ACM_FORMATSUGGESTF_WFORMATTAG) && dst.fmt.wFormatTag!=WAVE_FORMAT_PCM) return ACMERR_NOTPOSSIBLE;
    if (!(a[4]&ACM_FORMATSUGGESTF_WFORMATTAG)) dst.fmt.wFormatTag=WAVE_FORMAT_PCM;
    MMRESULT result=acmFormatSuggest(NULL,&src.fmt,&dst.fmt,n,a[4]|ACM_FORMATSUGGESTF_WFORMATTAG);
    if (!result) memcpy(w_ptr(a[2],n,1),&dst,n);
    return result;
}

/* PE32 ACMSTREAMHEADER includes dwSrcUser at +24 and dwDstUser at +40.
 * Neither belongs to the driver, even when the fields are zero. */
enum { SRC=12, SRC_LEN=16, SRC_USED=20, DST=28, DST_LEN=32, DST_USED=36 };

/* A prepared guest header owns no host pointers. Revalidate on every
 * conversion, since the guest may release a mapping between calls. */
static int buffers(u32 p)
{
    u32 src=rd32(p+SRC_LEN),dst=rd32(p+DST_LEN);
    return src && dst && src<=0x1000000 && dst<=0x1000000 &&
        w_span(rd32(p+SRC),src,0) && w_span(rd32(p+DST),dst,1);
}

static u32 convert(HACMSTREAM h,u32 p,u32 flags)
{
    ACMSTREAMHEADER hdr={0};
    hdr.cbStruct=sizeof hdr;
    hdr.cbSrcLength=rd32(p+SRC_LEN); hdr.cbDstLength=rd32(p+DST_LEN);
    hdr.pbSrc=malloc(hdr.cbSrcLength); hdr.pbDst=malloc(hdr.cbDstLength);
    MMRESULT result=MMSYSERR_NOMEM;
    if (hdr.pbSrc && hdr.pbDst) {
        memcpy(hdr.pbSrc,w_ptr(rd32(p+SRC),hdr.cbSrcLength,0),hdr.cbSrcLength);
        result=acmStreamPrepareHeader(h,&hdr,0);
        if (!result) {
            result=acmStreamConvert(h,&hdr,flags);
            if (!result && (hdr.cbSrcLengthUsed>hdr.cbSrcLength || hdr.cbDstLengthUsed>hdr.cbDstLength))
                result=MMSYSERR_ERROR;
            if (!result) {
                if (hdr.cbDstLengthUsed) memcpy(w_ptr(rd32(p+DST),hdr.cbDstLengthUsed,1),hdr.pbDst,hdr.cbDstLengthUsed);
                wr32(p+SRC_USED,hdr.cbSrcLengthUsed); wr32(p+DST_USED,hdr.cbDstLengthUsed);
                wr32(p+4,rd32(p+4)|ACMSTREAMHEADER_STATUSF_DONE);
            }
            acmStreamUnprepareHeader(h,&hdr,0);
        }
    }
    free(hdr.pbSrc); free(hdr.pbDst);
    return result;
}

u32 w_acm(WApi api,const u32 *a)
{
    if (api==A_acmFormatSuggest) return suggest(a);
    HACMSTREAM h=NULL;
    Stream *m=NULL;
    if (api==A_acmStreamOpen) {
        Stream init={0};
        int query=(a[7]&ACM_STREAMOPENF_QUERY)!=0;
        if (a[1] || a[4] || a[5] || (a[7]&~(ACM_STREAMOPENF_QUERY|ACM_STREAMOPENF_NONREALTIME)))
            return MMSYSERR_NOTSUPPORTED;
        if (!query && !w_span(a[0],4,1)) return MMSYSERR_INVALPARAM;
        if (!format(&init.src,a[2]) || !format(&init.dst,a[3])) return ACMERR_NOTPOSSIBLE;
        MMRESULT result=acmStreamOpen(NULL,NULL,&init.src.fmt,&init.dst.fmt,NULL,0,0,a[7]|ACM_STREAMOPENF_QUERY);
        if (result || query) return result;
        for (u32 i=0;i<STREAMS;++i) if (i==used || !pool[i].id) {
            if (i==used) ++used;
            pool[i]=init; pool[i].id=0x74000000u+(++serial);
            wr32(a[0],pool[i].id); return 0;
        }
        return MMSYSERR_NOMEM;
    }
    for (u32 i=0;i<used;++i) if (a[0] && pool[i].id==a[0]) m=pool+i;
    if (!m) return MMSYSERR_INVALHANDLE;
    if (api==A_acmStreamClose) {
        if (a[1]) return MMSYSERR_INVALFLAG;
        for (u32 i=0;i<32;++i) if (m->headers[i]) return MMSYSERR_INVALPARAM;
        m->id=0;
        while (used && !pool[used-1].id) --used;
        return 0;
    }
    u32 p=a[1];
    if (api==A_acmStreamSize) {
        if (a[3]>1) return MMSYSERR_INVALFLAG;
        if (!p || !w_span(a[2],4,1)) return MMSYSERR_INVALPARAM;
    } else {
        if (!w_span(p,84,1) || rd32(p)<84) return MMSYSERR_INVALPARAM;
        if (api!=A_acmStreamConvert && a[2]) return MMSYSERR_INVALFLAG;
        u32 *slot=NULL,*empty=NULL;
        for (u32 i=0;i<32;++i) {
            if (m->headers[i]==p) slot=m->headers+i;
            if (!m->headers[i]) empty=m->headers+i;
        }
        if (api==A_acmStreamPrepareHeader) {
            if (!buffers(p)) return MMSYSERR_INVALPARAM;
            if (!slot && !empty) return MMSYSERR_NOMEM;
            if (!slot) *empty=p;
            wr32(p+4,ACMSTREAMHEADER_STATUSF_PREPARED); return 0;
        }
        if (!slot) return ACMERR_UNPREPARED;
        if (api==A_acmStreamUnprepareHeader) {
            *slot=0; wr32(p+4,rd32(p+4)&~ACMSTREAMHEADER_STATUSF_PREPARED); return 0;
        }
        if (!buffers(p)) return MMSYSERR_INVALPARAM;
    }
    MMRESULT result=acmStreamOpen(&h,NULL,&m->src.fmt,&m->dst.fmt,NULL,0,0,ACM_STREAMOPENF_NONREALTIME);
    if (result) return result;
    if (api==A_acmStreamSize) {
        DWORD bytes=0;
        result=acmStreamSize(h,p,&bytes,a[3]);
        if (!result) wr32(a[2],bytes);
    } else result=convert(h,p,a[2]);
    acmStreamClose(h,0);
    return result;
}
