#include "n64_state.h"
#include "n64_gbi.h"
#include "netplay_ui.h"
#include "present.h"
#include "cart.h"
#include "n64_audio.h"

/* The x64 layout contains no host pointers. Wire snapshots are separate from
 * disk slots because online simulation also needs the speculative save bytes. */
static int remote_state;
int net_local_save(void) { return !remote_state; }
static int pack(void *ctx,u8 **out,u32 *n) {
    (void)ctx;
    *n=(u32)sizeof(m)+m.ram_size;
    *out=malloc(*n);
    if (!*out) return 0;
    memcpy(*out,&m,sizeof(m));
    memcpy(*out+sizeof(m),ram,m.ram_size);
    return 1;
}
static int unpack(void *ctx,const u8 *data,u32 n) {
    (void)ctx;
    if (!data || n!=sizeof(m)+m.ram_size) return 0;
    Machine copy;
    memcpy(&copy,data,sizeof(copy));
    if (copy.ram_size!=m.ram_size || copy.ee_size!=m.ee_size || copy.next_vi<=copy.clock ||
        copy.next_vi-copy.clock>2*VI_PERIOD || !span(copy.cpu.pc,4) || (copy.cpu.pc&3)) return 0;
    m=copy;
    memcpy(ram,data+sizeof(m),m.ram_size);
    remote_state=1;
    state_reset_host();
    return 1;
}

static NpSession *active;
static u32 next_tick;
static u64 hash(void *ctx,u32 tick) {
    (void)ctx; (void)tick;
    return machine_hash();
}
static void *capture(void *ctx,u32 tick,size_t *bytes) {
    (void)ctx; (void)tick;
    return snapshot(bytes);
}
static void release(void *ctx,void *t) { (void)ctx; release_snapshot(t); }
static int restore(void *ctx,void *t) { (void)ctx; return restore_snapshot(t); }
static void inputs(const NpTick *tick) {
    m.connected=tick->present&15;
    memcpy(m.pad,tick->input,sizeof(m.pad));
}
static void step(void *ctx,const NpTick *tick) {
    (void)ctx;
    inputs(tick);
    quiet_step=1;
    run_to(m.vi+1);
    quiet_step=0;
}
static void idle(void *ctx,NpWaitFor why,u32 ms) {
    (void)ctx; (void)why; (void)ms;
    gfx_pump();
}
void net_register(void) {
    NpGame game={0};
    NpConfig config={0};
    static const u8 digest[]=CART_SHA256;
    memcpy(config.digest,digest,sizeof(config.digest));
    memcpy(config.code_digest,digest,sizeof(config.code_digest));
    config.mod_digest[0]=(u8)(m.ram_size>>20);
    config.mod_digest[1]=(u8)(m.ee_size>>9);
    config.mod_digest[2]=(u8)nead;
    config.port=27840;
    config.delay=3;
    config.hash_every=60;
    game.players=4;
    game.input_size=sizeof(u32);
    game.tick_word="VI";
    game.idle=idle;
    game.hash=hash;
    game.rollback=(NpRollbackOps){.capture=capture,.restore=restore,.release=release,.step_silent=step,
                                  .pack=pack,.unpack=unpack};
    np_live_register(&game,&config);
}
int net_input(u32 local_pads[4],u32 local_connected) {
    NpSession *s;
    int seat;
    while (np_live_poll(&s,&seat)==NP_WAIT) { gfx_pump(); host_sleep_ms(1); }
    if (s!=active) {
        active=s;
        if (s) next_tick=np_first_tick(s);
    }
    if (!s) {
        memcpy(m.pad,local_pads,sizeof(m.pad));
        m.connected=local_connected;
        return 1;
    }
    NpTick tick;
    u32 local=local_pads[seat>=0 && seat<4?seat:0];
    if (np_tick(s,next_tick++,&local,&tick)!=NP_GO) return 0;
    inputs(&tick);
    return 1;
}
void net_close(void) { np_live_register(NULL,NULL); active=NULL; }
