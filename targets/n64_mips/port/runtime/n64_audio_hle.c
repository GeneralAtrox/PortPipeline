#include "n64_audio.h"

int nead;
typedef struct {
    u8 buf[4096];
    u32 input,output,count,aux[3],loop,seg[16],voice;
    s16 book[256],volume[2],goal[2],dry,wet;
    s32 ramp[2];
    u16 env[3],step[3];
} Mixer;
static Mixer a;

static s16 sample(u32 pos) { return (s16)be16(a.buf+(pos&4094)); }
static void store(u32 pos,s64 x) { put16(a.buf+(pos&4094),(u16)clamp16(x)); }
static int fits(u32 pos,u32 n) { return pos<4096 && n<=4096-pos; }
static void transfer(u32 pos,u32 addr,u32 n,int save) {
    u8 *p=span(addr,n);
    if (!p || !fits(pos,n)) return;
    if (save) memcpy(p,a.buf+pos,n);
    else memcpy(a.buf+pos,p,n);
}
static void adpcm(u32 flags,u32 addr) {
    u32 src=a.input,dst=a.output;
    if (!fits(dst,32)) return;
    if (flags&1) memset(a.buf+dst,0,32);
    else transfer(dst,flags&2?a.loop:addr,32,0);
    dst+=32;
    for (u32 n=0;n<a.count;n+=32) {
        u32 h=a.buf[src++&4095],bits=flags&4?2:4,shift=h>>4;
        s16 *coef=a.book+(h&15)*16;
        for (int half=0;half<2;half++) {
            s32 residual[8];
            s32 p=sample(dst-4),q=sample(dst-2);
            for (u32 j=0;j<8;j++) {
                u32 code=a.buf[(src+j*bits/8)&4095]>>(8-bits-(j*bits%8));
                s32 value=(s32)(code<<(32-bits))>>(32-bits);
                residual[j]=value*(1<<(shift>16-bits?16-bits:shift));
                s64 x=(s64)p*coef[j]+(s64)q*coef[8+j]+(s64)residual[j]*2048;
                for (u32 k=0;k<j;k++) x+=(s64)residual[k]*coef[8+j-1-k];
                store(dst,x>>11);
                dst+=2;
            }
            src+=bits;
        }
    }
    transfer(dst-32,addr,32,1);
}
static void resample(u32 flags,u32 pitch,u32 addr) {
    u32 src=a.input-8,phase=0;
    u8 *state=span(addr,10);
    if (!state) return;
    if (!(flags&1)) phase=be16(state+8);
    for (u32 j=0;j<8;j+=2) store(src+j,flags&1?0:(s16)be16(state+j));
    for (u32 i=0;i<a.count;i+=2) {
        s64 x=sample(src+2),y=sample(src+4);
        store(a.output+i,x+(((y-x)*phase)>>16));
        phase+=pitch*2;
        src+=2*(phase>>16);
        phase&=65535;
    }
    for (u32 j=0;j<8;j+=2) put16(state+j,(u16)sample(src+j));
    put16(state+8,(u16)phase);
}
/* POLEF, the filter libultra's reverb low-pass runs: y[n] = g*x[n] + h1*y[n-2] + h2*y[n-1] in Q14, clamped.
 * The book LOADADPCM left holds eight h1 then eight h2: that recursion unrolled over an 8-sample block, so
 * h2[j] also weighs (times g) the input j+1 samples back in the block. The state is the last four outputs
 * (POLEF_STATE, 8 bytes); the newest two seed the next call unless A_INIT. */
static void polef(u32 flags,s16 gain,u32 addr) {
    u8 *state=span(addr,8);
    u32 bytes=(a.count+15)&~15u;
    if (!state || !bytes || !fits(a.input,bytes) || !fits(a.output,bytes)) return;
    s32 l1=0,l2=0;
    if (!(flags&1)) { l1=(s16)be16(state+4); l2=(s16)be16(state+6); }
    for (u32 n=0;n<bytes;n+=16) {
        s16 x[8];
        for (u32 j=0;j<8;j++) x[j]=sample(a.input+n+2*j);
        for (u32 j=0;j<8;j++) {
            s64 v=(s64)gain*x[j]+(s64)a.book[j]*l1+(s64)a.book[8+j]*l2;
            for (u32 k=0;k<j;k++) v+=(((s64)a.book[8+j-1-k]*gain)>>14)*x[k];
            store(a.output+n+2*j,v>>14);
        }
        l1=sample(a.output+n+12); l2=sample(a.output+n+14);
    }
    memcpy(state,a.buf+a.output+bytes-8,8);
}
typedef struct {
    s32 volume[2],goal[2],ramp[2];
    s16 dry,wet;
} Envelope;
static void envelope(u32 flags,u32 state) {
    u8 *p=span(state,sizeof(Envelope));
    if (!p) return;
    Envelope e;
    if (flags&1) {
        for (int i=0;i<2;i++) {
            e.volume[i]=a.volume[i]*65536;
            e.goal[i]=a.goal[i]*65536;
            e.ramp[i]=a.ramp[i];
        }
        e.dry=a.dry; e.wet=a.wet;
    } else memcpy(&e,p,sizeof(e));
    float gain=voice_gain(state);
    for (u32 j=0;j<a.count;j+=16) {
        for (int ch=0;ch<2;ch++) {
            s64 v=e.volume[ch],goal=e.goal[ch],end=v*e.ramp[ch]>>16;
            if (v<=goal && end>=goal) end=goal;
            if (v>=goal && end<=goal) end=goal;
            if (v==goal) end=goal;
            end=(s64)clamp16(end>>16)*65536;
            u32 dst=ch?a.aux[0]:a.output,send=a.aux[ch+1];
            for (u32 k=0;k<8 && j+2*k<a.count;k++) {
                u32 off=j+2*k;
                s64 vol=(v+(end-v)*(k+1)/8)>>16;
                s64 s=(s64)((float)sample(a.input+off)*gain)*vol>>15;
                store(dst+off,sample(dst+off)+(s*e.dry>>15));
                if (flags&8) store(send+off,sample(send+off)+(s*e.wet>>15));
            }
            e.volume[ch]=(s32)end;
        }
    }
    memcpy(p,&e,sizeof(e));
}
static void stereo(u32 left,u32 right,u32 dst,u32 count) {
    for (u32 i=0;i<count;i+=2) {
        store(dst+2*i,sample(left+i));
        store(dst+2*i+2,sample(right+i));
    }
}
static void mix(u32 src,u32 dest,u32 n,s16 gain,int sum) {
    for (u32 j=0;j<n;j+=2) {
        s64 v=(s64)sample(src+j)*gain>>15;
        store(dest+j,v+(sum?sample(dest+j):0));
    }
}
/* MK uses the last SETBUFF for INTERLEAVE and keeps the send level
 * constant. SF uses an additional send ramp and a separate ADDMIXER. */
static void nead_envelope(u32 w,u32 b) {
    u32 start=(w>>12)&4080, count=(w>>8)&255;
    float gain=voice_gain(a.voice);
    for (u32 i=0;i<count;i++) {
        s64 x=(s64)((float)sample(start+2*i)*gain);
        for (u32 ch=0;ch<2;ch++) {
            u32 dry=((b>>(24-8*ch))&255)*16+2*i;
            u32 send=ch^((w>>4)&1);
            u32 wet=((b>>(8-8*send))&255)*16+2*i;
            s64 y=x*a.env[ch]>>16;
            if (w&(2u>>ch)) y=~y;
            s64 z=y*a.env[2]>>16;
            if (nead==2 && (w&(8u>>ch))) z=~z;
            store(dry,sample(dry)+y);
            store(wet,sample(wet)+z);
        }
        if (i%8==7) for (int j=0;j<3;j++) a.env[j]+=a.step[j];
    }
}
static int nead_command(u32 w,u32 b) {
    u32 n=(w>>12)&4080,pos=w&4095,addr=b&0xffffff;
    switch (w>>24) {
    case 4:
        for (u32 i=0;i<n;i+=2) {
            u32 d=(b&65535)+i;
            store(d,sample(d)+sample((b>>16)+i));
        }
        break;
    case 12: mix(b>>16,b&65535,n,clamp16((s64)((float)(s16)w*reverb_gain())),1); break;
    case 13: stereo(b>>16,b&65535,n?pos:a.output,n?n:a.count); break;
    case 17:
        for (u32 i=0;i<(w&65535);i++) store((b&65535)+2*i,sample((b>>16)+4*i));
        break;
    case 18:
        a.env[2]=(u16)((w>>8)&0xff00); a.step[2]=nead==2?(u16)w:0;
        a.step[0]=(u16)(b>>16); a.step[1]=(u16)b;
        break;
    case 19: nead_envelope(w,b); break;
    case 26: {
        u32 length=b&65535,dest=b>>16;
        for (u32 i=0;i<((w>>16)&255) && fits(pos,length) && fits(dest,length);i++) {
            memmove(a.buf+dest,a.buf+pos,length);
            dest+=length;
        }
        break;
    }
    case 20: case 21: transfer(pos,addr,n,w>>24==21); break;
    case 22: a.env[0]=(u16)(b>>16); a.env[1]=(u16)b; break;
    default: return 0;
    }
    return 1;
}
/* N_AUDIO uses fixed 184-sample blocks. ADPCM and resampling put the
 * state address in the first word, the second word is packed parameters. */
static int naudio(u32 w,u32 b) {
    u32 op=w>>24,state=w&0xffffff,addr=b&0xffffff,flags=w>>16&255;
    switch (op) {
    case 1:
        a.input=b>>12&15;
        a.output=b&4095;
        a.count=b>>16&4095;
        adpcm(b>>28,state);
        break;
    case 3:
        a.input=0; a.count=368;
        a.output=0x4e0; a.aux[0]=0x650; a.aux[1]=0x7c0; a.aux[2]=0x930;
        a.volume[1]=(s16)w;
        envelope(flags|8,addr);
        break;
    case 4: case 6: transfer(w&4095,addr,w>>12&4095,op==6); break;
    case 5:
        a.input=b>>2&4095;
        a.output=(b&3)?0x170:0;
        a.count=368;
        resample(b>>30,b>>14&65535,state);
        break;
    case 9:
        if (flags&2) {
            a.volume[0]=(s16)w; a.dry=(s16)(b>>16); a.wet=(s16)b;
        } else {
            int ch=(flags&4)!=0;
            a.goal[ch]=(s16)w; a.ramp[ch]=(s32)b;
        }
        break;
    case 12: mix(b>>16,b&65535,368,(s16)w,1); break;
    case 13: stereo(0x4e0,0x650,0,368); break;
    default: return 0;
    }
    return 1;
}
void audio_task(u32 data,u32 size) {
    u8 *list=span(data,size);
    if (!list) return;
    memset(&a,0,sizeof(a));
    for (u32 i=0;i+8<=size;i+=8) {
        u32 w=be32(list+i),b=be32(list+i+4),flags=w>>16&255,op=w>>24;
        u32 pos=w&65535,n=b&65535,dst=b>>16,addr=(b&0xffffff)+a.seg[b>>24&15];
        if (nead==3 ? naudio(w,b) : nead && nead_command(w,b)) continue;
        /* The nead ABI reuses 3, 6, 7 and 9 for commands the ABI1 cases below
         * do not mean (7 is a filter, not a segment). Taking 7 as a segment
         * made Ocarina of Time's ADPCM state land on loaded object data. */
        if (nead && (op==3 || op==6 || op==7 || op==9)) continue;
        switch (op) {
        case 1: adpcm(flags,addr); break;
        case 2: if (fits(pos,n)) memset(a.buf+pos,0,n); break;
        case 3: envelope(flags,addr); break;
        case 4: case 6: transfer(op==4?a.input:a.output,addr,a.count,op==6); break;
        case 5: a.voice=addr; resample(flags,pos,addr); break;
        case 7: a.seg[b>>24&15]=b&0xffffff; break;
        case 8:
            if (flags&8) { a.aux[0]=pos; a.aux[1]=dst; a.aux[2]=n; }
            else { a.input=pos; a.output=dst; a.count=n; }
            break;
        case 9: {
            int ch=flags&2?0:1;
            if (flags&8) { a.dry=(s16)pos; a.wet=(s16)n; }
            else if (flags&4) a.volume[ch]=(s16)pos;
            else { a.goal[ch]=(s16)pos; a.ramp[ch]=(s32)b; }
            break;
        }
        case 10:
            if (fits(pos,n) && fits(dst,n)) memmove(a.buf+dst,a.buf+pos,n);
            break;
        case 11: {
            u8 *p=span(addr,pos);
            if (p) for (u32 j=0;j+2<=pos && j<512;j+=2) a.book[j/2]=(s16)be16(p+j);
            break;
        }
        case 12: mix(dst,n,a.count,clamp16((s64)((float)(s16)pos*reverb_gain())),1); break;
        case 13: stereo(dst,n,a.output,a.count); break;
        case 14: if (!nead) polef(flags,(s16)pos,addr); break;
        case 15: a.loop=addr; break;
        }
    }
}
