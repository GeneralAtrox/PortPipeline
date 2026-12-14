/* European v2, Single Match. The game still owns the four local ports, all
 * cameras, roster changes, physics and scoring. Only the active AI method
 * at the actor's controller call site can be replaced. */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "xbp_d3d.h"
#include "xbp_hook.h"
#include "xbp_net.h"
#include "pad.h"
#include "roster.h"

#define DR_OWNER 0x44523850u
#define DR_MODE 0x56547cu
#define DR_MATCH 0x2a7ae8u
#define DR_INPUT 0x2a7b08u

static struct {
    u32 memory, claimed, match, ready, frame, tick, routed, human, ai, down;
    int menu, live, trace, shared;
    DrRoster roster;
} dr;

/* A second Single Match can reuse both the match and actor addresses. Only
 * the allocation and trace preference belong to the lifetime of the module. */
static void dr_reset(void)
{
    u32 memory = dr.memory;
    int trace = dr.trace;
    if (dr.ready) memset(xbp_ram(memory, DR_SLOTS * DR_PAD_STRIDE), 0, DR_SLOTS * DR_PAD_STRIDE);
    memset(&dr, 0, sizeof dr);
    dr.memory = memory;
    dr.trace = trace;
}

static void dr_end(XbCpu *c, u32 address, void *ctx)
{
    (void)address; (void)ctx;
    /* 144073 destroys the current match before 144085 clears DR_MATCH. */
    if (rd32(c->esp) != 0x144078 || rd32(c->esp + 4) != rd32(DR_MATCH)) return;
    u32 previous = dr.claimed;
    dr_reset();
    if (dr.trace && previous)
        port_log("deathrow_8p: frame=%u teardown seats=%02x->%02x ready=%02x live=%d shared=%d\n",
                 xbp_frame_number(), previous, dr.claimed, dr.ready, dr.live, dr.shared);
}

static void dr_menu(XbCpu *c, u32 address, void *ctx)
{
    (void)c; (void)address; (void)ctx;
    dr_reset();
    dr.menu = rd32(DR_MODE) == 3;
}

static void dr_setup(XbCpu *c, u32 address, void *ctx)
{
    (void)address; (void)ctx;
    /* The first visit (41e65) prepares the selection. CF08E commits it. */
    if (c->eax || rd32(c->esp) != 0xcf08e) return;
    int single = dr.menu && rd32(DR_MODE) == 3;
    dr_reset();
    /* Online seats come from Mode A. Local host devices can differ between
     * peers and must never replace a remote player or an AI slot. */
    if (!single || xbp_net_active()) return;
    dr.claimed = port_seats_claim(0xff);
    unsigned count = 0;
    for (u32 mask = dr.claimed; mask; mask &= mask-1) count++;
    dr.shared = count > 4;
    port_log("deathrow_8p: setup %x seats=%02x teams=%u%u%u%u\n", rd32(c->esp + 4), dr.claimed,
             rd32(0x5653a4), rd32(0x5653a8), rd32(0x5653ac), rd32(0x5653b0));
}

static void dr_update(XbCpu *c, u32 address, XbpOrigFn orig, void *ctx)
{
    (void)address; (void)ctx;
    u32 match = rd32(c->esp + 4);
    dr.live = 0;
    if (dr.claimed && rd32(DR_MODE) != 3) dr_reset();
    if ((dr.claimed & (dr.claimed - 1)) && match == rd32(DR_MATCH) && xbp_ram(match, 0x3c)) {
        if (dr.match && dr.match != match) {
            dr.ready = dr.tick = 0;
            memset(&dr.roster, 0, sizeof dr.roster);
        }
        dr.match = match;
        u32 state = rd32(match + 0x38);
        dr.live = xbp_ram(state, 0xbc) && rd32(state + 0xb8) == 8 && dr_roster(&dr.roster, match, dr.claimed);
        dr.frame = xbp_frame_number();
        if (dr.trace && dr.frame % 30 == 0) {
            port_log("deathrow_8p: frame=%u match=%x state=%u live=%d\n", dr.frame, match,
                     xbp_ram(state, 0xbc) ? rd32(state + 0xb8) : 0, dr.live);
        }
        if (dr.live) {
            dr.tick++;
            dr.routed = dr.human = dr.ai = 0;
            u32 down = 0;
            for (u32 i = 0; i < DR_SLOTS; i++)
                if (rd32(dr.roster.actors[i] + 0xcec)) down |= 1u << i;
            if (dr.trace && down != dr.down)
                port_log("deathrow_8p: frame=%u tick=%u KO slots=%02x->%02x\n",
                         dr.frame, dr.tick, dr.down, down);
            dr.down = down;
        }
    }
    orig(c);
    if (dr.live && dr.trace && (dr.tick % 10 == 0 || dr.tick < 3))
        port_log("deathrow_8p: frame=%u tick=%u human=%02x routed=%02x AI=%02x view=%x\n",
                 dr.frame, dr.tick, dr.human, dr.routed, dr.ai, dr.roster.view);
}

static u32 dr_slot(u32 actor)
{
    for (u32 i = 0; i < DR_SLOTS; i++)
        if (dr.roster.actors[i] == actor && rd32(dr.match + 12 + 4*i) == actor) return i;
    return DR_NONE;
}

static void dr_ai(XbCpu *c, u32 address, XbpOrigFn orig, void *ctx)
{
    (void)address; (void)ctx;
    /* B8690 has 1B8 bytes of locals and saved registers at this call. */
    if (!dr.live || rd32(c->esp) != 0xb89c1 || rd32(c->esp + 0x1bc) != 0x136076 ||
        dr.match != rd32(DR_MATCH)) {
        orig(c);
        return;
    }
    u32 ai = c->ecx, actor = rd32(ai + 8), slot = dr_slot(actor);
    if (slot == DR_NONE || rd32(c->esp + 0x1c0) != actor ||
        rd32(actor + 0xdfc) != ai || rd32(actor + 0xdf4) != ai) {
        orig(c);
        return;
    }
    u32 seat = dr.roster.seats[slot], port = dr.roster.port;
    /* BC73E..BC7BB marks a downed player at CEC. Let the game handle
     * recovery and keep the seat reserved. Check again here because a hit
     * can land after the roster scan but before this actor's turn. */
    if (seat != DR_NONE && rd32(actor + 0xcec)) {
        dr.ready &= ~(1u << seat);
        dr.ai |= 1u << slot;
        orig(c);
        return;
    }
    u32 manager = rd32(DR_INPUT), cell = manager + 0x154 + 4 * port;
    u32 pad = dr.memory + DR_PAD_STRIDE * seat, h = rd32(actor + 0xdf0);
    if (seat == DR_NONE || !xbp_ram(manager, 0x164) || !rd32(0x26c680 + port * 0x114) ||
        (!(dr.ready & (1u << seat)) && !dr_init_pad(c, pad, rd32(cell)))) {
        dr.ai |= 1u << slot;
        orig(c);
        return;
    }
    dr.ready |= 1u << seat;
    PortSeat input;
    int connected = port_seat_read((int)seat, &input);
    dr_packet(pad + DR_PAD_BYTES, seat, input.pad, connected);
    dr_decode(c, pad);
    /* The local lookup (00115bb0) and turn code (000b2d10) read the same
     * pointer. Scope the alias to this virtual call, which takes no arguments
     * and pops exactly the same return address as the AI method. */
    u32 prev = rd32(cell), view = rd32(h + 0x48), index = rd32(h + 0x4c);
    wr32(cell, pad);
    wr32(h + 0x48, dr.roster.view);
    wr32(h + 0x4c, port);
    wr32(actor + 0xdfc, h);
    c->ecx = h;
    xb_call(c, 0xb1740);
    wr32(actor + 0xdfc, ai);
    wr32(h + 0x4c, index);
    wr32(h + 0x48, view);
    wr32(cell, prev);
    dr.routed |= 1u << seat;
}

static float dr_float(u32 addr)
{
    u32 bits = rd32(addr);
    float result;
    memcpy(&result, &bits, sizeof result);
    return result;
}

#include "camera.h"

static void dr_raw(XbCpu *c, u32 address, XbpOrigFn orig, void *ctx)
{
    (void)address; (void)ctx;
    u32 actor = rd32(c->esp + 4), pad = c->ecx;
    u32 slot = dr.live && rd32(c->esp) == 0xb2cc7 ? dr_slot(actor) : DR_NONE;
    orig(c);
    if (slot == DR_NONE) return;
    u32 seat = dr.roster.seats[slot];
    if (seat == DR_NONE) return;
    dr.human |= 1u << seat;
    if (dr.trace && (dr.tick % 10 == 0 || dr.tick < 3)) {
        u32 body = dr_body(actor);
        if (!body) return;
        port_log("deathrow_8p: tick=%u seat=%u slot=%u actor=%x pad=%x xy=%.2f,%.2f flags=%x pos=%.3f,%.3f\n",
            dr.tick, seat+1, slot+1, actor, pad, dr_float(pad+0x1a0), dr_float(pad+0x1b0),
            rd32(actor+0xd14), dr_float(body+0x80), dr_float(body+0x88));
    }
}

static void dr_stop(void)
{
    xbp_hook_remove(DR_OWNER);
    if (dr.memory) xbp_free(dr.memory);
    memset(&dr, 0, sizeof dr);
}

static int dr_start(void)
{
    size_t len;
    char value[8];
    if (strcmp(xbp_disc_digest, MODULE_XBE) || rd32(0x25655c) != 0xb1740 ||
        rd32(0x25659c) != 0xaf5f0 || !xbp_pads_add(DR_OWNER)) return 0;
    dr.trace = !getenv_s(&len, value, sizeof value, "DP_DEATHROW_TRACE") && len == 2 && value[0] == '1';
    u32 memory = xbp_alloc(DR_SLOTS * DR_PAD_STRIDE, 0x1000, 0x10000, XBP_KRES, 1);
    if (memory != 0xffffffffu) dr.memory = memory;
    if (dr.memory && (!dr.trace || xbp_hook_add(DR_OWNER, 0xca1b0, dr_hud, NULL, NULL, NULL)) &&
        xbp_hook_add(DR_OWNER, 0x39c10, dr_menu, NULL, NULL, NULL) &&
        xbp_hook_add(DR_OWNER, 0xf3430, dr_setup, NULL, NULL, NULL) &&
        xbp_hook_add(DR_OWNER, 0x132c80, dr_end, NULL, NULL, NULL) &&
        xbp_hook_add(DR_OWNER, 0x1357e0, NULL, NULL, dr_update, NULL) &&
        xbp_hook_add(DR_OWNER, 0xaf5f0, NULL, NULL, dr_ai, NULL) &&
        (!dr.trace || xbp_hook_add(DR_OWNER, 0x113710, NULL, NULL, dr_raw, NULL)) &&
        xbp_hook_add(DR_OWNER, 0x1491e0, NULL, NULL, dr_camera, NULL)) return 1;
    dr_stop();
    return 0;
}

static const PortAddon deathrow_8p = {
    "deathrow_8p", "Eight local players", "Single Match with shared Sports View", "Game",
    0, 0, NULL, dr_start, dr_stop, NULL
};
