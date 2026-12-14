/* Synthetic RAM: exercise the public registry and actual dispatch filter without a disc. */
#define CHECK(test) do { if (!(test)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #test); exit(1); } } while(0)
#include <string.h>
#include "xbp_display.h"
#include "port_addon.h"
#include "netplay.h"
#define MODULE_XBE "fixture"
#include "../port/addons/deathrow_8p/addon.c"
#include "../port/addons/deathrow_sprint/addon.c"

XbpD3d g_xd;
static u8 ram[0x600000];
static u32 connected, allocation, original_calls, routed;
static int online;
int xbp_net_active(void) { return online; }
static const u32 match = 0x20000, manager = 0x30000, raw = 0x40000, view = 0x50000;
char xbp_disc_digest[65] = MODULE_XBE;

u8 *xbp_ram(u32 a, u32 len) { return a >= 0x10000 && a <= sizeof ram - len ? ram + a : NULL; }
u32 rd32(u32 a) { u32 v; CHECK(xbp_ram(a, 4)); memcpy(&v, ram + a, 4); return v; }
void wr32(u32 a, u32 v) { CHECK(xbp_ram(a, 4)); memcpy(ram + a, &v, 4); }
u32 rd8(u32 a) { return ram[a]; }
void wr8(u32 a, u32 v) { ram[a] = (u8)v; }
void port_log(const char *s, ...) { (void)s; }
void game_log_line(const char *s, ...) { (void)s; }
NpSession *np_current(void) { return NULL; } /* offline fixture */
int input_scripted(void) { return 0; }
void port_menu_post(int tag, int i) { (void)tag; (void)i; }
int session_replaying(void) { return 0; }
int session_marked(const char *s) { (void)s; return 0; }
void session_mark(const char *s) { (void)s; }
void xbp_disc_hook_remove(u32 owner) { (void)owner; }
u32 xbp_frame_number(void) { return 1; }
u32 xbp_alloc(u32 n, u32 align, u32 lo, u32 hi, int top)
{
    (void)align; (void)lo; (void)hi; (void)top;
    CHECK(n <= 0x2000 && !allocation);
    return allocation = 0x60000;
}
void xbp_free(u32 a) { CHECK(a == allocation); allocation = 0; }
int port_pad_player(int p, HostPad *pad)
{
    if (pad) *pad = (HostPad){1u << (p % 6), 0, 0, (s8)(p + 1), -128};
    return (connected >> p) & 1;
}
void host_pad_right_stick(u32 p, s8 *x, s8 *y) { *x = (s8)p; *y = 0; }
u32 host_actions(const HostPad *pad) { return pad->buttons; }
static void original(XbCpu *c) { original_calls++; c->esp += 4; }
#define ENTRY(a) {a, 0, original, 0, 0, NULL}
const XbpFn xbp_fn_table[] = {
    ENTRY(0x39c10), ENTRY(0xf3430), ENTRY(0x1357e0), ENTRY(0xaf5f0), ENTRY(0x113710),
    ENTRY(0x1491e0), ENTRY(0xb1740), ENTRY(0x118880), ENTRY(0xca1b0), ENTRY(0x132c80),
    ENTRY(0x115920)
};
const u32 xbp_fn_count = sizeof xbp_fn_table / sizeof *xbp_fn_table;

void xb_call(XbCpu *c, u32 target)
{
    if (target == 0x118880) {
        CHECK(rd32(c->esp + 4) == c->ecx + DR_PAD_BYTES);
        c->esp += 8;
        return;
    }
    CHECK(target == 0xb1740);
    u32 actor = rd32(c->ecx + 8), pad = rd32(manager + 0x154);
    u32 seat = (actor - 0x100000) / 0x2000, packet = pad + DR_PAD_BYTES;
    CHECK(rd32(actor + 0xdfc) == c->ecx && rd32(c->ecx + 0x48) == view);
    CHECK(pad == allocation + DR_PAD_STRIDE * seat && rd32(pad + 0x94) == pad);
    if (connected & (1u << seat)) {
        CHECK(rd32(packet) == (seat + 1) * 256 && rd32(packet + 4) == 32767);
        CHECK(rd32(packet + 12) == seat * 256 && rd8(packet + 0x30 + seat % 6) == 255);
    } else {
        CHECK(!rd32(packet) && !rd32(packet + 4) && !rd32(packet + 12) && !rd32(packet + 0x30));
    }
    routed |= 1u << seat;
    c->esp += 4;
}

u32 xbp_guest_call(XbCpu *c, u32 target, u32 count, const u32 *args)
{
    CHECK(count == 1);
    c->esp -= 8;
    wr32(c->esp + 4, args[0]);
    xb_call(c, target);
    return 0;
}

static void fixture(void)
{
    wr32(0x25655c, 0xb1740);
    wr32(0x25659c, 0xaf5f0);
    wr32(DR_INPUT, manager);
    wr32(manager + 0x154, raw);
    wr32(raw, 0x70000);
    wr32(raw + 0x94, raw);
    wr32(0x70018, 0x113710);
    wr32(0x26c680, 1);
    wr32(DR_MODE, 3);
    wr32(DR_MATCH, match);
    wr32(match + 0x38, 0x80000);
    wr32(0x800b8, 8);
    for (u32 i = 0; i < 8; i++) {
        u32 a = 0x100000 + 0x2000*i, h = a + 0x1000, ai = h + 0x100;
        wr32(match + 12 + 4*i, a);
        wr32(a + 0xdf0, h);
        wr32(a + 0xdf4, ai);
        wr32(a + 0xdfc, i ? ai : h);
        wr32(h, 0x25654c);
        wr32(h + 8, a);
        wr32(h + 0x48, i ? 0 : view);
        wr32(h + 0x4c, i ? ~0u : 0);
        wr32(ai, 0x25658c);
        wr32(ai + 8, a);
    }
}

static void tick(XbCpu *c)
{
    for (u32 i = 7; i; i--) {
        u32 a = rd32(match + 12 + 4*i), saved = c->esp;
        u32 h = rd32(a + 0xdf0), ai = rd32(a + 0xdf4);
        c->ecx = ai;
        wr32(saved, 0xb89c1);
        wr32(saved + 0x1bc, 0x136076);
        wr32(saved + 0x1c0, a);
        dr_ai(c, 0xaf5f0, original, NULL);
        CHECK(c->esp == saved + 4 && rd32(a + 0xdfc) == ai);
        CHECK(rd32(h + 0x4c) == ~0u && !rd32(h + 0x48) && rd32(manager + 0x154) == raw);
        c->esp = saved;
    }
}

static void test_sprint(void)
{
    XbCpu c = {.esp = 0x90000, .eax = raw + 12, .ecx = 9, .ftop = 3};
    wr32(c.esp, 0x113a20);
    wr32(raw + 0x1a0, 0x3f000000); /* 0.5 */
    CHECK(!sprint_requested(&c));
    wr32(raw + 0x1b0, 0xbf400000); /* -0.75 */
    CHECK(sprint_requested(&c));
    wr32(c.esp, 0x113bad);
    CHECK(sprint_requested(&c));
    wr32(c.esp, 0x114500); /* unrelated query */
    CHECK(!sprint_requested(&c));
    wr32(c.esp, 0x113e7b);
    c.ecx = 8;
    CHECK(!sprint_requested(&c));
    c.ecx = 9;
    wr32(raw + 0x1b0, 0);
    wr32(raw + 0x1a0, 0x3f4ccccd); /* 0.8 */
    CHECK(sprint_start());
    xbp_hook_invoke(&c, 10);
    CHECK(original_calls == 1 && c.esp == 0x90004 && c.ftop == 3);
    CHECK(c.st[3].sig == 0x8000000000000000ull && c.st[3].se == 0x3fff);
    sprint_stop();
    CHECK(!xbp_hook_count);
    original_calls = 0;
    wr32(raw + 0x1a0, 0);
}

int main(void)
{
    XbCpu cpu = {0};
    cpu.esp = 0x90000;
    fixture();
    test_sprint();
    CHECK(port_addon_register(&deathrow_8p));
    /* Native modules now default on in Base. Exercise both the default and
     * an explicit opt-out before the wrong-disc and conflict cases. */
    port_addons_init(1);
    CHECK(port_addon_enabled("deathrow_8p") && xbp_hook_count && allocation && xbp_pads_owner);
    port_addons_shutdown();
    CHECK(!xbp_hook_count && !allocation && !xbp_pads_owner);
    CHECK(port_addons_option("--addon", "deathrow_8p=off") == 2);
    port_addons_init(1);
    CHECK(!xbp_hook_count && !allocation && !xbp_pads_owner);
    port_addons_shutdown();
    CHECK(port_addons_option("--addon", "deathrow_8p=on") == 2);
    xbp_disc_digest[0] = 'x';
    port_addons_init(1);
    CHECK(!xbp_hook_count && !allocation && !xbp_pads_owner);
    port_addons_shutdown();
    xbp_disc_digest[0] = 'f';
    CHECK(xbp_hook_add(1, 0xaf5f0, NULL, NULL, dr_ai, NULL));
    port_addons_init(1);
    CHECK(xbp_hook_count == 1 && !allocation && !xbp_pads_owner);
    port_addons_shutdown();
    xbp_hook_remove(1);
    port_addons_init(1);
    CHECK(port_addon_enabled("deathrow_8p") && xbp_pads_owner && allocation);
    connected = 255;
    dr_menu(&cpu, 0, NULL);
    wr32(cpu.esp, 0x41e65);
    dr_setup(&cpu, 0, NULL);
    CHECK(!dr.claimed);
    wr32(cpu.esp, 0xcf08e);
    online = 1;
    dr_setup(&cpu, 0, NULL);
    CHECK(!dr.claimed);
    online = 0;
    dr_menu(&cpu, 0, NULL);
    dr_setup(&cpu, 0, NULL);
    CHECK(dr.claimed == 255);
    wr32(cpu.esp + 4, match);
    dr_update(&cpu, 0, tick, NULL);
    CHECK(routed == 254 && !original_calls && dr.roster.seats[0] == 0);
    u32 fifth = rd32(match + 12 + 4*4);
    wr32(fifth + 0xcec, 1);
    routed = 0;
    dr_update(&cpu, 0, tick, NULL);
    CHECK(dr.down == 16 && dr.ai == 16 && routed == 238 && original_calls == 1);
    CHECK(!(dr.ready & 16) && dr.roster.seats[4] == 4);
    wr32(fifth + 0xcec, 0);
    original_calls = routed = 0;
    dr_update(&cpu, 0, tick, NULL);
    CHECK(!dr.down && routed == 254 && !original_calls && (dr.ready & 16));
    /* A withdrawn or duplicate actor must never be dispatched twice.
     * A replacement in the same slot and a changed order both rebind. */
    u32 a1 = rd32(match + 16), a2 = rd32(match + 20);
    wr32(match + 16, 0);
    CHECK(!dr_roster(&dr.roster, match, 255));
    wr32(match + 16, a2);
    CHECK(!dr_roster(&dr.roster, match, 255));
    wr32(match + 20, a1);
    CHECK(dr_roster(&dr.roster, match, 255));
    CHECK(dr_slot(a2) == 1 && dr_slot(a1) == 2);
    wr32(match + 16, a1);
    wr32(match + 20, a2);
    connected = 17;
    routed = 0;
    dr_update(&cpu, 0, tick, NULL);
    CHECK(routed == 254 && !original_calls);
    wr32(cpu.esp, 0x144078);
    dr_end(&cpu, 0, NULL);
    CHECK(!dr.live && !dr.shared && !dr.ready && !dr.claimed && !dr.match && !dr.tick);
    CHECK(!dr.roster.lead && !dr.roster.view && !rd32(allocation + DR_PAD_STRIDE + 0x94));
    CHECK(dr.memory == allocation);
    dr_menu(&cpu, 0, NULL);
    wr32(cpu.esp, 0xcf08e);
    dr_setup(&cpu, 0, NULL);
    routed = 0;
    CHECK(dr.claimed == 17 && dr_roster(&dr.roster, match, dr.claimed));
    CHECK(dr.roster.seats[1] == 4 && dr.roster.seats[2] == DR_NONE);
    /* Use a sparse claim with a matching slot to test mixed AI pass-through. */
    connected = 3;
    dr_menu(&cpu, 0, NULL);
    wr32(cpu.esp, 0xcf08e);
    dr_setup(&cpu, 0, NULL);
    dr_update(&cpu, 0, tick, NULL);
    CHECK(routed == 2 && original_calls == 6 && dr.ai == 0xfc);
    routed = original_calls = 0;
    wr32(DR_MODE, 5);
    dr_update(&cpu, 0, tick, NULL);
    CHECK(!routed && original_calls == 7);
    port_addons_shutdown();
    CHECK(port_addon_register(&deathrow_sprint));
    CHECK(port_addons_option("--addon", "deathrow_sprint=on") == 2);
    CHECK(port_addons_option("--addons", "off") == 2);
    port_addons_init(1);
    CHECK(!port_addons_active_mask() && !xbp_hook_count && !allocation && !xbp_pads_owner);
    port_addons_shutdown();
    return 0;
}
