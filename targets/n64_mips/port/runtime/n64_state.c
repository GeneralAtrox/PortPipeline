#include "n64_state.h"
#include "n64_audio.h"
#include "n64_gbi.h"
#include "save_state.h"
#include "cart.h"
#include <stddef.h>

/* File states must never replace the cartridge save or a player's pak.
 * In-memory rollback tokens additionally own their speculative save bytes. */
#define VOLATILE_BYTES ((u32)offsetof(Machine,dirty))
static int recovering;
static const char *identity(void) {
    static char id[96];
    snprintf(id,sizeof(id),"VR4300-v%u-%08x-%u-%u-%u",recovering?1u:2u,CART_CRC,m.ram_size,m.ee_size,nead);
    return id;
}
static int save(SaveStateOut *out) {
    return save_state_block(out,"VR4300",1,&m,VOLATILE_BYTES)
        && save_state_block(out,"SP",1,m.dmem,sizeof(m.dmem))
        && save_state_block(out,"PIF",1,m.pif,sizeof(m.pif))
        && (cart_storage!=FLASH_BYTES || save_state_block(out,"FLASH",1,&m.flash,sizeof(m.flash)))
        && save_state_block(out,"RDRAM",1,ram,m.ram_size);
}
static const u8 *block(const SaveStateIn *in,const char *tag,u32 n) {
    u32 len=0;
    const u8 *data=save_state_find(in,tag,1,&len);
    return len==n?data:NULL;
}
void state_reset_host(void) {
    gbi_reset();
    audio_clear();
    *host_virt_ptr()=(u64)m.vi*VI_PERIOD;
}
/* Wave 1 omitted pak_bank. These states can also contain a guest thread
 * already stopped by a floating-point exception from a mixed CU1 build.
 * Import only on explicit request, with the US image and the specific
 * exception, queue and voice layout. Never change normal state loads. */
int recover_sm64_state(void) {
    const u32 crc=CART_CRC;
    if (crc!=0x635a2bffu || m.ram_size!=4194304) return 0;
    recovering=1;
    int loaded=save_state_poll();
    recovering=0;
    return loaded;
}
enum { AUDIO_THREAD=0x33ac40, RUN_QUEUE=0x3359a8, FAULTED=0x3359b4 };
typedef struct { u32 note,layer,channel; } Voice;
static int stopped_voice(const u8 *data,Voice *voice) {
    const u8 *t=data+AUDIO_THREAD;
    u32 head=be32(data+RUN_QUEUE);
    if (be32(data+FAULTED)!=0x80000000+AUDIO_THREAD || (head!=0x803359a0 && head!=0x8033a730)
        || be32(t+4)!=20 || be32(t+8)!=0x80000000+RUN_QUEUE || be32(t+16)!=0x10002
        || be32(t+0x11c)!=0x80316d10 || be32(t+0x120)!=0x3c || be32(t+0x144)!=0x7f800000)
        return 0;
    /* Saved a0 points to the note. A released note retains the previous
     * layer at +0x28 after detaching its live layer at +0x2c. */
    voice->note=be32(t+0x3c)-0x80000000u;
    if (voice->note<0x1d0000 || voice->note>=0x1e0000) return 0;
    const u8 *note=data+voice->note;
    u32 layer=be32(note+0x2c);
    voice->layer=(layer==UINT32_MAX?be32(note+0x28):layer)-0x80000000u;
    if (voice->layer<0x225000 || voice->layer>=0x225c00) return 0;
    voice->channel=be32(data+voice->layer+0x50)-0x80000000u;
    return voice->channel>=0x222900 && voice->channel<0x225000 &&
           be32(data+voice->channel+0x20)==0x7f800000;
}
static void repair_levels(u8 *pitch,u8 *gain) {
    if (be32(pitch)==0x7f800000) put32(pitch,0x3f800000);
    if (be32(gain)==0x7f800000) put32(gain,0);
}
static void resume_voice(const Voice *voice) {
    u8 *t=ram+AUDIO_THREAD;
    /* Drop the failed gain calculation and restore finite pitch for the
     * next mixer pass. Even FPRs occupy the low word of each saved pair. */
    for (u32 k=0x134;k<0x1b0;k+=8)
        if (be32(t+k)==0x7f800000) put32(t+k,0);
    repair_levels(ram+voice->channel+0x2c,ram+voice->channel+0x20);
    repair_levels(ram+voice->layer+0x34,ram+voice->layer+0x2c);
    repair_levels(ram+voice->note+0x48,ram+voice->note+0x4c);
    put32(t+0x12c,be32(t+0x12c)&~0x3f000u);
    put32(t+0x120,0);
    /* Put the stopped thread ahead of idle. The guest dispatcher restores
     * its own context on the next interrupt and retries the conversion. */
    put32(t+16,0x20000);
    put32(t,be32(ram+RUN_QUEUE));
    put32(ram+RUN_QUEUE,0x80000000+AUDIO_THREAD);
    put32(ram+FAULTED,0);
}
static int load(const SaveStateIn *in) {
    u32 bytes=recovering?(u32)offsetof(Machine,pak_bank):VOLATILE_BYTES;
    const u8 *regs=block(in,"VR4300",bytes);
    /* States from before the deferred RSP completion end at sp_due. */
    if (!regs && !recovering && (regs=block(in,"VR4300",bytes=(u32)offsetof(Machine,sp_due)))!=NULL)
        m.sp_due=0;
    const u8 *sp=block(in,"SP",sizeof(m.dmem)),*pif=block(in,"PIF",sizeof(m.pif));
    const u8 *data=block(in,"RDRAM",m.ram_size);
    const u8 *flash=block(in,"FLASH",sizeof(m.flash));
    if (cart_storage==FLASH_BYTES && !flash) return 0;
    if (!regs || !sp || !pif || !data ||
        memcmp(regs+offsetof(Machine,ram_size),&m.ram_size,4) ||
        memcmp(regs+offsetof(Machine,ee_size),&m.ee_size,4)) return 0;
    Voice voice={0};
    if (recovering && !stopped_voice(data,&voice)) return 0;
    memcpy(&m,regs,bytes);
    memcpy(m.dmem,sp,sizeof(m.dmem));
    memcpy(m.pif,pif,sizeof(m.pif));
    if (cart_storage==FLASH_BYTES) memcpy(&m.flash,flash,sizeof(m.flash));
    memcpy(ram,data,m.ram_size);
    if (recovering) {
        memset(m.pak_bank,0,sizeof(m.pak_bank));
        resume_voice(&voice);
    }
    state_reset_host();
    return 1;
}
void state_register(void) {
    static const SaveStateProvider provider={identity,save,load};
    save_state_provider(&provider);
    rewind_register();
}
static u64 hash_bytes(u64 h,const u8 *data,size_t n) {
    for (size_t i=0;i<n;i++) h=(h^data[i])*1099511628211ull;
    return h;
}
u64 machine_hash(void) {
    return hash_bytes(hash_bytes(14695981039346656037ull,(const u8 *)&m,sizeof(m)),ram,m.ram_size);
}
